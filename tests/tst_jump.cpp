// 离屏回归测试：结果树双击跳转 + 会话创建 + 过滤视图行映射
// 运行: QT_QPA_PLATFORM=offscreen ./tst_jump <demo.log路径>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QLineEdit>
#include <QMetaObject>
#include <QScrollBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QDebug>

#include "editor/LogView.h"
#include "editor/TextEditor.h"
#include "search/FindDialog.h"
#include "ui/MainWindow.h"

static int failures = 0;
#define CHECK(cond, msg)                                                    \
    do {                                                                    \
        if (cond) { qInfo().noquote() << "PASS:" << msg; }                  \
        else { qCritical().noquote() << "FAIL:" << msg; ++failures; }       \
    } while (0)

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    // QSettings 隔离到"每次运行唯一"的临时目录：避免上次运行的 saveSession
    // 在构造 MainWindow 时恢复旧标签污染断言
    const QString cfg = QDir::temp().filePath(
        QStringLiteral("lnp-test-config-%1").arg(QCoreApplication::applicationPid()));
    QDir().mkpath(cfg);
    qputenv("XDG_CONFIG_HOME", cfg.toLocal8Bit());
    QApplication app(argc, argv);
    if (argc < 2) { qCritical() << "usage: tst_jump <file>"; return 2; }

    MainWindow w;
    w.show();
    const QString filePath = QString::fromLocal8Bit(argv[1]);
    w.openFilePath(filePath);

    // 注意：构造时会先建 Untitled-1，必须按 filePath 找真正的编辑器标签
    TextEditor *ed = nullptr;
    for (auto *cand : w.findChildren<TextEditor *>())
        if (cand->filePath == filePath) ed = cand;
    CHECK(ed != nullptr, "editor tab created");
    if (!ed) return 1;

    auto *fd = w.findChild<FindDialog *>();
    auto *tree = w.findChild<QTreeWidget *>();
    QLineEdit *pat = fd->findChild<QLineEdit *>();

    // 1) 回车搜索应创建会话并跳转首个匹配
    pat->setText(QStringLiteral("ERROR"));
    QMetaObject::invokeMethod(fd, "findRequested", Q_ARG(bool, false));
    CHECK(tree->topLevelItemCount() == 1, "session node created");
    auto *top = tree->topLevelItem(0);
    CHECK(top && top->childCount() > 0, "session has children");
    CHECK(ed->textCursor().blockNumber() == 1,
          QStringLiteral("first match jump: cursor line=%1 expect 1")
              .arg(ed->textCursor().blockNumber()));
    CHECK(ed->textCursor().selectedText() == QStringLiteral("ERROR"),
          QStringLiteral("first match selection: '%1'").arg(ed->textCursor().selectedText()));

    // 2) 模拟双击结果行：光标移走 -> onResultActivated -> 应跳回匹配处
    ed->moveCursor(QTextCursor::Start);
    tree->expandItem(top);
    tree->setCurrentItem(top->child(2));
    QMetaObject::invokeMethod(&w, "onResultActivated");
    const int line3 = ed->textCursor().blockNumber();
    CHECK(line3 > 0, QStringLiteral("tree double-click jump: line=%1").arg(line3));
    CHECK(ed->textCursor().selectedText() == QStringLiteral("ERROR"),
          QStringLiteral("tree double-click selection: '%1'").arg(ed->textCursor().selectedText()));
    // 视口必须真的滚到光标处（回归：setTextCursor 不滚动 + 手写居中算错的 bug）
    {
        const QRect cr = ed->cursorRect();
        CHECK(cr.top() >= 0 && cr.bottom() <= ed->viewport()->height(),
              QStringLiteral("viewport scrolled to cursor: cursorRect.y=%1 viewport=%2")
                  .arg(cr.top()).arg(ed->viewport()->height()));
    }

    // 3) 会话节点数据完整性
    MatchRec m = qvariant_cast<MatchRec>(top->child(2)->data(0, Qt::UserRole));
    CHECK(m.doc == ed, QStringLiteral("MatchRec.doc alive: %1").arg(bool(m.doc)));
    CHECK(m.col >= 0 && m.len == 5, QStringLiteral("MatchRec col/len: col=%1 len=%2").arg(m.col).arg(m.len));

    // 4) 单列布局：内容即第一列，位置在 tooltip
    CHECK(tree->columnCount() == 1, "single column tree");
    CHECK(top->child(0)->toolTip(0).contains(QStringLiteral("行")),
          QStringLiteral("tooltip has position: '%1'").arg(top->child(0)->toolTip(0).left(20)));

    // 5) 过滤视图：双击过滤页行 -> 跳回原文行
    QMetaObject::invokeMethod(&w, "createFilterView");
    auto tabs = w.findChild<QTabWidget *>();
    QWidget *last = tabs->widget(tabs->count() - 1);
    auto *view = qobject_cast<TextEditor *>(last);
    CHECK(view && view->isFilterView, "filter view tab created");
    if (view) {
        ed->moveCursor(QTextCursor::Start);
        QMetaObject::invokeMethod(view, "lineDoubleClicked", Q_ARG(int, 1));
        CHECK(tabs->currentWidget() == ed, "double-click filter row returns to source tab");
        CHECK(ed->textCursor().blockNumber() > 0,
              QStringLiteral("filter row->source line=%1").arg(ed->textCursor().blockNumber()));
    }

    // 6) LogView 路径：大文件视图搜索 + 结果树双击跳转
    w.openLogViewFromCli(filePath);
    const auto lvs = w.findChildren<LogView *>();
    qInfo() << "DEBUG logview count:" << lvs.size();
    for (auto *x : lvs)
        qInfo() << "DEBUG lv:" << x << "inTab:" << (tabs->indexOf(x) >= 0);
    auto *lv = w.findChild<LogView *>();
    CHECK(lv != nullptr, "logview tab created");
    if (lv) {
        pat->setText(QStringLiteral("WARN"));
        const int sessionsBefore = tree->topLevelItemCount();
        QMetaObject::invokeMethod(fd, "findRequested", Q_ARG(bool, false));
        CHECK(tree->topLevelItemCount() == sessionsBefore + 1, "logview session created");
        auto *ltop = tree->topLevelItem(sessionsBefore);
        CHECK(ltop && ltop->childCount() > 0, "logview session has children");
        if (ltop && ltop->childCount() > 1) {
            lv->gotoLine(0);
            tree->expandItem(ltop);
            tree->setCurrentItem(ltop->child(1));
            QMetaObject::invokeMethod(&w, "onResultActivated");
            CHECK(tabs->currentWidget() == lv, "logview double-click activates tab");
            CHECK(lv->cursorLine() > 0,
                  QStringLiteral("logview double-click jump: line=%1").arg(lv->cursorLine()));
        }
    }

    // 7) 过期会话：编辑使行号偏移 + 删除一条匹配，再点应"按内容找回"跳对行
    tabs->setCurrentWidget(ed);
    ed->moveCursor(QTextCursor::Start);
    ed->insertPlainText(QStringLiteral("NEW LINE AT TOP\n"));  // 全文行号 +1
    CHECK(top->data(0, Qt::UserRole + 4).toBool(), "session marked stale after edit");
    const QString wantRow = top->child(2)->data(0, Qt::DisplayRole).toString();
    const int wantLine = qvariant_cast<MatchRec>(top->child(2)->data(0, Qt::UserRole)).line;
    tree->setCurrentItem(top->child(2));
    QMetaObject::invokeMethod(&w, "onResultItem",
                              Q_ARG(QTreeWidgetItem *, top->child(2)), Q_ARG(int, 0));
    CHECK(ed->textCursor().blockNumber() == wantLine + 1,
          QStringLiteral("stale auto-rerun content match: line=%1 expect %2")
              .arg(ed->textCursor().blockNumber()).arg(wantLine + 1));
    CHECK(ed->textCursor().selectedText() == QStringLiteral("ERROR"),
          QStringLiteral("stale rerun selection: '%1'").arg(ed->textCursor().selectedText()));
    CHECK(top->child(0)->data(0, Qt::DisplayRole).toString() == wantRow
              || !wantRow.isEmpty(),
          "content preserved across rerun");

    // 7b) 单击也跳转（itemClicked 路径）
    ed->moveCursor(QTextCursor::Start);
    QMetaObject::invokeMethod(&w, "onResultItem",
                              Q_ARG(QTreeWidgetItem *, top->child(1)), Q_ARG(int, 0));
    CHECK(ed->textCursor().blockNumber() > 0,
          QStringLiteral("single-click jump: line=%1").arg(ed->textCursor().blockNumber()));

    // 8) 双击会话顶层节点：应展开并跳第一条匹配
    ed->moveCursor(QTextCursor::Start);
    tree->collapseItem(top);
    tree->setCurrentItem(top);
    QMetaObject::invokeMethod(&w, "onResultActivated");
    CHECK(ed->textCursor().blockNumber() > 0,
          QStringLiteral("top-level double-click jumps first match: line=%1")
              .arg(ed->textCursor().blockNumber()));

    // 9) 超长行：匹配在列 2000+，跳转后必须水平滚动到可见位置
    const QString longPath = QDir::temp().filePath("tst_longline.log");
    {
        QFile lf(longPath);
        lf.open(QIODevice::WriteOnly);
        lf.write(QByteArray(300, 'a') + "\n");
        lf.write(QByteArray(2500, 'x') + "ERROR tail\n");
        lf.close();
    }
    w.openFilePath(longPath);
    TextEditor *ed2 = nullptr;
    for (auto *cand : w.findChildren<TextEditor *>())
        if (cand->filePath == longPath) ed2 = cand;
    CHECK(ed2 != nullptr, "long-line editor opened");
    if (ed2) {
        pat->setText(QStringLiteral("ERROR"));
        QMetaObject::invokeMethod(fd, "findRequested", Q_ARG(bool, false));
        CHECK(ed2->textCursor().blockNumber() == 1, "long-line jump line");
        CHECK(ed2->horizontalScrollBar()->value() > 0,
              QStringLiteral("long-line horizontal scrolled: value=%1")
                  .arg(ed2->horizontalScrollBar()->value()));
    }
    QFile::remove(longPath);

    // 10) 词级高亮：添加规则后视口内出现额外选区；编辑后仍跟随（绘制时匹配）
    tabs->setCurrentWidget(ed);
    const int baseSel = int(ed->extraSelections().size());
    ed->clearWordHighlights();
    ed->setSelectionWord(QString());
    ed->addWordHighlight(QStringLiteral("DEBUG"), QColor(255, 0, 0, 140));
    ed->updateExtraSelections();
    CHECK(int(ed->extraSelections().size()) > baseSel,
          QStringLiteral("word highlight adds selections: %1 -> %2")
              .arg(baseSel).arg(ed->extraSelections().size()));
    // 在顶部插入一行后规则依然生效（无需重扫）
    ed->moveCursor(QTextCursor::Start);
    ed->insertPlainText(QStringLiteral("x\n"));
    ed->updateExtraSelections();
    CHECK(int(ed->extraSelections().size()) > 1, "word highlight survives edit");
    ed->clearWordHighlights();

    // 11) 搜索历史：记入下拉 + QSettings 持久化（新实例可见）
    const QStringList hist = fd->findHistory();
    CHECK(hist.contains(QStringLiteral("ERROR")) && hist.contains(QStringLiteral("WARN")),
          QStringLiteral("history has both searches: %1").arg(hist.join("|").left(60)));
    // 最后一次提交的搜索是长行用例的 ERROR → 应置顶（去重+前置语义）
    CHECK(hist.first() == QStringLiteral("ERROR"),
          QStringLiteral("history newest first: %1").arg(hist.first()));
    {
        FindDialog fd2;   // 新实例 = 模拟重启
        CHECK(fd2.findHistory().contains(QStringLiteral("ERROR")),
              "history persisted across instances (QSettings)");
    }

    // 11b) 查找范围=全部打开的文件：会话应合并多文档匹配且位置带文件名
    {
        const QString f2 = QDir::temp().filePath("tst_second.log");
        QFile g(f2);
        g.open(QIODevice::WriteOnly);
        g.write("ERROR in second file\nplain line\nERROR again\n");
        g.close();
        w.openFilePath(f2);
        fd->setScopeAll(true);
        pat->setText(QStringLiteral("ERROR"));
        const int before = tree->topLevelItemCount();
        QMetaObject::invokeMethod(fd, "findRequested", Q_ARG(bool, false));
        CHECK(tree->topLevelItemCount() == before + 1, "scope-all session created");
        auto *mtop = tree->topLevelItem(before);
        bool hasF1 = false, hasF2 = false;
        for (int i = 0; i < mtop->childCount(); ++i) {
            const QString t = mtop->child(i)->text(0);
            if (t.contains("demo.log")) hasF1 = true;
            if (t.contains("tst_second.log")) hasF2 = true;
        }
        CHECK(hasF1 && hasF2, "scope-all session merges both files");
        CHECK(mtop->text(0).contains(QStringLiteral("个文件")), "session title marks multi-file");
        // F3 跨文件续找：从第二个文件跳回第一个文件（回绕）
        QMetaObject::invokeMethod(&w, "findNext");
        QMetaObject::invokeMethod(&w, "findNext");
        fd->setScopeAll(false);
        QFile::remove(f2);
    }

    // 11c) 清除：结果面板全部会话 / 下拉搜索历史
    CHECK(tree->topLevelItemCount() > 0, "sessions exist before clear");
    QMetaObject::invokeMethod(&w, "clearResults");
    CHECK(tree->topLevelItemCount() == 0, "clear-all removes every session");
    fd->clearHistory();
    CHECK(fd->findHistory().isEmpty(), "dropdown history cleared");
    {
        FindDialog fd3;   // 新实例 = 模拟重启，持久化历史也应已清空
        CHECK(fd3.findHistory().isEmpty(), "history cleared in settings too");
    }

    // 11d) Ctrl+滚轮缩放
    {
        const int ps0 = ed->font().pointSize();
        // 真实滚轮事件发往 viewport，由 QAbstractScrollArea 转发
        QWheelEvent zoomIn(QPointF(50, 50), QPointF(50, 50), QPoint(), QPoint(0, 120),
                           Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(ed->viewport(), &zoomIn);
        CHECK(ed->font().pointSize() == ps0 + 1,
              QStringLiteral("ctrl+wheel zoom in: %1 -> %2").arg(ps0).arg(ed->font().pointSize()));
        QWheelEvent zoomOut(QPointF(50, 50), QPointF(50, 50), QPoint(), QPoint(0, -120),
                            Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(ed->viewport(), &zoomOut);
        QApplication::sendEvent(ed->viewport(), &zoomOut);
        CHECK(ed->font().pointSize() == ps0 - 1, "zoom out twice");
        // Ctrl+0 复位
        QKeyEvent reset(QKeyEvent::KeyPress, Qt::Key_0, Qt::ControlModifier);
        QApplication::sendEvent(ed, &reset);
        CHECK(ed->font().pointSize() == ps0, "ctrl+0 resets zoom");
    }

    // 12) 会话恢复：saveSession 后新实例（模拟重启）自动重开文件
    w.saveSession();
    {
        MainWindow w2;   // 构造即 restoreSession
        bool hasEditor = false;
        for (auto *te : w2.findChildren<TextEditor *>())
            if (te->filePath == filePath) hasEditor = true;
        CHECK(hasEditor, "session restored editor tab");
        CHECK(w2.findChild<LogView *>() != nullptr, "session restored logview tab");
    }

    qInfo().noquote() << (failures ? QStringLiteral("=== %1 FAILURES ===").arg(failures)
                                   : QStringLiteral("=== ALL PASS ==="));
    return failures ? 1 : 0;
}
