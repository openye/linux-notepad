#pragma once

#include <QAbstractScrollArea>
#include <QByteArray>
#include <QSet>
#include <QString>
#include <QVector>

#include "search/SearchTypes.h"

class QFile;

// M4 大文件只读视图（借鉴 klogg 24.11：行尾字节偏移索引 + 按需取行 + 绘制时匹配）
// - mmap 整个文件（失败回退整读 QByteArray）
// - lineEnds_ 只存每行 '\n' 的字节偏移，不复制行文本
// - 搜索/高亮/书签按行号工作，仅绘制视口内行
class LogView : public QAbstractScrollArea
{
    Q_OBJECT
public:
    explicit LogView(QWidget *parent = nullptr);
    ~LogView() override;

    // mmap + 建索引（带进度/可取消）。partial=true 表示用户取消，索引不完整。
    bool openFile(const QString &path, bool *partial, QString *err);
    bool indexingComplete() const { return indexDone_; }

    QString filePath() const { return filePath_; }
    QString viewName() const;
    qint64 fileSize() const { return fileSize_; }
    int lineCount() const { return lineEnds_.size(); }
    QString lineText(int line) const;

    // ---- 搜索（同步 + 进度框，可取消）----
    QVector<MatchRec> scanMatchesSync(const QRegularExpression &re, int maxMatches,
                                      bool *cancelled);
    void setHitLines(const QVector<int> &lines);   // 会排序去重
    void setGroupHits(const QVector<MatchRec> &matches);  // 捕获组按组着色
    void clearHits();
    void clearAllMarks();

    // ---- 书签 ----
    void toggleBookmark(int line);
    QVector<int> bookmarkLines() const;

    // ---- 导航 ----
    void gotoLine(int line, int col = 0, int len = 0);
    int cursorLine() const { return curLine_; }

    QString currentLineText() const { return lineText(curLine_); }

signals:
    void cursorMoved();
    void zoomChanged(int pointSize);

protected:
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;

private:
    void applyZoom(int delta);
    int basePointSize_ = 11;

private:
    bool buildIndex();
    int lineHeight() const;
    int marginWidth() const;
    void updateBarRanges();
    void moveCursorTo(int line);
    bool isHit(int line) const;
    qint64 lineStart(int line) const;

    QFile *file_ = nullptr;
    char *mapAddr_ = nullptr;
    QByteArray fallback_;       // mmap 失败时整读
    QString filePath_;
    qint64 fileSize_ = 0;
    qint64 mapLen_ = 0;

    QVector<qint64> lineEnds_;  // 每行 '\n' 的字节偏移；末行可为虚拟行尾
    bool indexDone_ = false;
    int maxLineBytes_ = 0;

    QVector<int> hits_;         // 有序，二分查询
    QHash<int, QVector<GroupFrag>> groupHits_;  // line -> 捕获组片段
    QSet<int> bookmarks_;
    int curLine_ = 0;
    int selCol_ = 0;
    int selLen_ = 0;
};
