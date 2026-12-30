#include "ui/MainWindow.h"

#include "editor/LogView.h"
#include "editor/TextEditor.h"
#include "search/FindDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QDebug>
#include <QDialogButtonBox>
#include <QDir>
#include <QDateTime>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QInputDialog>
#include <QLineEdit>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QStyledItemDelegate>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextCodec>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>

static constexpr qint64 kLargeFileBytes = 64LL * 1024 * 1024;  // 超过则确认后以只读打开
static constexpr int kMaxMatches = 100000;                     // 单次扫描上限
static constexpr int kMaxLiveMatches = 20000;                  // 实时高亮上限
static constexpr int kMaxChildren = 10000;                     // 结果树每会话子项上限

// ---------------------------------------------------------------- helpers

static QString expandReplacement(const QString &rep, const QRegularExpressionMatch &m)
{
    QString out;
    for (int i = 0; i < rep.size(); ++i) {
        const QChar ch = rep.at(i);
        if (ch == QLatin1Char('\\') && i + 1 < rep.size()) {
            const QChar nx = rep.at(i + 1);
            if (nx.isDigit()) {
                const int g = nx.digitValue();
                if (g == 0)
                    out += m.captured(0);
                else if (g <= m.lastCapturedIndex())
                    out += m.captured(g);
                ++i;
                continue;
            }
            if (nx == QLatin1Char('n')) { out += QLatin1Char('\n'); ++i; continue; }
            if (nx == QLatin1Char('t')) { out += QLatin1Char('\t'); ++i; continue; }
            if (nx == QLatin1Char('r')) { out += QLatin1Char('\r'); ++i; continue; }
            if (nx == QLatin1Char('\\')) { out += QLatin1Char('\\'); ++i; continue; }
        }
        out += ch;
    }
    return out;
}

static QString detectCodec(const QByteArray &raw, QString *codecName)
{
    if (raw.startsWith("\xEF\xBB\xBF")) { *codecName = QStringLiteral("UTF-8 (BOM)"); return QString::fromUtf8(raw.mid(3)); }
    QTextCodec *utf8 = QTextCodec::codecForName("UTF-8");
    QTextCodec::ConverterState state;
    const QString text = utf8->toUnicode(raw.constData(), raw.size(), &state);
    if (state.invalidChars == 0) { *codecName = QStringLiteral("UTF-8"); return text; }
    QTextCodec *gbk = QTextCodec::codecForName("GBK");
    if (gbk) { *codecName = QStringLiteral("GBK"); return gbk->toUnicode(raw); }
    *codecName = QStringLiteral("System");
    return QString::fromLocal8Bit(raw);
}

// 结果树"内容"列自绘 delegate：绘制时合成匹配片段背景（借鉴 klogg HighlightedMatchRanges）
namespace {
class PreviewDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt,
               const QModelIndex &idx) const override
    {
        p->save();
        p->setClipRect(opt.rect);
        if (opt.state & QStyle::State_Selected)
            p->fillRect(opt.rect, opt.palette.brush(QPalette::Highlight));
        const MatchRec m = qvariant_cast<MatchRec>(idx.siblingAtColumn(0).data(Qt::UserRole));
        const QString text = idx.data(Qt::DisplayRole).toString();
        const QFontMetricsF fm(opt.font);
        // 捕获组按组号着色；无组时整匹配单色
        if (!m.groups.isEmpty()) {
            for (int g = 0; g < m.groups.size(); ++g) {
                const int c0 = m.groups.at(g).first;
                const int ln = m.groups.at(g).second;
                if (c0 < 0 || c0 >= text.length() || ln <= 0)
                    continue;
                const int x = opt.rect.left() + 3 + qRound(fm.horizontalAdvance(text.left(c0)));
                const int w = qRound(fm.horizontalAdvance(text.mid(c0, ln)));
                p->fillRect(QRect(x, opt.rect.top() + 1, w, opt.rect.height() - 2),
                            groupPalette(g));
            }
        } else if (m.line >= 0 && m.len > 0 && m.col < text.length()) {
            const int x = opt.rect.left() + 3 + qRound(fm.horizontalAdvance(text.left(m.col)));
            const int w = qRound(fm.horizontalAdvance(text.mid(m.col, m.len)));
            p->fillRect(QRect(x, opt.rect.top() + 1, w, opt.rect.height() - 2),
                        QColor(250, 200, 60, 180));
        }
        p->setPen(opt.palette.color((opt.state & QStyle::State_Selected)
                                        ? QPalette::HighlightedText : QPalette::Text));
        p->drawText(opt.rect.adjusted(3, 0, -3, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
        p->restore();
    }
};

// 9 组颜色标签槽位（借鉴 klogg QuickHighlighter）
struct LabelColor { const char *name; QColor color; };
const LabelColor kLabelColors[] = {
    {"红", QColor(240, 120, 120, 110)}, {"橙", QColor(245, 170, 90, 110)},
    {"黄", QColor(250, 220, 100, 110)}, {"绿", QColor(140, 220, 140, 110)},
    {"青", QColor(120, 215, 220, 110)}, {"蓝", QColor(130, 170, 250, 110)},
    {"紫", QColor(190, 140, 240, 110)}, {"粉", QColor(245, 140, 200, 110)},
    {"灰", QColor(170, 170, 170, 110)},
};
constexpr int kLabelCount = int(sizeof(kLabelColors) / sizeof(kLabelColors[0]));
} // namespace

// ---------------------------------------------------------------- MainWindow

