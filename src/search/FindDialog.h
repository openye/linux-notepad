#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;
class QTimer;

// 非模态查找/替换对话框（Notepad++ 风格，单面板）
// 查找/替换框为可编辑下拉框：保留历史关键词（去重置顶，QSettings 持久化，重启不丢）
class FindDialog : public QDialog
{
    Q_OBJECT
public:
    explicit FindDialog(QWidget *parent = nullptr);

    QString pattern() const;
    QString replacement() const;
    bool useRegex() const;
    bool caseSensitive() const;
    bool wholeWord() const;
    bool backward() const;
    bool scopeAll() const;                 // 查找范围：全部打开的文件
    void setScopeAll(bool all);            // 测试/程序化设置
    void setPatternText(const QString &text);
    QStringList findHistory() const;
    void clearHistory();                   // 清空查找/替换下拉历史（含持久化）
    // 每次打开都聚焦查找框并全选（Notepad++ 行为；也避免焦点残留在复选框上）
    void focusPattern();

signals:
    // Enter / 查找按钮：新建一次搜索结果会话
    void findRequested(bool backward);
    // 输入时的实时高亮（不建会话）
    void liveHighlight(const QString &pattern);
    void markAllRequested();
    void clearHighlightRequested();
    void keepResultsRequested();
    void replaceRequested();
    void replaceAllRequested();

private:
    void noteHistory(QComboBox *combo, const QString &value);

    QComboBox *findCombo_;
    QComboBox *replaceCombo_;
    bool scopeAll_ = false;   // 由"在当前文档中/在所有打开的文档中"按钮设定（粘性）
    QCheckBox *regexBox_;
    QCheckBox *caseBox_;
    QCheckBox *wordBox_;
    QCheckBox *backBox_;
    QTimer *liveTimer_;
};
