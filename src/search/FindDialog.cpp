#include "FindDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

FindDialog::FindDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("查找 / 替换 (非模态)"));
    setModal(false);
    setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowCloseButtonHint
                   | Qt::WindowSystemMenuHint);

    auto *root = new QVBoxLayout(this);

    // ---- 输入区：可编辑下拉 + 历史（借鉴 klogg SavedSearches）----
    QSettings st(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    auto makeCombo = [&st](const QString &key, const QString &placeholder) {
        auto *combo = new QComboBox;
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);
        combo->setMaxVisibleItems(12);
        combo->addItems(st.value(key).toStringList());
        combo->setEditText(QString());
        combo->lineEdit()->setClearButtonEnabled(true);
        combo->lineEdit()->setPlaceholderText(placeholder);
        return combo;
    };
    findCombo_ = makeCombo(QStringLiteral("findHistory"),
                           QStringLiteral("文本或正则表达式"));
    replaceCombo_ = makeCombo(QStringLiteral("replaceHistory"),
                              QStringLiteral("支持 \\1..\\9 捕获组，\\n \\t \\r 转义"));

    // ---- Geany 式布局：输入通栏、选项 2 列、按钮 3 列等宽 ----
    root->setSpacing(10);

    auto *grid = new QGridLayout;
    grid->addWidget(new QLabel(QStringLiteral("查找内容(&F):")), 0, 0);
    grid->addWidget(findCombo_, 0, 1);
    grid->addWidget(new QLabel(QStringLiteral("替换为(&R):")), 1, 0);
    grid->addWidget(replaceCombo_, 1, 1);
    grid->setColumnStretch(1, 1);
    root->addLayout(grid);

    regexBox_ = new QCheckBox(QStringLiteral("使用正则表达式(&X)"));
    caseBox_ = new QCheckBox(QStringLiteral("大小写敏感(&A)"));
    wordBox_ = new QCheckBox(QStringLiteral("全词匹配(&W)"));
    backBox_ = new QCheckBox(QStringLiteral("向后查找(&B)"));
    regexBox_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_X));
    caseBox_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_A));
    wordBox_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_W));
    backBox_->setShortcut(QKeySequence(Qt::ALT | Qt::Key_B));
    auto *optGrid = new QGridLayout;
    optGrid->setHorizontalSpacing(40);
    optGrid->setVerticalSpacing(2);   // 压缩选项行距
    optGrid->setContentsMargins(0, 0, 0, 0);
    optGrid->addWidget(regexBox_, 0, 0);
    optGrid->addWidget(caseBox_, 0, 1);
    optGrid->addWidget(wordBox_, 1, 0);
    optGrid->addWidget(backBox_, 1, 1);
    optGrid->setColumnStretch(2, 1);
    root->addLayout(optGrid);

    // 按钮网格：高频靠右（Geany 习惯，右下角=最常用）
    auto *btnCurrent = new QPushButton(QStringLiteral("在当前文档中(&I)"));
    auto *btnAll = new QPushButton(QStringLiteral("在所有打开的文档中(&O)"));
    auto *keepBtn = new QPushButton(QStringLiteral("保留结果为新页(&K)"));
    keepBtn->setToolTip(QStringLiteral("把匹配行生成新的可编辑标签页，可继续二次过滤，双击行跳回原文"));
    auto *nextBtn = new QPushButton(QStringLiteral("查找下一个(&N)"));
    auto *prevBtn = new QPushButton(QStringLiteral("上一个(&P)"));
    auto *clearBtn = new QPushButton(QStringLiteral("清除高亮(&C)"));
    auto *replaceBtn = new QPushButton(QStringLiteral("替换(&E)"));
    auto *replaceAllBtn = new QPushButton(QStringLiteral("全部替换(&L)"));
    auto *closeBtn = new QPushButton(QStringLiteral("关闭(&D)"));
    auto *btnGrid = new QGridLayout;
    btnGrid->setHorizontalSpacing(10);
    btnGrid->setVerticalSpacing(8);
    // 行1：结果操作（低频）在左，范围触发在右
    btnGrid->addWidget(keepBtn, 0, 0);
    btnGrid->addWidget(btnAll, 0, 1);
    btnGrid->addWidget(btnCurrent, 0, 2);
    // 行2：替换类
    btnGrid->addWidget(clearBtn, 1, 0);
    btnGrid->addWidget(replaceAllBtn, 1, 1);
    btnGrid->addWidget(replaceBtn, 1, 2);
    // 行3：导航（Geany 同款：关闭|上一个|下一个，右下角最高频）
    btnGrid->addWidget(closeBtn, 2, 0);
    btnGrid->addWidget(prevBtn, 2, 1);
    btnGrid->addWidget(nextBtn, 2, 2);
    for (int c = 0; c < 3; ++c)
        btnGrid->setColumnStretch(c, 1);
    root->addLayout(btnGrid);
    connect(closeBtn, &QPushButton::clicked, this, &QWidget::hide);

    // 关掉 autoDefault：否则 Enter 同时触发 returnPressed 与隐式默认按钮，产生重复会话
    for (QPushButton *b : {nextBtn, prevBtn, clearBtn, replaceBtn, replaceAllBtn,
                           keepBtn, btnCurrent, btnAll})
        b->setAutoDefault(false);

    // 范围按钮：即时触发 + 高亮当前范围（粘性）
    auto applyScope = [this, btnCurrent, btnAll](bool all) {
        scopeAll_ = all;
        const QString active = QStringLiteral(
            "QPushButton { font-weight: bold; border: 2px solid palette(highlight); "
            "border-radius: 4px; padding: 2px 8px; }");
        btnCurrent->setStyleSheet(all ? QString() : active);
        btnAll->setStyleSheet(all ? active : QString());
    };
    connect(btnCurrent, &QPushButton::clicked, this, [this, applyScope] {
        applyScope(false);
        noteHistory(findCombo_, findCombo_->currentText());
        emit findRequested(false);
    });
    connect(btnAll, &QPushButton::clicked, this, [this, applyScope] {
        applyScope(true);
        noteHistory(findCombo_, findCombo_->currentText());
        emit findRequested(false);
    });
    connect(keepBtn, &QPushButton::clicked, this, [this] {
        noteHistory(findCombo_, findCombo_->currentText());
        emit keepResultsRequested();
    });

    connect(nextBtn, &QPushButton::clicked, this, [this] { emit findRequested(false); });
    connect(prevBtn, &QPushButton::clicked, this, [this] { emit findRequested(true); });
    connect(clearBtn, &QPushButton::clicked, this, &FindDialog::clearHighlightRequested);
    connect(replaceBtn, &QPushButton::clicked, this, &FindDialog::replaceRequested);
    connect(replaceAllBtn, &QPushButton::clicked, this, &FindDialog::replaceAllRequested);
    connect(findCombo_->lineEdit(), &QLineEdit::returnPressed, this,
            [this] { emit findRequested(backBox_->isChecked()); });

    // 搜索动作统一记历史（无论按钮还是回车触发）
    connect(this, &FindDialog::findRequested, this,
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
    connect(findCombo_->lineEdit(), &QLineEdit::textChanged, this,
            [this] { liveTimer_->start(); });

    setMinimumWidth(620);
    resize(700, 225);
}

void FindDialog::noteHistory(QComboBox *combo, const QString &value)
{
    const QString v = value.trimmed();
    if (v.isEmpty())
        return;
    QSettings st(QStringLiteral("linux-notepad"), QStringLiteral("linux-notepad"));
    const QString key = combo == findCombo_ ? QStringLiteral("findHistory")
                                            : QStringLiteral("replaceHistory");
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
bool FindDialog::scopeAll() const { return scopeAll_; }
void FindDialog::setScopeAll(bool all) { scopeAll_ = all; }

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