MainWindow::MainWindow()
{
    setWindowTitle(QStringLiteral("Linux Notepad"));
    setWindowIcon(QIcon::fromTheme(QStringLiteral("accessories-text-editor")));

    tabs_ = new QTabWidget(this);
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    tabs_->setDocumentMode(true);
    setCentralWidget(tabs_);

    resultsTree_ = new QTreeWidget;
    resultsTree_->setColumnCount(1);
    resultsTree_->setHeaderLabels({QStringLiteral("内容（双击跳回原文并定位匹配片段，悬停看行:列）")});
    resultsTree_->setAlternatingRowColors(true);
    resultsTree_->setRootIsDecorated(true);
    resultsTree_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    resultsTree_->setItemDelegateForColumn(0, new PreviewDelegate(resultsTree_));
    // 横向滚动：列宽可拖拽 + 按内容自适应（见 fillSessionChildren），超出视口出现水平滚动条
    resultsTree_->header()->setStretchLastSection(false);
    resultsTree_->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    resultsTree_->setColumnWidth(0, 1600);
    resultsTree_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    resultsDock_ = new QDockWidget(QStringLiteral("搜索结果"), this);
    resultsDock_->setWidget(resultsTree_);
    resultsDock_->setAllowedAreas(Qt::BottomDockWidgetArea | Qt::TopDockWidgetArea);
    addDockWidget(Qt::BottomDockWidgetArea, resultsDock_);
    resultsDock_->resize(600, 240);

    posLabel_ = new QLabel;
    sizeLabel_ = new QLabel;
    encLabel_ = new QLabel;
    eolLabel_ = new QLabel;
    statusBar()->addWidget(posLabel_, 1);
    statusBar()->addWidget(sizeLabel_, 1);
    statusBar()->addPermanentWidget(encLabel_);
    statusBar()->addPermanentWidget(eolLabel_);

    findDlg_ = new FindDialog(this);
    connect(findDlg_, &FindDialog::findRequested, this,
            [this](bool backward) { doFind(backward, true); });
    connect(findDlg_, &FindDialog::markAllRequested, this, &MainWindow::markAll);
    connect(findDlg_, &FindDialog::clearHighlightRequested, this, &MainWindow::clearHighlight);
    connect(findDlg_, &FindDialog::keepResultsRequested, this, &MainWindow::createFilterView);
    connect(findDlg_, &FindDialog::liveHighlight, this, &MainWindow::liveHighlight);
    connect(findDlg_, &FindDialog::replaceRequested, this, &MainWindow::doReplace);
    connect(findDlg_, &FindDialog::replaceAllRequested, this, &MainWindow::doReplaceAll);

    // ---- actions ----
    auto *fileMenu = menuBar()->addMenu(QStringLiteral("文件(&F)"));
    QAction *actNew = fileMenu->addAction(QStringLiteral("新建(&N)"), this, &MainWindow::newFile, QKeySequence::New);
    QAction *actOpen = fileMenu->addAction(QStringLiteral("打开…(&O)"), this, &MainWindow::openFileDialog, QKeySequence::Open);
    fileMenu->addAction(QStringLiteral("按路径打开…(&P)"), this, &MainWindow::openPathDialog,
                        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    QAction *actSave = fileMenu->addAction(QStringLiteral("保存(&S)"), this, &MainWindow::saveCurrent, QKeySequence::Save);
    QAction *actSaveAs = fileMenu->addAction(QStringLiteral("另存为…(&A)"), this, &MainWindow::saveAs, QKeySequence::SaveAs);
    QAction *actClose = fileMenu->addAction(QStringLiteral("关闭标签页(&W)"), this,
        [this] { closeTab(tabs_->currentIndex()); }, QKeySequence::Close);
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("退出(&Q)"), this, &QWidget::close, QKeySequence::Quit);

    auto *searchMenu = menuBar()->addMenu(QStringLiteral("搜索(&S)"));
    QAction *actFind = searchMenu->addAction(QStringLiteral("查找 / 替换…(&F)"), this,
        &MainWindow::showFindDialog, QKeySequence::Find);
    searchMenu->addAction(QStringLiteral("查找下一个(&G)"), this, &MainWindow::findNext, QKeySequence(Qt::Key_F3));
    searchMenu->addAction(QStringLiteral("查找上一个"), this, &MainWindow::findPrevious, QKeySequence(Qt::SHIFT | Qt::Key_F3));
    searchMenu->addAction(QStringLiteral("跳转到行(&G)"), this, &MainWindow::gotoLineDialog, QKeySequence(Qt::CTRL | Qt::Key_G));
    searchMenu->addSeparator();
    QAction *actMark = searchMenu->addAction(QStringLiteral("保存并高亮全部匹配(&M)"), this,
        &MainWindow::markAll, QKeySequence(Qt::ALT | Qt::Key_F7));
    searchMenu->addAction(QStringLiteral("新建过滤视图（可编辑/可二次过滤）(&V)"), this,
        &MainWindow::createFilterView, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    searchMenu->addAction(QStringLiteral("清除高亮"), this, &MainWindow::clearHighlight);
    searchMenu->addAction(QStringLiteral("清除所有标记"), this, &MainWindow::clearAllMarks);
    auto *labelMenu = searchMenu->addMenu(QStringLiteral("颜色标签（先选中一个词）(&L)"));
    for (int i = 0; i < kLabelCount; ++i) {
        auto *act = labelMenu->addAction(QStringLiteral("%1色标签").arg(kLabelColors[i].name));
        act->setShortcut(QKeySequence(Qt::ALT | Qt::Key_1 + i));
        connect(act, &QAction::triggered, this, [this, i] { applyColorLabel(i); });
    }
    labelMenu->addSeparator();
    labelMenu->addAction(QStringLiteral("自定义颜色高亮选中词…"), this,
                         &MainWindow::highlightSelectionCustomColor,
                         QKeySequence(Qt::CTRL | Qt::Key_M));
    labelMenu->addAction(QStringLiteral("清除词级高亮"), this, &MainWindow::clearColorLabels);
    searchMenu->addSeparator();
    searchMenu->addAction(QStringLiteral("清空结果面板"), this, &MainWindow::clearResults);
    searchMenu->addAction(QStringLiteral("清除搜索历史（下拉记录）"), findDlg_, &FindDialog::clearHistory);
    searchMenu->addSeparator();
    searchMenu->addAction(QStringLiteral("切换书签(&B)"), this, &MainWindow::toggleBookmark, QKeySequence(Qt::CTRL | Qt::Key_F2));
    searchMenu->addAction(QStringLiteral("下一个书签"), this, &MainWindow::nextBookmark, QKeySequence(Qt::Key_F2));
    searchMenu->addAction(QStringLiteral("上一个书签"), this, &MainWindow::prevBookmark, QKeySequence(Qt::SHIFT | Qt::Key_F2));

    auto *viewMenu = menuBar()->addMenu(QStringLiteral("视图(&V)"));
    viewMenu->addAction(resultsDock_->toggleViewAction());
    auto *toggleStatus = viewMenu->addAction(QStringLiteral("状态栏"));
    toggleStatus->setCheckable(true);
    toggleStatus->setChecked(true);
    connect(toggleStatus, &QAction::toggled, this,
            [this](bool on) { if (statusBar()) statusBar()->setVisible(on); });

    auto *helpMenu = menuBar()->addMenu(QStringLiteral("帮助(&H)"));
    helpMenu->addAction(QStringLiteral("关于"), this, [this] {
        QMessageBox::about(this, QStringLiteral("关于 Linux Notepad"),
            QStringLiteral("<b>Linux Notepad</b> v%1<br/>"
                           "目标：Linux 上的 Notepad++ 式体验 —— 可编辑、可新建、"
                           "正则过滤结果累积保留、匹配/书签高亮。")
                .arg(QStringLiteral(APP_VERSION)));
    });

    auto *tb = addToolBar(QStringLiteral("主工具栏"));
    tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    tb->addAction(actNew);
    tb->addAction(actOpen);
    tb->addAction(actSave);
    tb->addSeparator();
    tb->addAction(actFind);
    tb->addAction(actMark);

    connect(tabs_, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    connect(tabs_, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
    connect(resultsTree_, &QTreeWidget::itemActivated, this, &MainWindow::onResultActivated);
    // 单击也跳转（klogg 行为）：避免双击被 WM/触摸板拆成两次单击时"没反应"
    connect(resultsTree_, &QTreeWidget::itemClicked, this, &MainWindow::onResultItem);

    // 结果树右键：复制整行 / 会话操作 / 清除所有搜索结果
    resultsTree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(resultsTree_, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint &pos) {
                QTreeWidgetItem *item = resultsTree_->itemAt(pos);
                QMenu menu(this);
                if (item) {
                    if (item->parent()) {
                        menu.addAction(QStringLiteral("复制整行"), [this, item] {
                            MatchRec m = qvariant_cast<MatchRec>(item->data(0, Qt::UserRole));
                            if (!m.preview.isEmpty() || m.line >= 0)
                                QApplication::clipboard()->setText(m.preview);
                        });
                    } else {
                        menu.addAction(QStringLiteral("用正则再过滤本会话…"), [this, item] {
                            refilterSession(item);
                        });
                        menu.addAction(QStringLiteral("重新搜索此会话（更新位置）"), [this, item] {
                            rerunSession(item);
                        });
                    }
                    menu.addAction(QStringLiteral("删除此会话"), [this, item] {
                        QTreeWidgetItem *top = item->parent() ? item->parent() : item;
                        if (top == activeSession_)
                            activeSession_ = nullptr;
                        delete top;
                    });
                }
                const int n = resultsTree_->topLevelItemCount();
                if (n > 0) {
                    if (item)
                        menu.addSeparator();
                    menu.addAction(QStringLiteral("清除所有搜索结果（%1 个会话）").arg(n),
                                   [this, n] {
                                       if (QMessageBox::question(
                                               this, QStringLiteral("清除所有搜索结果"),
                                               QStringLiteral("确定删除全部 %1 个搜索会话？"
                                                                "（只清结果面板，不影响文档与高亮）")
                                                   .arg(n),
                                               QMessageBox::Yes | QMessageBox::No)
                                           != QMessageBox::Yes)
                                           return;
                                       clearResults();
                                       statusBar()->showMessage(
                                           QStringLiteral("已清除 %1 个搜索会话").arg(n), 3000);
                                   });
                }
                if (!menu.isEmpty())
                    menu.exec(resultsTree_->mapToGlobal(pos));
            });

    QSettings settings(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    restoreGeometry(settings.value("geometry").toByteArray());

    if (!restoreSession())
        newFile();
}

void MainWindow::saveSession()
{
    QSettings st(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    // 扁平存储：session/tabs = "类型|路径|行|列" 列表（路径中的 | 转义为 %）
    QStringList entries;
    for (int i = 0; i < tabs_->count(); ++i) {
        QWidget *w = tabs_->widget(i);
        if (auto *te = qobject_cast<TextEditor *>(w)) {
            if (te->isFilterView || te->filePath.isEmpty())
                continue;   // 过滤页是派生内容、未保存空文档：不恢复
            const QString esc = QString(te->filePath).replace(QLatin1Char('|'), QLatin1Char('%'));
            entries << QStringLiteral("E|%1|%2|%3")
                           .arg(esc)
                           .arg(te->textCursor().blockNumber())
                           .arg(te->textCursor().positionInBlock());
        } else if (auto *lv = qobject_cast<LogView *>(w)) {
            const QString esc = QString(lv->filePath()).replace(QLatin1Char('|'), QLatin1Char('%'));
            entries << QStringLiteral("L|%1|%2|0").arg(esc).arg(lv->cursorLine());
        }
    }
    st.setValue("session/tabs", entries);
    st.setValue("session/active", tabs_->currentIndex());
}

bool MainWindow::restoreSession()
{
    QSettings st(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    const QStringList tabs = st.value("session/tabs").toStringList();
    if (tabs.isEmpty())
        return false;
    restoring_ = true;
    int restored = 0;
    for (const QString &entry : tabs) {
        const QStringList f = entry.split(QLatin1Char('|'));
        if (f.size() != 4)
            continue;
        QString path = f.at(1);
        path.replace(QLatin1Char('%'), QLatin1Char('|'));
        if (!QFile::exists(path))
            continue;   // 文件已删除/移动：跳过
        const int line = f.at(2).toInt();
        const int col = f.at(3).toInt();
        if (f.at(0) == QLatin1String("L")) {
            openLogView(path);
            if (auto *lv = qobject_cast<LogView *>(tabs_->currentWidget()))
                lv->gotoLine(line);
        } else {
            openFilePath(path);
            if (auto *te = qobject_cast<TextEditor *>(tabs_->currentWidget()))
                te->gotoAndSelect(line, col, 0);
        }
        ++restored;
    }
    restoring_ = false;
    if (restored == 0)
        return false;
    const int active = st.value("session/active", 0).toInt();
    tabs_->setCurrentIndex(qBound(0, active, tabs_->count() - 1));
    statusBar()->showMessage(QStringLiteral("已恢复上次会话：%1 个文件").arg(restored), 4000);
    return true;
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (anyDirty()) {
        const auto ret = QMessageBox::question(this, QStringLiteral("未保存的修改"),
            QStringLiteral("存在未保存的文档，确定退出吗？"),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (ret == QMessageBox::Cancel) { e->ignore(); return; }
        if (ret == QMessageBox::Save) {
            for (int i = 0; i < tabs_->count(); ++i) {
                tabs_->setCurrentIndex(i);
                if (!saveCurrent()) { e->ignore(); return; }
            }
        }
    }
    QSettings settings(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    settings.setValue("geometry", saveGeometry());
    saveSession();   // NPP/klogg 式：下次启动自动重开这些文件
    e->accept();
}

bool MainWindow::anyDirty() const
{
    for (int i = 0; i < tabs_->count(); ++i) {
        auto *ed = qobject_cast<TextEditor *>(tabs_->widget(i));
        if (ed && ed->document()->isModified())
            return true;
    }
    return false;
}

TextEditor *MainWindow::currentEditor() const
{
    return qobject_cast<TextEditor *>(tabs_->currentWidget());
}

// ---- M4：TextEditor / LogView 双视图统一分发（借鉴 klogg ViewInterface）----

QObject *MainWindow::currentDoc() const
{
    QWidget *w = tabs_->currentWidget();
    if (qobject_cast<TextEditor *>(w) || qobject_cast<LogView *>(w))
        return w;
    return nullptr;
}

QString MainWindow::docName(QObject *doc) const
{
    if (auto *lv = qobject_cast<LogView *>(doc))
        return lv->viewName();
    if (auto *te = qobject_cast<TextEditor *>(doc))
        return tabLabel(te);
    return {};
}

int MainWindow::docLineCount(QObject *doc) const
{
    if (auto *lv = qobject_cast<LogView *>(doc))
        return lv->lineCount();
    if (auto *te = qobject_cast<TextEditor *>(doc))
        return te->document()->blockCount();
    return 0;
}

QString MainWindow::docLineText(QObject *doc, int line) const
{
    if (auto *lv = qobject_cast<LogView *>(doc))
        return lv->lineText(line);
    if (auto *te = qobject_cast<TextEditor *>(doc)) {
        QTextBlock b = te->document()->findBlockByNumber(line);
        return b.isValid() ? b.text() : QString();
    }
    return {};
}

void MainWindow::docSetHits(QObject *doc, const QVector<MatchRec> &matches)
{
    QVector<int> lines;
    int last = -1;
    for (const MatchRec &m : matches)
        if (m.line != last) { lines.append(m.line); last = m.line; }
    if (auto *lv = qobject_cast<LogView *>(doc)) {
        lv->setHitLines(lines);
        lv->setGroupHits(matches);
    } else if (auto *te = qobject_cast<TextEditor *>(doc)) {
        te->setHitLines(lines);
        te->setGroupHits(matches);
    }
}

void MainWindow::docClearHits(QObject *doc)
{
    if (auto *lv = qobject_cast<LogView *>(doc))
        lv->clearHits();
    else if (auto *te = qobject_cast<TextEditor *>(doc))
        te->clearHits();
}

TextEditor *MainWindow::addEditorTab()
{
    auto *ed = new TextEditor;
    ++untitledCount_;
    ed->untitledIndex = untitledCount_;

    connect(ed, &TextEditor::cursorMoved, this, &MainWindow::updateStatusBar);
    connect(ed, &TextEditor::zoomChanged, this, [this](int ps) {
        statusBar()->showMessage(QStringLiteral("字号 %1 pt（Ctrl+滚轮缩放，Ctrl+0 复位）").arg(ps), 2000);
    });
    connect(ed, &QPlainTextEdit::textChanged, this, [this, ed] {
        if (currentEditor() == ed)
            activeSession_ = nullptr;   // 文档变化后缓存的匹配位置失效
        markSessionsStale(ed);          // M3：结果树中标记该文档的会话已过期
    });
    // 右键菜单：在标准菜单顶部加"高亮选中词"区（klogg/NPP 交互）
    ed->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ed, &QWidget::customContextMenuRequested, this, [this, ed](const QPoint &pos) {
        QMenu *menu = ed->createStandardContextMenu();
        const QString word = ed->textCursor().selectedText().trimmed();
        const bool ok = !word.isEmpty() && word.size() <= 120 && !word.contains(QChar(0x2029));
        if (ok) {
            auto *actYellow = new QAction(QStringLiteral("高亮全部「%1」（黄色）").arg(word.left(20)), menu);
            connect(actYellow, &QAction::triggered, ed,
                    [ed, word] { ed->addWordHighlight(word, QColor(250, 220, 100, 150)); });
            auto *actCustom = new QAction(QStringLiteral("自定义颜色高亮「%1」…").arg(word.left(20)), menu);
            connect(actCustom, &QAction::triggered, this,
                    &MainWindow::highlightSelectionCustomColor);
            QAction *first = menu->actions().isEmpty() ? nullptr : menu->actions().first();
            menu->insertAction(first, actYellow);
            menu->insertAction(first, actCustom);
            menu->insertSeparator(first);
        }
        menu->exec(ed->mapToGlobal(pos));
        delete menu;
    });
    connect(ed->document(), &QTextDocument::modificationChanged, this,
            [this, ed] { refreshTabLabel(ed); updateTitle(); });

    tabs_->addTab(ed, tabLabel(ed));
    tabs_->setCurrentWidget(ed);
    updateStatusBar();
    updateTitle();
    return ed;
}

void MainWindow::newFile()
{
    addEditorTab()->setFocus();
    statusBar()->showMessage(QStringLiteral("已新建空白文档"), 2000);
}

int MainWindow::tabIndexOf(const TextEditor *ed) const
{
    for (int i = 0; i < tabs_->count(); ++i)
        if (tabs_->widget(i) == ed)
            return i;
    return -1;
}

QString MainWindow::tabLabel(const TextEditor *ed) const
{
    if (!ed->titleOverride.isEmpty())
        return ed->titleOverride;
    if (ed->filePath.isEmpty())
        return QStringLiteral("未标题-%1").arg(ed->untitledIndex);
    return QFileInfo(ed->filePath).fileName();
}

void MainWindow::createFilterView()
{
    QObject *doc = currentDoc();
    if (!doc)
        return;
    QString pattern = findDlg_->pattern();
    if (pattern.isEmpty()) {
        bool ok = false;
        pattern = QInputDialog::getText(this, QStringLiteral("新建过滤视图"),
                                        QStringLiteral("正则/文本过滤（匹配的行进入新可编辑标签页）："),
                                        QLineEdit::Normal, QString(), &ok);
        if (!ok || pattern.isEmpty())
            return;
        findDlg_->setPatternText(pattern);
    }
    QString err;
    const QRegularExpression re = buildRegex(pattern, &err);
    if (!re.isValid()) {
        QMessageBox::warning(this, QStringLiteral("过滤"), err);
        return;
    }

    // 查找范围：当前文件 / 全部打开的文件（多源过滤页，每行记住自己的源文档）
    const QVector<QObject *> docs = findDlg_->scopeAll() ? allDocs()
                                                         : QVector<QObject *>{doc};
    const bool multi = docs.size() > 1;
    int total = 0;
    for (QObject *d : docs)
        total += docLineCount(d);
    QVector<MatchRec> matches;
    for (QObject *d : docs)
        matches += scanMatches(d, re);

    QStringList kept;
    QVector<int> srcLines;
    QVector<QPointer<QObject>> srcDocs;
    QObject *lastDoc = nullptr;
    int lastLine = -1;
    qint64 bytes = 0;
    bool capped = false;
    for (const MatchRec &m : matches) {
        if (m.doc == lastDoc && m.line == lastLine)
            continue;   // 同一行多处匹配只导出一次
        lastDoc = m.doc;
        lastLine = m.line;
        if (kept.size() >= 500000 || bytes > 150LL * 1024 * 1024) {  // 可编辑页容量上限
            capped = true;
            break;
        }
        const QString t = docLineText(m.doc, m.line);
        bytes += t.size() * 2;
        kept.append(t);
        srcLines.append(m.line);
        srcDocs.append(m.doc);
    }

    auto *view = addEditorTab();
    view->setPlainText(kept.join(QLatin1Char('\n')));
    view->isFilterView = true;
    view->filterSourceDocs = srcDocs;
    view->filterSourceLines = srcLines;
    view->titleOverride = QStringLiteral("◇过滤[%1] ← %2")
                              .arg(pattern, multi ? QStringLiteral("%1 个文件").arg(docs.size())
                                                  : docName(doc));
    if (view->titleOverride.size() > 48)
        view->titleOverride = view->titleOverride.left(45) + QStringLiteral("…");
    view->document()->setModified(false);
    refreshTabLabel(view);
    connect(view, &TextEditor::lineDoubleClicked, this, [this, view](int line) {
        jumpToFilterSource(view, line);
    });
    view->setFocus();
    statusBar()->showMessage(QStringLiteral("%1 行中匹配 %2 行%3 → 已生成【%4】："
                                            "可编辑、可继续过滤（旧视图保留不覆盖），双击行跳回原文")
                                 .arg(total).arg(srcLines.size())
                                 .arg(capped ? QStringLiteral("（可编辑页已达容量上限，其余未导出）") : QString())
                                 .arg(view->titleOverride), 8000);
}

void MainWindow::jumpToFilterSource(TextEditor *view, int line)
{
    if (!view->isFilterView || line < 0 || line >= view->filterSourceLines.size())
        return;
    QObject *src = line < view->filterSourceDocs.size() ? view->filterSourceDocs.at(line).data()
                                                        : nullptr;
    if (!src) {
        statusBar()->showMessage(QStringLiteral("源文档已关闭，无法跳转"), 3000);
        return;
    }
    MatchRec m;
    m.doc = src;
    m.line = view->filterSourceLines.at(line);
    jumpTo(m);
}

void MainWindow::refreshTabLabel(TextEditor *ed)
{
    const int idx = tabIndexOf(ed);
    if (idx < 0)
        return;
    tabs_->setTabText(idx, (ed->document()->isModified() ? QStringLiteral("● ") : QString())
                           + tabLabel(ed));
    tabs_->setTabToolTip(idx, ed->filePath);
}

void MainWindow::updateTitle()
{
    QString name;
    if (auto *ed = currentEditor())
        name = (ed->document()->isModified() ? QStringLiteral("● ") : QString()) + tabLabel(ed);
    else if (auto *lv = qobject_cast<LogView *>(tabs_->currentWidget()))
        name = lv->viewName();
    setWindowTitle(name.isEmpty() ? QStringLiteral("Linux Notepad")
                                  : QStringLiteral("%1 — Linux Notepad").arg(name));
}

void MainWindow::openFileDialog()
{
    QSettings settings(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    const QString dir = settings.value("lastDir").toString();
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("打开文件"), dir);
    if (!path.isEmpty())
        openFilePath(path);
}

void MainWindow::openPathDialog()
{
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("按路径打开文件"));
    auto *lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(QStringLiteral("输入文件完整路径（支持 ~ 开头，带历史记录）：")));
    auto *combo = new QComboBox;
    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    combo->setMinimumWidth(560);
    QSettings st(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    combo->addItems(st.value("pathHistory").toStringList());
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Open | QDialogButtonBox::Cancel);
    lay->addWidget(combo);
    lay->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    combo->lineEdit()->setClearButtonEnabled(true);
    combo->lineEdit()->setFocus();
    if (dlg.exec() != QDialog::Accepted)
        return;
    QString path = combo->currentText().trimmed();
    path.remove(QLatin1Char('"'));   // 兼容从终端复制的带引号路径
    if (path.startsWith(QLatin1Char('~')))
        path = QDir::homePath() + path.mid(1);
    QFileInfo fi(path);
    if (!fi.exists()) {
        QMessageBox::warning(this, QStringLiteral("路径不存在"), fi.absoluteFilePath());
        return;
    }
    if (fi.isDir()) {
        QMessageBox::warning(this, QStringLiteral("是目录"),
                             QStringLiteral("请选择目录下的文件：%1").arg(fi.absoluteFilePath()));
        return;
    }
    QStringList hist = st.value("pathHistory").toStringList();
    hist.removeAll(fi.absoluteFilePath());
    hist.prepend(fi.absoluteFilePath());
    while (hist.size() > 10)
        hist.removeLast();
    st.setValue("pathHistory", hist);
    openFilePath(fi.absoluteFilePath());
}

void MainWindow::gotoLineDialog()
{
    QObject *doc = currentDoc();
    if (!doc)
        return;
    const int total = docLineCount(doc);
    bool ok = false;
    const QString s = QInputDialog::getText(this, QStringLiteral("跳转到行"),
                                            QStringLiteral("行号（1 - %1）：").arg(total),
                                            QLineEdit::Normal, QString(), &ok);
    if (!ok)
        return;
    const int line = s.trimmed().toInt(&ok) - 1;
    if (!ok || line < 0 || line >= total) {
        statusBar()->showMessage(QStringLiteral("无效行号（有效范围 1 - %1）").arg(total), 3000);
        return;
    }
    MatchRec m;
    m.doc = doc;
    m.line = line;
    jumpTo(m);
}

void MainWindow::openLogView(const QString &path)
{
    // 去重：同路径已以大文件视图打开则激活（与 openFilePath 一致；
    // 否则 --logview 重复调用/会话恢复会产生多个同文件标签）
    for (int i = 0; i < tabs_->count(); ++i) {
        if (auto *exist = qobject_cast<LogView *>(tabs_->widget(i))) {
            if (exist->filePath() == path) {
                tabs_->setCurrentIndex(i);
                return;
            }
        }
    }
    auto *lv = new LogView;
    tabs_->addTab(lv, QFileInfo(path).fileName());
    tabs_->setCurrentWidget(lv);
    bool partial = false;
    QString err;
    if (!lv->openFile(path, &partial, &err)) {
        QMessageBox::warning(this, QStringLiteral("打开失败"),
                             QStringLiteral("无法打开大文件：%1\n%2").arg(path, err));
        delete lv;
        if (tabs_->count() == 0)
            newFile();
        return;
    }
    connect(lv, &LogView::cursorMoved, this, &MainWindow::updateStatusBar);
    connect(lv, &LogView::zoomChanged, this, [this](int ps) {
        statusBar()->showMessage(QStringLiteral("字号 %1 pt（Ctrl+滚轮缩放，Ctrl+0 复位）").arg(ps), 2000);
    });
    const int idx = tabs_->indexOf(lv);
    tabs_->setTabText(idx, lv->viewName() + (partial ? QStringLiteral(" [索引不完整]") : QString()));
    tabs_->setTabToolTip(idx, path);
    lv->setFocus();
    updateStatusBar();
    updateTitle();
    statusBar()->showMessage(QStringLiteral("大文件视图：%1 行 / %2 MB%3 —— Ctrl+F 搜索、"
                                            "Ctrl+Shift+F 导出过滤结果、F2 书签、点击行号槽加书签")
                                 .arg(lv->lineCount())
                                 .arg(lv->fileSize() / 1024 / 1024)
                                 .arg(partial ? QStringLiteral("（索引被取消，仅部分）") : QString()),
                             8000);
}

void MainWindow::openFilePath(const QString &path)
{
    const QFileInfo fi(path);
    // 已打开则激活（两种视图都查）
    for (int i = 0; i < tabs_->count(); ++i) {
        QWidget *w = tabs_->widget(i);
        QString p;
        if (auto *ed = qobject_cast<TextEditor *>(w))
            p = ed->filePath;
        else if (auto *lv = qobject_cast<LogView *>(w))
            p = lv->filePath();
        if (!p.isEmpty() && p == fi.absoluteFilePath()) {
            tabs_->setCurrentIndex(i);
            return;
        }
    }

    const qint64 size = fi.size();
    if (size > kLargeFileBytes && restoring_) {
        openLogView(fi.absoluteFilePath());   // 会话恢复不弹窗，按安全默认走大文件视图
        return;
    }
    if (size > kLargeFileBytes) {
        // M4：大文件走 LogView（mmap+行索引，低内存），也可强制可编辑加载
        QMessageBox box(this);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(QStringLiteral("大文件"));
        box.setText(QStringLiteral("文件 %1（%2 MB）超过 %3 MB。")
                        .arg(fi.fileName()).arg(size / 1024 / 1024)
                        .arg(kLargeFileBytes / 1024 / 1024));
        box.setInformativeText(QStringLiteral(
            "【大文件视图】mmap + 行偏移索引，内存占用低、滚动流畅；只读，"
            "支持搜索/高亮/书签/导出过滤结果到可编辑页。\n"
            "【强制可编辑】整个文件载入编辑器（内存约为文件 2 倍，可能较慢）。"));
        auto *logBtn = box.addButton(QStringLiteral("大文件视图（推荐）"), QMessageBox::AcceptRole);
        box.addButton(QStringLiteral("强制可编辑加载"), QMessageBox::DestructiveRole);
        box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() == logBtn)
            openLogView(fi.absoluteFilePath());
        return;
    }

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, QStringLiteral("打开失败"),
                             QStringLiteral("无法读取文件：%1\n%2").arg(path, f.errorString()));
        return;
    }
    bool forceReadOnly = false;

    const QByteArray raw = f.readAll();
    f.close();

    QString codecName;
    QString text = detectCodec(raw, &codecName);
    int eol = 0;
    if (raw.contains("\r\n"))
        eol = 1;
    else if (raw.contains('\r'))
        eol = 2;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    auto *ed = addEditorTab();
    ed->filePath = fi.absoluteFilePath();
    ed->codecName = codecName;
    ed->eolMode = eol;
    ed->setPlainText(text);
    if (forceReadOnly)
        ed->setReadOnly(true);
    ed->document()->setModified(false);
    refreshTabLabel(ed);
    updateTitle();
    ed->setFocus();

    QSettings settings(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    settings.setValue("lastDir", fi.absolutePath());
    statusBar()->showMessage(QStringLiteral("已打开 %1（%2，%3 行）")
                                 .arg(fi.absoluteFilePath(), codecName)
                                 .arg(ed->document()->blockCount()), 4000);
}

bool MainWindow::saveCurrent()
{
    auto *ed = currentEditor();
    if (!ed)
        return false;
    if (ed->filePath.isEmpty())
        return saveAs();

    QString text = ed->toPlainText();
    if (ed->eolMode == 1)
        text.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
    else if (ed->eolMode == 2)
        text.replace(QLatin1Char('\n'), QStringLiteral("\r"));

    QByteArray name = ed->codecName.toLatin1();
    if (name.contains('('))
        name = "UTF-8";  // "UTF-8 (BOM)" 回退
    QTextCodec *codec = QTextCodec::codecForName(name);
    if (!codec)
        codec = QTextCodec::codecForName("UTF-8");
    const QByteArray data = codec->fromUnicode(text);

    QFile f(ed->filePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("保存失败"), f.errorString());
        return false;
    }
    f.write(data);
    f.close();
    ed->document()->setModified(false);
    refreshTabLabel(ed);
    statusBar()->showMessage(QStringLiteral("已保存 %1").arg(ed->filePath), 2000);
    return true;
}

bool MainWindow::saveAs()
{
    auto *ed = currentEditor();
    if (!ed)
        return false;
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("另存为"),
        ed->filePath.isEmpty() ? tabLabel(ed) : ed->filePath);
    if (path.isEmpty())
        return false;
    ed->filePath = QFileInfo(path).absoluteFilePath();
    ed->codecName = QStringLiteral("UTF-8");
    refreshTabLabel(ed);
    updateTitle();
    return saveCurrent();
}

