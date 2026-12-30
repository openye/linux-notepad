#pragma once

#include <QFileInfo>
#include <QMainWindow>
#include <QPointer>
#include <QVector>

#include "search/SearchTypes.h"

class FindDialog;
class QDockWidget;
class QLabel;
class QTreeWidget;
class QTreeWidgetItem;
class QTabWidget;
class TextEditor;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    MainWindow();

    void openFilePath(const QString &path);
    void openLogViewFromCli(const QString &path) { openLogView(QFileInfo(path).absoluteFilePath()); }

    // 会话恢复（NPP/klogg 式）：退出保存打开的文件+位置，启动自动重开
    void saveSession();
    bool restoreSession();

protected:
    void closeEvent(QCloseEvent *e) override;

private slots:
    void newFile();
    void openFileDialog();
    void openPathDialog();   // klogg 式：直接输入路径打开（带历史）
    void gotoLineDialog();   // Notepad++ 式：Ctrl+G 跳转到行
    bool saveCurrent();
    bool saveAs();
    void closeTab(int index);

    void showFindDialog();
    void createFilterView();
    void jumpToFilterSource(TextEditor *view, int line);
    void doFind(bool backward, bool newSession);
    void findNext();
    void findPrevious();
    void liveHighlight(const QString &pattern);
    void markAll();
    void clearHighlight();
    void clearAllMarks();
    void doReplace();
    void doReplaceAll();

    void onResultActivated();
    void onResultItem(QTreeWidgetItem *item, int column);
    void clearResults();
    void refilterSession(QTreeWidgetItem *top);
    void applyColorLabel(int idx);
    void highlightSelectionCustomColor();
    void clearColorLabels();

    void toggleBookmark();
    void nextBookmark();
    void prevBookmark();
    void gotoBookmark(bool forward);

    void onCurrentTabChanged(int index);
    void updateStatusBar();
    void updateTitle();

private:
    TextEditor *currentEditor() const;
    QObject *currentDoc() const;             // TextEditor 或 LogView
    QVector<QObject *> allDocs() const;      // 所有打开的文档标签
    void navigateWithinSession(bool backward);
    TextEditor *addEditorTab();
    void openLogView(const QString &path);
    int tabIndexOf(const TextEditor *ed) const;
    QString tabLabel(const TextEditor *ed) const;
    QString docName(QObject *doc) const;
    int docLineCount(QObject *doc) const;
    QString docLineText(QObject *doc, int line) const;
    void docSetHits(QObject *doc, const QVector<MatchRec> &matches);
    void docClearHits(QObject *doc);
    void refreshTabLabel(TextEditor *ed);
    QRegularExpression buildRegex(const QString &pattern, QString *err) const;
    QRegularExpression makeRegex(const QString &pattern, bool regex, bool cs, bool ww,
                                 QString *err) const;
    QVector<MatchRec> scanMatches(QObject *doc, const QRegularExpression &re) const;
    QTreeWidgetItem *addSessionNode(const QString &patternDesc, const QString &pattern,
                                    int flags, const QString &fileName,
                                    const QVector<MatchRec> &matches, bool truncated,
                                    bool showFile);
    void markSessionsStale(TextEditor *ed);
    void rerunSession(QTreeWidgetItem *top);
    void fillSessionChildren(QTreeWidgetItem *top, const QString &fileName,
                             const QVector<MatchRec> &matches, bool truncated, bool showFile);
    void jumpTo(const MatchRec &m);
    bool anyDirty() const;

    QTabWidget *tabs_;
    QDockWidget *resultsDock_;
    QTreeWidget *resultsTree_;
    FindDialog *findDlg_;
    QLabel *posLabel_;
    QLabel *sizeLabel_;
    QLabel *encLabel_;
    QLabel *eolLabel_;
    QTreeWidgetItem *activeSession_ = nullptr;
    int untitledCount_ = 0;
    bool restoring_ = false;   // 恢复中：大文件不再弹询问，按上次模式直开
};
