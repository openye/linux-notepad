#pragma once

#include <QColor>
#include <QHash>
#include <QPlainTextEdit>
#include <QPointer>
#include <QVector>
#include <QWidget>

#include "search/SearchTypes.h"

class TextEditor : public QPlainTextEdit
{
    Q_OBJECT
public:
    enum Marker { Bookmark = 0x1, MarkHit = 0x2 };

    explicit TextEditor(QWidget *parent = nullptr);

    // ---- 标记（书签 / 匹配高亮）----
    void toggleBookmarkAtLine(int line);
    void setHitLines(const QVector<int> &lines);
    void clearHits();
    void clearAllMarks();
    bool hasBookmark(int line) const { return markers_.value(line, 0) & Bookmark; }
    QVector<int> bookmarkLines() const;

    // 词级高亮（klogg QuickHighlighter / NPP Mark 同款）：
    // 存"词+颜色"规则，绘制时只对可视行匹配 —— 自动跟随编辑，永不失效
    struct WordHighlight {
        QString word;
        QColor color;
        bool caseSensitive = false;
    };
    void addWordHighlight(const QString &word, const QColor &color, bool caseSensitive = false);
    void clearWordHighlights();
    const QVector<WordHighlight> &wordHighlights() const { return wordHls_; }
    // 选中词的临时全局高亮（NPP 行为：选中即高亮所有相同词）
    void setSelectionWord(const QString &w);

    // 捕获组按组着色（正则多字段区分颜色）
    void setGroupHits(const QVector<struct MatchRec> &matches);
    bool hasGroupHits() const { return !groupHits_.isEmpty(); }

    void gotoAndSelect(int line, int col, int length);
    void centerOnLine(int line);

    // ---- 文档元数据 ----
    QString filePath;
    QString codecName = QStringLiteral("UTF-8");
    int eolMode = 0;   // 0=LF 1=CRLF 2=CR
    int untitledIndex = 0;

    // ---- 过滤视图（借鉴 klogg ClippedView：过滤结果是可编辑文档，行号可映射回原文）----
    bool isFilterView = false;
    QVector<QPointer<QObject>> filterSourceDocs;  // 每行的源文档（支持跨文件过滤）
    QVector<int> filterSourceLines;               // 本视图行号 -> 源文档行号
    QString titleOverride;                     // 标签页显示名（过滤视图用）

signals:
    void cursorMoved();
    void lineDoubleClicked(int line);
    void zoomChanged(int pointSize);

private slots:
    // M3 位置保持：增删行时平移书签/高亮/颜色标签（借鉴 klogg 偏移平移）
    void onContentsChange(int position, int removed, int added);

public slots:
    void updateExtraSelections();

protected:
    void resizeEvent(QResizeEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;

private:
    void applyZoom(int delta);
    int basePointSize_ = 11;

private:
    void updateLineNumberAreaWidth(int);
    void onUpdateRequest(const QRect &rect, int dy);
    void paintLineNumberArea(QPaintEvent *event);
    int lineNumberAreaWidth() const;

    void shiftMarkers(int startLine, int removedLines, int delta);

    QWidget *lineNumberArea_;
    QHash<int, quint32> markers_;   // line -> Marker flags
    QVector<WordHighlight> wordHls_;   // 词级高亮规则（绘制时匹配）
    QString selectionWord_;            // 当前选中词（临时高亮）
    QHash<int, QVector<GroupFrag>> groupHits_;  // line -> 捕获组片段
    QVector<int> currentHits_;
    class QTimer *selThrottle_;     // 高亮刷新节流（借鉴 klogg 10ms 节流）
    int lastBlockCount_ = 1;

    friend class LineNumberArea;
};

class LineNumberArea : public QWidget
{
public:
    explicit LineNumberArea(TextEditor *editor) : QWidget(editor), editor_(editor) {}
    QSize sizeHint() const override { return QSize(editor_->lineNumberAreaWidth(), 0); }

protected:
    void paintEvent(QPaintEvent *event) override { editor_->paintLineNumberArea(event); }

private:
    TextEditor *editor_;
};