void MainWindow::closeTab(int index)
{
    QWidget *w = tabs_->widget(index);
    auto *ed = qobject_cast<TextEditor *>(w);
    auto *lv = qobject_cast<LogView *>(w);
    if (!ed && !lv)
        return;
    if (ed && ed->document()->isModified()) {
        const auto ret = QMessageBox::question(this, QStringLiteral("未保存的修改"),
            QStringLiteral("“%1” 有未保存的修改，保存吗？").arg(tabLabel(ed)),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (ret == QMessageBox::Cancel)
            return;
        if (ret == QMessageBox::Save) {
            tabs_->setCurrentIndex(index);
            if (!saveCurrent())
                return;
        }
    }
    if (activeSession_) {
        // 会话属于被关闭文档则失效
        bool owned = false;
        for (int i = 0; i < activeSession_->childCount(); ++i) {
            MatchRec m = qvariant_cast<MatchRec>(activeSession_->child(i)->data(0, Qt::UserRole));
            if (m.doc == w) { owned = true; break; }
        }
        if (owned)
            activeSession_ = nullptr;
    }
    delete w;
    if (tabs_->count() == 0)
        newFile();
}

// ---------------------------------------------------------------- search

QRegularExpression MainWindow::makeRegex(const QString &pattern, bool regex, bool cs, bool ww,
                                         QString *err) const
{
    QString pat = pattern;
    if (!regex)
        pat = QRegularExpression::escape(pat);
    if (ww)
        pat = QStringLiteral("\\b(?:%1)\\b").arg(pat);
    QRegularExpression::PatternOptions opts = QRegularExpression::UseUnicodePropertiesOption;
    if (!cs)
        opts |= QRegularExpression::CaseInsensitiveOption;
    QRegularExpression re(pat, opts);
    if (!re.isValid() && err)
        *err = QStringLiteral("正则表达式无效：%1\n%2 (offset %3)")
                   .arg(pat, re.errorString()).arg(re.patternErrorOffset());
    return re;
}

QRegularExpression MainWindow::buildRegex(const QString &pattern, QString *err) const
{
    return makeRegex(pattern, findDlg_->useRegex(), findDlg_->caseSensitive(),
                     findDlg_->wholeWord(), err);
}

QVector<MatchRec> MainWindow::scanMatches(QObject *doc, const QRegularExpression &re) const
{
    QVector<MatchRec> out;
    if (!re.isValid())
        return out;
    if (auto *lv = qobject_cast<LogView *>(doc)) {
        // 大文件：直接扫 mmap 行，带进度/取消
        bool cancelled = false;
        out = const_cast<LogView *>(lv)->scanMatchesSync(re, kMaxMatches, &cancelled);
        for (MatchRec &m : out)
            m.doc = doc;
        return out;
    }
    auto *ed = qobject_cast<TextEditor *>(doc);
    if (!ed)
        return out;
    for (QTextBlock b = ed->document()->firstBlock(); b.isValid(); b = b.next()) {
        const QString line = b.text();
        if (line.isEmpty())
            continue;
        QRegularExpressionMatchIterator it = re.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0)  // 跳过空匹配，避免死循环式刷屏
                continue;
            MatchRec rec{ed, b.blockNumber(), m.capturedStart(),
                         m.capturedLength(), line.left(600)};
            const int ng = m.lastCapturedIndex();   // 捕获组区间 → 按组着色
            for (int g = 1; g <= ng; ++g)
                if (m.capturedStart(g) >= 0 && m.capturedLength(g) > 0)
                    rec.groups.append({m.capturedStart(g), m.capturedLength(g)});
            out.append(rec);
            if (out.size() >= kMaxMatches)
                return out;
        }
    }
    return out;
}

