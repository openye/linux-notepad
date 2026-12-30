#include "FindDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

namespace {
QString historyKey(const QComboBox *combo, const QComboBox *findCombo)
{
    return combo == findCombo ? QStringLiteral("findHistory") : QStringLiteral("replaceHistory");
}
} // namespace

FindDialog::FindDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("查找 / 替换 (非模态)"));
    setModal(false);
    setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowCloseButtonHint
                   | Qt::WindowSystemMenuHint);

    auto *root = new QVBoxLayout(this);

    // ---- 查找/替换：可编辑下拉框 + 历史（借鉴 klogg SavedSearches）----
    QSettings st(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    auto makeCombo = [&st](const QString &key, const QString &placeholder) {
        auto *combo = new QComboBox;
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);   // 输入不自动入库，搜索成功才记
        combo->setMaxVisibleItems(12);
        combo->addItems(st.value(key).toStringList());
        combo->setEditText(QString());
        combo->lineEdit()->setClearButtonEnabled(true);
        combo->lineEdit()->setPlaceholderText(placeholder);
        return combo;
    };
    findCombo_ = makeCombo(QStringLiteral("findHistory"),
                           QStringLiteral("文本或正则；回车=新建一次搜索并高亮全部；↓ 看历史"));
    replaceCombo_ = makeCombo(QStringLiteral("replaceHistory"),
                              QStringLiteral("支持 \\1..\\9 捕获组，\\n \\t \\r 转义"));

    auto *grid = new QGridLayout;
    grid->addWidget(new QLabel(QStringLiteral("查找内容(&F):")), 0, 0);
    grid->addWidget(findCombo_, 0, 1);
    grid->addWidget(new QLabel(QStringLiteral("替换为(&R):")), 1, 0);
    grid->addWidget(replaceCombo_, 1, 1);
    root->addLayout(grid);

    auto *scopeRow = new QHBoxLayout;
    scopeRow->addWidget(new QLabel(QStringLiteral("查找范围(&S):")));
    scopeCombo_ = new QComboBox;
    scopeCombo_->addItems({QStringLiteral("当前文件"),
                           QStringLiteral("全部打开的文件")});
    scopeCombo_->setToolTip(QStringLiteral("“全部打开的文件”会跨所有标签页搜索，"
                                           "结果合并进同一个会话（位置列带文件名），F3 跨文件续找"));
    scopeRow->addWidget(scopeCombo_, 1);
    scopeRow->addStretch();
    root->addLayout(scopeRow);

    auto *opts = new QHBoxLayout;
    regexBox_ = new QCheckBox(QStringLiteral("正则表达式(&X)"));
    caseBox_ = new QCheckBox(QStringLiteral("区分大小写(&C)"));
    wordBox_ = new QCheckBox(QStringLiteral("全词匹配(&W)"));
    backBox_ = new QCheckBox(QStringLiteral("向后查找(&B)"));
    regexBox_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_X));
    caseBox_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_C));
    wordBox_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_W));
    backBox_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_B));
    opts->addWidget(regexBox_);
    opts->addWidget(caseBox_);
    opts->addWidget(wordBox_);
    opts->addWidget(backBox_);
    opts->addStretch();
    root->addLayout(opts);

    auto *row1 = new QHBoxLayout;
    auto *nextBtn = new QPushButton(QStringLiteral("查找下一个(&N)"));
    auto *prevBtn = new QPushButton(QStringLiteral("上一个(&P)"));
    auto *markBtn = new QPushButton(QStringLiteral("保存并高亮全部(&A)"));
    auto *clearBtn = new QPushButton(QStringLiteral("清除高亮(&C)"));
    row1->addWidget(nextBtn);
    row1->addWidget(prevBtn);
    row1->addWidget(markBtn);
    row1->addWidget(clearBtn);
    row1->addStretch();
    root->addLayout(row1);

    // klogg "keep search results"：把本次匹配冻结为独立可编辑 Tab，旧结果不覆盖
    auto *row0 = new QHBoxLayout;
    auto *keepBtn = new QPushButton(QStringLiteral("保留结果为新页(&K)"));
    keepBtn->setToolTip(QStringLiteral("把匹配行生成新的可编辑标签页，可继续二次过滤，双击行跳回原文"));
    row0->addWidget(keepBtn);
    row0->addStretch();
    root->addLayout(row0);
    connect(keepBtn, &QPushButton::clicked, this, &FindDialog::keepResultsRequested);

    auto *row2 = new QHBoxLayout;
    auto *replaceBtn = new QPushButton(QStringLiteral("替换(&E)"));
    auto *replaceAllBtn = new QPushButton(QStringLiteral("全部替换(&L)"));
    row2->addWidget(replaceBtn);
    row2->addWidget(replaceAllBtn);
    row2->addStretch();
    root->addLayout(row2);

    // 注意：必须关掉 autoDefault，否则 Enter 会同时触发 returnPressed 与
    // 对话框隐式默认按钮，产生重复会话
    for (QPushButton *b : {nextBtn, prevBtn, markBtn, clearBtn, replaceBtn, replaceAllBtn, keepBtn})
        b->setAutoDefault(false);

    connect(nextBtn, &QPushButton::clicked, this, [this] { emit findRequested(false); });
    connect(prevBtn, &QPushButton::clicked, this, [this] { emit findRequested(true); });
    connect(markBtn, &QPushButton::clicked, this, &FindDialog::markAllRequested);
    connect(clearBtn, &QPushButton::clicked, this, &FindDialog::clearHighlightRequested);
    connect(replaceBtn, &QPushButton::clicked, this, &FindDialog::replaceRequested);
    connect(replaceAllBtn, &QPushButton::clicked, this, &FindDialog::replaceAllRequested);
    connect(findCombo_->lineEdit(), &QLineEdit::returnPressed, this,
            [this] { emit findRequested(backBox_->isChecked()); });

    // 搜索动作统一记历史（无论按钮还是回车触发）
    connect(this, &FindDialog::findRequested, this,
            [this] { noteHistory(findCombo_, findCombo_->currentText()); });
    connect(this, &FindDialog::markAllRequested, this,
            [this] { noteHistory(findCombo_, findCombo_->currentText()); });
    connect(this, &FindDialog::keepResultsRequested, this,
            [this] { noteHistory(findCombo_, findCombo_->currentText()); });
    connect(this, &FindDialog::replaceRequested, this, [this] {
        noteHistory(findCombo_, findCombo_->currentText());
        noteHistory(replaceCombo_, replaceCombo_->currentText());
    });
    connect(this, &FindDialog::replaceAllRequested, this, [this] {
        noteHistory(findCombo_, findCombo_->currentText());
        noteHistory(replaceCombo_, replaceCombo_->currentText());
    });

    // 实时高亮，200ms 防抖
    liveTimer_ = new QTimer(this);
    liveTimer_->setSingleShot(true);
    liveTimer_->setInterval(200);
    connect(liveTimer_, &QTimer::timeout, this,
            [this] { emit liveHighlight(findCombo_->currentText()); });
    connect(findCombo_->lineEdit(), &QLineEdit::textChanged, this, [this] { liveTimer_->start(); });

    resize(560, 210);
}