void MainWindow::fillSessionChildren(QTreeWidgetItem *top, const QString &fileName,
                                     const QVector<MatchRec> &matches, bool truncated,
                                     bool showFile)
{
    Q_UNUSED(fileName)
    const int shown = qMin(matches.size(), kMaxChildren);
    int maxChars = 0;
    for (int i = 0; i < shown; ++i) {
        const MatchRec &m = matches.at(i);
        auto *child = new QTreeWidgetItem(top);
        // 单文件：只显示内容（行:列在 tooltip）；跨文件会话：内容前带 文件名:行:列
        const QString pos = showFile
            ? QStringLiteral("%1:%2:%3  ").arg(docName(m.doc.data())).arg(m.line + 1).arg(m.col + 1)
            : QString();
        child->setText(0, pos + m.preview);
        child->setToolTip(0, QStringLiteral("%1行 %2，列 %3\n%4")
                                 .arg(showFile ? docName(m.doc.data()) + QStringLiteral("  ") : QString())
                                 .arg(m.line + 1).arg(m.col + 1).arg(m.preview));
        child->setData(0, Qt::UserRole, QVariant::fromValue(m));
        maxChars = qMax(maxChars, int(child->text(0).length()));
    }
    // 列宽自适应最长行（等宽字体估算），配合横向滚动条可看全部被挡内容
    const int charW = qMax(1, resultsTree_->fontMetrics().horizontalAdvance(QLatin1Char('9')));
    const int needed = maxChars * charW + 40;   // 40 = 树缩进+边距
    if (needed > resultsTree_->columnWidth(0))
        resultsTree_->setColumnWidth(0, qMin(needed, 20000));
    if (truncated || matches.size() > shown) {
        auto *rest = new QTreeWidgetItem(top);
        rest->setText(0, QStringLiteral("… 其余 %1 条未列出（可缩小匹配范围）").arg(matches.size() - shown));
    }
}

QTreeWidgetItem *MainWindow::addSessionNode(const QString &patternDesc, const QString &pattern,
                                            int flags, const QString &fileName,
                                            const QVector<MatchRec> &matches, bool truncated,
                                            bool showFile)
{
    int lines = 0;
    for (int i = 0; i < matches.size(); ++i)
        if (i == 0 || matches.at(i).line != matches.at(i - 1).line)
            ++lines;
    auto *top = new QTreeWidgetItem(resultsTree_);
    const QString title = QStringLiteral("[%1] %2  →  %3 处匹配 / %4 行  (%5)")
                              .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")),
                                   patternDesc, QString::number(matches.size()),
                                   QString::number(lines), fileName);
    top->setText(0, title);
    top->setData(0, Qt::UserRole + 1, fileName);
    top->setData(0, Qt::UserRole + 2, pattern);   // M3：重跑所需
    top->setData(0, Qt::UserRole + 3, flags);
    top->setData(0, Qt::UserRole + 4, false);     // stale 标记
    top->setData(0, Qt::UserRole + 5, title);
    top->setData(0, Qt::UserRole + 6, showFile);  // 跨文件会话：位置带文件名
    fillSessionChildren(top, fileName, matches, truncated, showFile);
    top->setExpanded(matches.size() <= 200);
    resultsTree_->scrollToItem(top);
    return top;
}

void MainWindow::markSessionsStale(TextEditor *ed)
{
    for (int i = 0; i < resultsTree_->topLevelItemCount(); ++i) {
        QTreeWidgetItem *top = resultsTree_->topLevelItem(i);
        if (top->data(0, Qt::UserRole + 4).toBool())
            continue;
        if (top->childCount() == 0)
            continue;
        MatchRec m = qvariant_cast<MatchRec>(top->child(0)->data(0, Qt::UserRole));
        if (m.line >= 0 && m.doc == ed) {
            top->setData(0, Qt::UserRole + 4, true);
            top->setText(0, QStringLiteral("⚠ ") + top->data(0, Qt::UserRole + 5).toString());
            top->setForeground(0, QColor(150, 150, 150));
        }
    }
}