void FindDialog::noteHistory(QComboBox *combo, const QString &value)
{
    const QString v = value.trimmed();
    if (v.isEmpty())
        return;
    QSettings st(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    const QString key = historyKey(combo, findCombo_);
    QStringList hist = st.value(key).toStringList();
    hist.removeAll(v);
    hist.prepend(v);
    while (hist.size() > 20)
        hist.removeLast();
    st.setValue(key, hist);
    const QString cur = combo->currentText();
    combo->clear();
    combo->addItems(hist);
    combo->setEditText(cur);
}

QString FindDialog::pattern() const { return findCombo_->currentText(); }
QString FindDialog::replacement() const { return replaceCombo_->currentText(); }
bool FindDialog::useRegex() const { return regexBox_->isChecked(); }
bool FindDialog::caseSensitive() const { return caseBox_->isChecked(); }
bool FindDialog::wholeWord() const { return wordBox_->isChecked(); }
bool FindDialog::backward() const { return backBox_->isChecked(); }
bool FindDialog::scopeAll() const { return scopeCombo_->currentIndex() == 1; }
void FindDialog::setScopeAll(bool all) { scopeCombo_->setCurrentIndex(all ? 1 : 0); }

void FindDialog::clearHistory()
{
    QSettings st(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    st.remove(QStringLiteral("findHistory"));
    st.remove(QStringLiteral("replaceHistory"));
    const QString curFind = findCombo_->currentText();
    const QString curRepl = replaceCombo_->currentText();
    findCombo_->clear();
    replaceCombo_->clear();
    findCombo_->setEditText(curFind);
    replaceCombo_->setEditText(curRepl);
}

QStringList FindDialog::findHistory() const
{
    QStringList out;
    for (int i = 0; i < findCombo_->count(); ++i)
        out << findCombo_->itemText(i);
    return out;
}

void FindDialog::setPatternText(const QString &text)
{
    if (!text.isEmpty())
        findCombo_->setEditText(text);
}

void FindDialog::focusPattern()
{
    findCombo_->lineEdit()->setFocus();
    findCombo_->lineEdit()->selectAll();
}