void MainWindow::rerunSession(QTreeWidgetItem *top)
{
    if (!top || top->parent())
        return;
    QObject *doc = nullptr;
    for (int i = 0; i < top->childCount() && !doc; ++i) {
        MatchRec m = qvariant_cast<MatchRec>(top->child(i)->data(0, Qt::UserRole));
        if (m.line >= 0)
            doc = m.doc;
    }
    if (!doc) {
        statusBar()->showMessage(QStringLiteral("源文档已关闭，无法重跑此会话"), 3000);
        return;
    }
    const QString pattern = top->data(0, Qt::UserRole + 2).toString();
    const int flags = top->data(0, Qt::UserRole + 3).toInt();
    QString err;
    const QRegularExpression re = makeRegex(pattern, flags & 1, flags & 2, flags & 4, &err);
    if (!re.isValid()) {
        QMessageBox::warning(this, QStringLiteral("重跑会话"), err);
        return;
    }
    const bool scopeAll = flags & 8;
    QVector<QObject *> docs;
    if (scopeAll)
        docs = allDocs();
    else
        docs = {doc};
    QVector<MatchRec> matches;
    for (QObject *d : docs)
        matches += scanMatches(d, re);
    int lines = 0;
    for (int i = 0; i < matches.size(); ++i)
        if (i == 0 || matches.at(i).line != matches.at(i - 1).line)
            ++lines;
    qDeleteAll(top->takeChildren());
    const bool showFile = top->data(0, Qt::UserRole + 6).toBool();
    fillSessionChildren(top, showFile ? QStringLiteral("%1 个文件").arg(docs.size())
                                      : docName(doc),
                        matches, matches.size() >= kMaxMatches, showFile);
    top->setText(0, QStringLiteral("%1  →重跑: %2 处 / %3 行 ✓")
                       .arg(top->data(0, Qt::UserRole + 5).toString())
                       .arg(matches.size()).arg(lines));
    top->setData(0, Qt::UserRole + 4, false);
    top->setForeground(0, QColor());
    top->setExpanded(true);
    if (doc == currentDoc()) {
        docSetHits(doc, matches);
        activeSession_ = top;
    }
    statusBar()->showMessage(QStringLiteral("会话已重跑：新位置 %1 处匹配").arg(matches.size()), 4000);
}

void MainWindow::refilterSession(QTreeWidgetItem *top)
{
    if (!top || top->parent())
        return;
    bool ok = false;
    const QString pat = QInputDialog::getText(
        this, QStringLiteral("再过滤会话"),
        QStringLiteral("仅保留匹配的行（按正则，非法则按字面文本；原会话就地收窄）："),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || pat.isEmpty())
        return;
    QRegularExpression re(pat, QRegularExpression::CaseInsensitiveOption);
    if (!re.isValid())
        re = QRegularExpression(QRegularExpression::escape(pat),
                               QRegularExpression::CaseInsensitiveOption);

    QVector<MatchRec> kept;
    for (int i = 0; i < top->childCount(); ++i) {
        MatchRec m = qvariant_cast<MatchRec>(top->child(i)->data(0, Qt::UserRole));
        if (m.line < 0)
            continue;  // 占位行
        if (re.match(m.preview).hasMatch())
            kept.append(m);
    }
    qDeleteAll(top->takeChildren());
    fillSessionChildren(top, top->data(0, Qt::UserRole + 1).toString(), kept, false,
                        top->data(0, Qt::UserRole + 6).toBool());
    top->setText(0, QStringLiteral("%1  →再过滤[%2] 保留 %3 处").arg(top->text(0), pat)
                       .arg(kept.size()));
    top->setExpanded(true);
    // 若会话属于当前文档，同步收窄高亮
    if (!kept.isEmpty() && kept.first().doc && kept.first().doc == currentDoc())
        docSetHits(kept.first().doc, kept);
    statusBar()->showMessage(QStringLiteral("会话已再过滤：保留 %1 处匹配（结果面板其余会话不受影响）")
                                 .arg(kept.size()), 4000);
}

void MainWindow::applyColorLabel(int idx)
{
    auto *ed = currentEditor();
    if (!ed || idx < 0 || idx >= kLabelCount)
        return;
    QString word = ed->textCursor().selectedText().trimmed();
    word.remove(QChar(0x2029));  // 段落分隔符
    if (word.isEmpty() || word.size() > 120) {
        statusBar()->showMessage(QStringLiteral("先在文档中选中一个词（如 ERROR），再按 Alt+1..9 赋色"), 3000);
        return;
    }
    ed->addWordHighlight(word, kLabelColors[idx].color);
    statusBar()->showMessage(QStringLiteral("已高亮全部「%1」（%2色）——绘制时匹配，编辑后自动保持；"
                                            "词级高亮规则数：%3")
                                 .arg(word, kLabelColors[idx].name)
                                 .arg(ed->wordHighlights().size()), 5000);
}

void MainWindow::highlightSelectionCustomColor()
{
    auto *ed = currentEditor();
    if (!ed)
        return;
    QString word = ed->textCursor().selectedText().trimmed();
    word.remove(QChar(0x2029));
    if (word.isEmpty() || word.size() > 120) {
        statusBar()->showMessage(QStringLiteral("先在文档中选中要高亮的关键词"), 3000);
        return;
    }
    const QColor c = QColorDialog::getColor(QColor(250, 220, 100), this,
                                            QStringLiteral("选择「%1」的高亮颜色").arg(word));
    if (!c.isValid())
        return;
    QColor withAlpha = c;
    withAlpha.setAlpha(140);   // 半透明保证文字可读
    ed->addWordHighlight(word, withAlpha);
    statusBar()->showMessage(QStringLiteral("已用自定义颜色高亮全部「%1」").arg(word), 4000);
}

void MainWindow::clearColorLabels()
{
    if (auto *ed = currentEditor()) {
        ed->clearWordHighlights();
        statusBar()->showMessage(QStringLiteral("已清除当前文档的全部词级高亮"), 2000);
    }
}

QVector<QObject *> MainWindow::allDocs() const
{
    QVector<QObject *> out;
    for (int i = 0; i < tabs_->count(); ++i) {
        QWidget *w = tabs_->widget(i);
        if (qobject_cast<TextEditor *>(w) || qobject_cast<LogView *>(w))
            out.append(w);
    }
    return out;
}

// 跨文件位置比较：(文档顺序, 行, 列)
static bool matchAfter(const MatchRec &m, int docIdx, int line, int col,
                       const QVector<QObject *> &order)
{
    const int di = order.indexOf(m.doc.data());
    if (di != docIdx)
        return di > docIdx;
    if (m.line != line)
        return m.line > line;
    return m.col >= col;
}

static bool matchBefore(const MatchRec &m, int docIdx, int line, int col,
                        const QVector<QObject *> &order)
{
    const int di = order.indexOf(m.doc.data());
    if (di != docIdx)
        return di < docIdx;
    if (m.line != line)
        return m.line < line;
    return m.col < col;
}

void MainWindow::navigateWithinSession(bool backward)
{
    QVector<MatchRec> ms;
    for (int i = 0; i < activeSession_->childCount(); ++i) {
        MatchRec m = qvariant_cast<MatchRec>(activeSession_->child(i)->data(0, Qt::UserRole));
        if (m.line >= 0 && m.doc)
            ms.append(m);
    }
    if (ms.isEmpty()) {
        activeSession_ = nullptr;
        doFind(backward, true);
        return;
    }
    QVector<QObject *> order;
    for (const MatchRec &m : ms)
        if (!order.contains(m.doc.data()))
            order.append(m.doc.data());

    QObject *doc = currentDoc();
    const int curDocIdx = order.indexOf(doc);
    if (curDocIdx < 0) {   // 当前标签不属于该会话：从头/尾进入
        jumpTo(backward ? ms.last() : ms.first());
        return;
    }
    int curLine = 0, curCol = 0;
    if (auto *te = qobject_cast<TextEditor *>(doc)) {
        QTextCursor c = te->textCursor();
        QTextCursor probe = c;
        probe.setPosition(backward ? c.selectionStart() : c.selectionEnd());
        curLine = probe.blockNumber();
        curCol = probe.positionInBlock();
    } else if (auto *lv = qobject_cast<LogView *>(doc)) {
        curLine = lv->cursorLine();
    }
    int pick = -1;
    if (!backward) {
        for (int i = 0; i < ms.size(); ++i)
            if (matchAfter(ms.at(i), curDocIdx, curLine, curCol, order)) { pick = i; break; }
        if (pick < 0) pick = 0;
    } else {
        for (int i = ms.size() - 1; i >= 0; --i)
            if (matchBefore(ms.at(i), curDocIdx, curLine, curCol, order)) { pick = i; break; }
        if (pick < 0) pick = ms.size() - 1;
    }
    jumpTo(ms.at(pick));
}

void MainWindow::doFind(bool backward, bool newSession)
{
    QObject *doc = currentDoc();
    if (!doc)
        return;
    const QString pattern = findDlg_->pattern();
    if (pattern.isEmpty()) {
        showFindDialog();
        return;
    }
    QString err;
    const QRegularExpression re = buildRegex(pattern, &err);
    if (!re.isValid()) {
        QMessageBox::warning(this, QStringLiteral("搜索"), err);
        return;
    }

    // F3/Shift+F3：在现有会话内续找（跨文件也连续）
    if (!newSession && activeSession_) {
        navigateWithinSession(backward);
        return;
    }

    // 查找范围：当前文件 / 全部打开的文件
    const QVector<QObject *> docs = findDlg_->scopeAll() ? allDocs()
                                                         : QVector<QObject *>{doc};
    const bool multi = docs.size() > 1;
    QVector<MatchRec> matches;
    for (QObject *d : docs)
        matches += scanMatches(d, re);
    const bool truncated = matches.size() >= kMaxMatches;

    if (newSession || !activeSession_) {
        const bool rx = findDlg_->useRegex(), cs = findDlg_->caseSensitive(),
                     ww = findDlg_->wholeWord();
        const QString desc = QStringLiteral("\"%1\" %2%3")
                                 .arg(pattern,
                                      QStringLiteral("[%1%2%3]")
                                          .arg(rx ? QStringLiteral("regex") : QStringLiteral("文本"))
                                          .arg(cs ? QStringLiteral(" 大小写") : QString())
                                          .arg(ww ? QStringLiteral(" 全词") : QString()))
                                 .arg(multi ? QStringLiteral(" @%1个文件").arg(docs.size()) : QString());
        const int flags = (rx ? 1 : 0) | (cs ? 2 : 0) | (ww ? 4 : 0) | (multi ? 8 : 0);
        activeSession_ = addSessionNode(desc, pattern, flags,
                                        multi ? QStringLiteral("%1 个文件").arg(docs.size())
                                              : docName(doc),
                                        matches, truncated, multi);
    }

    // 每个文档各自设置高亮
    for (QObject *d : docs) {
        QVector<MatchRec> sub;
        for (const MatchRec &m : matches)
            if (m.doc == d)
                sub.append(m);
        docSetHits(d, sub);
    }

    if (matches.isEmpty()) {
        statusBar()->showMessage(multi ? QStringLiteral("全部打开的文件中无匹配")
                                       : QStringLiteral("无匹配"), 3000);
        return;
    }
    const int nGroups = matches.first().groups.size();

    // 从当前光标（选区末端）向前/向后找下一个；跨文件按标签顺序，循环回绕
    const int curDocIdx = docs.indexOf(doc);
    int curLine = 0, curCol = 0;
    if (auto *te = qobject_cast<TextEditor *>(doc)) {
        QTextCursor c = te->textCursor();
        QTextCursor probe = c;
        probe.setPosition(backward ? c.selectionStart() : c.selectionEnd());
        curLine = probe.blockNumber();
        curCol = probe.positionInBlock();
    } else if (auto *lv = qobject_cast<LogView *>(doc)) {
        curLine = lv->cursorLine();
    }

    int pick = -1;
    if (!backward) {
        for (int i = 0; i < matches.size(); ++i)
            if (matchAfter(matches.at(i), curDocIdx, curLine, curCol, docs)) { pick = i; break; }
        if (pick < 0) pick = 0;  // 回绕
    } else {
        for (int i = matches.size() - 1; i >= 0; --i)
            if (matchBefore(matches.at(i), curDocIdx, curLine, curCol, docs)) { pick = i; break; }
        if (pick < 0) pick = matches.size() - 1;  // 回绕
    }
    jumpTo(matches.at(pick));
    statusBar()->showMessage(QStringLiteral("%1共 %2 处匹配%3，已加入结果面板（不会覆盖旧结果）%4")
                                 .arg(multi ? QStringLiteral("全部打开的文件：") : QString())
                                 .arg(matches.size())
                                 .arg(truncated ? QStringLiteral("（已达上限）") : QString())
                                 .arg(nGroups > 0 ? QStringLiteral("｜检测到 %1 个捕获组，按组号循环 9 色区分")
                                                        .arg(nGroups)
                                                  : QString()),
                             6000);
}

void MainWindow::jumpTo(const MatchRec &m)
{
    if (!m.doc) {
        statusBar()->showMessage(QStringLiteral("源文档已关闭，无法跳转"), 3000);
        return;
    }
    if (auto *w = qobject_cast<QWidget *>(m.doc.data())) {
        const int idx = tabs_->indexOf(w);
        if (idx >= 0)
            tabs_->setCurrentIndex(idx);
        // 关键：把焦点交给目标视图，否则选区按“非激活”灰色绘制，
        // 用户会以为没有跳转/没有高亮
        w->setFocus();
    }
    int actual = -1;
    if (auto *te = qobject_cast<TextEditor *>(m.doc.data())) {
        te->gotoAndSelect(m.line, m.col, m.len);
        actual = te->textCursor().blockNumber();
    } else if (auto *lv = qobject_cast<LogView *>(m.doc.data())) {
        if (m.line >= lv->lineCount()) {
            statusBar()->showMessage(QStringLiteral("跳转异常：目标行 %1 超出已索引行数 %2（索引不完整？）")
                                         .arg(m.line + 1).arg(lv->lineCount()), 6000);
            return;
        }
        lv->gotoLine(m.line, m.col, m.len);
        actual = lv->cursorLine();
    }
    qWarning().noquote() << "[jump] expected line:" << m.line << "actual:" << actual;
    if (actual == m.line)
        statusBar()->showMessage(QStringLiteral("已定位 %1 行 %2 列 %3")
                                     .arg(docName(m.doc)).arg(m.line + 1).arg(m.col + 1), 3000);
    else
        statusBar()->showMessage(QStringLiteral("跳转异常：期望行 %1，实际行 %2（文档行数可能已变化，"
                                                "建议右键重跑会话）")
                                     .arg(m.line + 1).arg(actual + 1), 8000);
}

void MainWindow::findNext() { doFind(false, false); }
void MainWindow::findPrevious() { doFind(true, false); }

void MainWindow::markAll() { doFind(findDlg_->backward(), true); }

void MainWindow::liveHighlight(const QString &pattern)
{
    auto *ed = currentEditor();
    if (!ed)
        return;
    if (pattern.isEmpty()) {
        ed->clearHits();
        return;
    }
    // 大文档跳过实时扫描（显式回车搜索仍可用），借鉴 klogg 40MB 阈值策略
    if (ed->document()->characterCount() > 40 * 1000 * 1000) {
        ed->clearHits();
        return;
    }
    QString err;
    const QRegularExpression re = buildRegex(pattern, &err);
    if (!re.isValid())
        return;  // 边输入边等合法
    QVector<MatchRec> matches = scanMatches(ed, re);
    if (matches.size() > kMaxLiveMatches)
        matches.resize(kMaxLiveMatches);
    QVector<int> lines;
    int last = -1;
    for (const MatchRec &m : matches)
        if (m.line != last) { lines.append(m.line); last = m.line; }
    ed->setHitLines(lines);
}

void MainWindow::clearHighlight()
{
    docClearHits(currentDoc());
}

void MainWindow::clearAllMarks()
{
    for (int i = 0; i < tabs_->count(); ++i) {
        if (auto *ed = qobject_cast<TextEditor *>(tabs_->widget(i)))
            ed->clearAllMarks();
        else if (auto *lv = qobject_cast<LogView *>(tabs_->widget(i)))
            lv->clearAllMarks();
    }
    activeSession_ = nullptr;
    statusBar()->showMessage(QStringLiteral("已清除所有高亮与书签"), 2000);
}

void MainWindow::doReplace()
{
    auto *ed = currentEditor();
    if (!ed || ed->isReadOnly()) {
        statusBar()->showMessage(qobject_cast<LogView *>(tabs_->currentWidget())
            ? QStringLiteral("大文件视图只读：用 Ctrl+Shift+F 导出过滤结果到可编辑页再替换")
            : QStringLiteral("当前文档为只读"), 5000);
        return;
    }
    const QString pattern = findDlg_->pattern();
    if (pattern.isEmpty()) { showFindDialog(); return; }
    QString err;
    const QRegularExpression re = buildRegex(pattern, &err);
    if (!re.isValid()) { QMessageBox::warning(this, QStringLiteral("替换"), err); return; }

    QTextCursor c = ed->textCursor();
    if (c.hasSelection()) {
        const QString sel = c.selectedText();
        const QRegularExpressionMatch m = re.match(sel);
        if (m.hasMatch() && m.capturedStart() == 0 && m.capturedLength() == sel.length()) {
            c.insertText(expandReplacement(findDlg_->replacement(), m));
        }
    }
    doFind(false, false);  // 跳下一个
}

void MainWindow::doReplaceAll()
{
    auto *ed = currentEditor();
    if (!ed || ed->isReadOnly()) {
        statusBar()->showMessage(qobject_cast<LogView *>(tabs_->currentWidget())
            ? QStringLiteral("大文件视图只读：用 Ctrl+Shift+F 导出过滤结果到可编辑页再替换")
            : QStringLiteral("当前文档为只读"), 5000);
        return;
    }
    const QString pattern = findDlg_->pattern();
    if (pattern.isEmpty()) { showFindDialog(); return; }
    QString err;
    const QRegularExpression re = buildRegex(pattern, &err);
    if (!re.isValid()) { QMessageBox::warning(this, QStringLiteral("替换"), err); return; }

    // 先收集要改的行
    struct Edit { int line; QString text; };
    QVector<Edit> edits;
    for (QTextBlock b = ed->document()->firstBlock(); b.isValid(); b = b.next()) {
        const QString line = b.text();
        if (line.isEmpty())
            continue;
        QRegularExpressionMatchIterator it = re.globalMatch(line);
        QString cur;
        int lastEnd = 0;
        bool any = false;
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0)
                continue;
            cur += line.mid(lastEnd, m.capturedStart() - lastEnd);
            cur += expandReplacement(findDlg_->replacement(), m);
            lastEnd = m.capturedStart() + m.capturedLength();
            any = true;
            if (edits.size() * 100 + cur.size() > kMaxMatches * 200)  // 粗略保护
                break;
        }
        if (any) {
            cur += line.mid(lastEnd);
            cur.remove(QLatin1Char('\n'));  // 替换不允许换行，保持行数稳定
            edits.append({b.blockNumber(), cur});
        }
    }

    if (edits.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("无匹配，未替换"), 2000);
        return;
    }

    QTextCursor cursor(ed->document());
    cursor.beginEditBlock();
    int applied = 0;
    for (const Edit &e : edits) {
        QTextBlock block = ed->document()->findBlockByNumber(e.line);
        if (!block.isValid())
            continue;
        QTextCursor bc(block);
        bc.setPosition(block.position());
        bc.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
        bc.insertText(e.text);
        ++applied;
    }
    cursor.endEditBlock();
    ed->document()->setModified(true);
    activeSession_ = nullptr;
    statusBar()->showMessage(QStringLiteral("已在 %1 行完成替换（Ctrl+Z 可撤销）").arg(applied), 4000);
}

void MainWindow::showFindDialog()
{
    auto *ed = currentEditor();
    if (ed && ed->textCursor().hasSelection() && findDlg_->pattern().isEmpty())
        findDlg_->setPatternText(ed->textCursor().selectedText().left(200));
    findDlg_->show();
    findDlg_->raise();
    findDlg_->activateWindow();
    findDlg_->focusPattern();
}

void MainWindow::onResultActivated()
{
    onResultItem(resultsTree_->currentItem(), 0);
}

void MainWindow::onResultItem(QTreeWidgetItem *item, int)
{
    if (!item)
        return;
    qWarning().noquote() << "[jump] clicked item:" << item->text(0).left(40)
                         << "top-level:" << !item->parent();
    // 顶层节点：若本身带匹配数据则直接跳；否则展开并跳第一条匹配
    if (!item->parent()) {
        MatchRec self = qvariant_cast<MatchRec>(item->data(0, Qt::UserRole));
        if (self.line >= 0) {
            jumpTo(self);
            return;
        }
        if (item->childCount() == 0)
            return;
        resultsTree_->expandItem(item);
        item = item->child(0);
    }
    QTreeWidgetItem *top = item->parent();
    // 过期会话：自动重跑，并按“内容文本”找回同一条匹配（序号在编辑后会错位，
    // 内容匹配才可靠）
    if (top->data(0, Qt::UserRole + 4).toBool()) {
        const QString wantText = item->data(0, Qt::DisplayRole).toString();
        const int wanted = top->indexOfChild(item);
        rerunSession(top);
        if (top->childCount() == 0) {
            statusBar()->showMessage(QStringLiteral("会话已自动重跑：源文档编辑后已无匹配"), 4000);
            return;
        }
        int pick = -1;
        for (int i = 0; i < top->childCount(); ++i) {
            if (top->child(i)->data(0, Qt::DisplayRole).toString() == wantText) { pick = i; break; }
        }
        if (pick < 0)
            pick = qBound(0, wanted, top->childCount() - 1);
        item = top->child(pick);
        statusBar()->showMessage(QStringLiteral("会话已过期 → 自动重跑并按内容找回该匹配"), 4000);
    }
    MatchRec m = qvariant_cast<MatchRec>(item->data(0, Qt::UserRole));
    qWarning().noquote() << "[jump] MatchRec line:" << m.line << "col:" << m.col
                         << "doc:" << (m.doc ? m.doc->metaObject()->className() : "null")
                         << "variant type:" << item->data(0, Qt::UserRole).typeName();
    if (m.line < 0) {
        statusBar()->showMessage(QStringLiteral("该行是截断占位行，请展开选择具体结果"), 2500);
        return;
    }
    jumpTo(m);
}

void MainWindow::clearResults()
{
    resultsTree_->clear();
    activeSession_ = nullptr;
}

// ---------------------------------------------------------------- bookmarks

void MainWindow::toggleBookmark()
{
    if (auto *lv = qobject_cast<LogView *>(tabs_->currentWidget())) {
        const int line = lv->cursorLine();
        lv->toggleBookmark(line);
        statusBar()->showMessage(QStringLiteral("行 %1 书签%2")
                                     .arg(line + 1)
                                     .arg(lv->bookmarkLines().contains(line) ? QStringLiteral("已添加")
                                                                             : QStringLiteral("已移除")),
                                 2000);
        return;
    }
    auto *ed = currentEditor();
    if (!ed)
        return;
    const int line = ed->textCursor().blockNumber();
    ed->toggleBookmarkAtLine(line);
    statusBar()->showMessage(ed->hasBookmark(line) ? QStringLiteral("行 %1 已加书签")
                                                         .arg(line + 1)
                                                   : QStringLiteral("行 %1 书签已移除").arg(line + 1),
                             2000);
}

void MainWindow::gotoBookmark(bool forward)
{
    if (auto *lv = qobject_cast<LogView *>(tabs_->currentWidget())) {
        const QVector<int> marks = lv->bookmarkLines();
        if (marks.isEmpty()) {
            statusBar()->showMessage(QStringLiteral("没有书签（Ctrl+F2 或点击行号槽添加）"), 2000);
            return;
        }
        const int cur = lv->cursorLine();
        int target = -1;
        if (forward) {
            for (int l : marks)
                if (l > cur) { target = l; break; }
            if (target < 0) target = marks.first();
        } else {
            for (int i = marks.size() - 1; i >= 0; --i)
                if (marks.at(i) < cur) { target = marks.at(i); break; }
            if (target < 0) target = marks.last();
        }
        lv->gotoLine(target);
        return;
    }
    auto *ed = currentEditor();
    if (!ed)
        return;
    const QVector<int> marks = ed->bookmarkLines();
    if (marks.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("没有书签（Ctrl+F2 可切换）"), 2000);
        return;
    }
    const int cur = ed->textCursor().blockNumber();
    int target = forward ? -1 : -1;
    if (forward) {
        for (int l : marks)
            if (l > cur) { target = l; break; }
        if (target < 0) target = marks.first();
    } else {
        for (int i = marks.size() - 1; i >= 0; --i)
            if (marks.at(i) < cur) { target = marks.at(i); break; }
        if (target < 0) target = marks.last();
    }
    QTextCursor c(ed->document()->findBlockByNumber(target));
    c.movePosition(QTextCursor::StartOfLine, QTextCursor::MoveAnchor);
    ed->setTextCursor(c);
    ed->centerOnLine(target);
}

void MainWindow::nextBookmark() { gotoBookmark(true); }
void MainWindow::prevBookmark() { gotoBookmark(false); }

// ---------------------------------------------------------------- status

void MainWindow::onCurrentTabChanged(int)
{
    // 注意：不清 activeSession_——跨文件会话的 F3 需要在标签间连续续找
    updateStatusBar();
    updateTitle();
}

void MainWindow::updateStatusBar()
{
    if (auto *lv = qobject_cast<LogView *>(tabs_->currentWidget())) {
        posLabel_->setText(QStringLiteral("行 %1").arg(lv->cursorLine() + 1));
        sizeLabel_->setText(QStringLiteral("%1 行%2 / %3 MB")
                                .arg(lv->lineCount())
                                .arg(lv->indexingComplete() ? QString()
                                                            : QStringLiteral("（索引不完整）"))
                                .arg(lv->fileSize() / 1024 / 1024));
        encLabel_->setText(QStringLiteral("大文件·只读"));
        eolLabel_->setText(QStringLiteral("LF"));
        return;
    }
    auto *ed = currentEditor();
    if (!ed) {
        posLabel_->clear();
        sizeLabel_->clear();
        encLabel_->clear();
        eolLabel_->clear();
        return;
    }
    const QTextCursor c = ed->textCursor();
    posLabel_->setText(QStringLiteral("行 %1, 列 %2")
                           .arg(c.blockNumber() + 1)
                           .arg(c.positionInBlock() + 1));
    sizeLabel_->setText(QStringLiteral("%1 行 / %2 字符%3")
                            .arg(ed->document()->blockCount())
                            .arg(qMax(0, ed->document()->characterCount() - 1))
                            .arg(c.hasSelection() ? QStringLiteral(" (选中 %1)")
                                                          .arg(c.selectedText().length())
                                                  : QString()));
    encLabel_->setText(ed->codecName + (ed->isReadOnly() ? QStringLiteral(" [只读]") : QString()));
    static const char *eolNames[] = {"Unix (LF)", "Windows (CRLF)", "Mac (CR)"};
    eolLabel_->setText(QString::fromLatin1(eolNames[qBound(0, ed->eolMode, 2)]));
}
