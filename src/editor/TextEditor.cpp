#include "TextEditor.h"

#include <QFontDatabase>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextFormat>
#include <QTimer>

TextEditor::TextEditor(QWidget *parent) : QPlainTextEdit(parent)
{
    lineNumberArea_ = new LineNumberArea(this);

    connect(this, &QPlainTextEdit::blockCountChanged,
            this, &TextEditor::updateLineNumberAreaWidth);
    connect(this, &QPlainTextEdit::updateRequest,
            this, &TextEditor::onUpdateRequest);
    connect(this, &TextEditor::cursorMoved,
            this, &TextEditor::updateExtraSelections);

    // 滚动/输入时高亮刷新节流，避免每帧重算（借鉴 klogg updateResults 的节流思路）
    selThrottle_ = new QTimer(this);
    selThrottle_->setSingleShot(true);
    selThrottle_->setInterval(30);
    connect(selThrottle_, &QTimer::timeout, this, &TextEditor::updateExtraSelections);

    // M3：编辑导致的行增删 -> 标记平移。注意 QPlainTextEdit 私有槽先连接、
    // 会先发 blockCountChanged，但我们在本槽内自己维护 lastBlockCount_，不受影响。
    connect(document(), &QTextDocument::contentsChange,
            this, &TextEditor::onContentsChange);
    lastBlockCount_ = blockCount();

    setLineWrapMode(QPlainTextEdit::NoWrap);
    setTabStopDistance(4 * QFontMetricsF(document()->defaultFont()).horizontalAdvance(' '));

    // 默认等宽字体，贴近 Notepad++ 观感
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    basePointSize_ = font().pointSize() > 0 ? font().pointSize() : 11;

    updateLineNumberAreaWidth(0);
    updateExtraSelections();
}

int TextEditor::lineNumberAreaWidth() const
{
    int digits = 3;
    int lines = blockCount();
    if (lines > 0)
        digits = QString::number(lines).size();
    const int markerW = 14;
    return 8 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits + 4 + markerW;
}

void TextEditor::updateLineNumberAreaWidth(int)
{
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
}

void TextEditor::onUpdateRequest(const QRect &rect, int dy)
{
    if (dy) {
        lineNumberArea_->scroll(0, dy);
    } else {
        const QRect r = rect.translated(-viewportMargins().left(), -viewportMargins().top());
        lineNumberArea_->update(r.intersected(lineNumberArea_->rect()));
    }
    if (rect.contains(viewport()->rect()))
        updateLineNumberAreaWidth(0);
    selThrottle_->start();
}

void TextEditor::mouseDoubleClickEvent(QMouseEvent *e)
{
    QPlainTextEdit::mouseDoubleClickEvent(e);
    emit lineDoubleClicked(textCursor().blockNumber());
}

void TextEditor::applyZoom(int delta)
{
    QFont f = font();
    const int ps = f.pointSize() > 0 ? f.pointSize() : basePointSize_;
    const int next = qBound(6, ps + delta, 32);
    if (next == ps)
        return;
    f.setPointSize(next);
    setFont(f);
    setTabStopDistance(4 * QFontMetricsF(f).horizontalAdvance(QLatin1Char(' ')));
    lineNumberArea_->update();
    updateExtraSelections();
    emit zoomChanged(next);
}

void TextEditor::wheelEvent(QWheelEvent *e)
{
    if (e->modifiers() & Qt::ControlModifier) {
        applyZoom(e->angleDelta().y() > 0 ? 1 : -1);
        e->accept();
        return;
    }
    QPlainTextEdit::wheelEvent(e);
}

void TextEditor::onContentsChange(int position, int removed, int added)
{
    Q_UNUSED(removed)
    const int newCount = blockCount();
    const int delta = newCount - lastBlockCount_;   // 行数净变化
    lastBlockCount_ = newCount;
    if (delta == 0)
        return;  // 行内编辑，标记所在行不变

    // 新增文本里包含几个换行 = 跨越了几个块边界
    int addedNewlines = 0;
    if (added > 0) {
        const int startBlk = document()->findBlock(position).blockNumber();
        const int endBlk = document()->findBlock(position + qMax(0, added - 1)).blockNumber();
        addedNewlines = endBlk - startBlk;
    }
    const int removedNewlines = addedNewlines - delta;
    const int startLine = document()->findBlock(position).blockNumber();
    shiftMarkers(startLine, qMax(0, removedNewlines), delta);
}

void TextEditor::shiftMarkers(int startLine, int removedLines, int delta)
{
    auto shift = [startLine, removedLines, delta](int line) -> int {
        if (line <= startLine)
            return line;                                  // 编辑点之前的行不动
        if (line <= startLine + removedLines)
            return -1;                                    // 被删除的行
        return line + delta;                              // 之后的行整体平移
    };

    if (!markers_.isEmpty()) {
        QHash<int, quint32> out;
        for (auto it = markers_.constBegin(); it != markers_.constEnd(); ++it) {
            const int nl = shift(it.key());
            if (nl < 0) {
                // 被删行上的书签合并到编辑起始行，避免书签无声丢失
                if (it.value() & Bookmark)
                    out.insert(startLine, out.value(startLine, 0) | Bookmark);
            } else {
                out.insert(nl, out.value(nl, 0) | it.value());
            }
        }
        markers_ = out;
        currentHits_.clear();
        for (auto it = markers_.constBegin(); it != markers_.constEnd(); ++it)
            if (it.value() & MarkHit)
                currentHits_.append(it.key());
        std::sort(currentHits_.begin(), currentHits_.end());
    }

    // 词级高亮按内容匹配，无需随编辑平移
    lineNumberArea_->update();
    updateExtraSelections();
}

void TextEditor::resizeEvent(QResizeEvent *e)
{
    QPlainTextEdit::resizeEvent(e);
    QRect cr = contentsRect();
    lineNumberArea_->setGeometry(QRect(cr.left(), cr.top(), lineNumberAreaWidth(), cr.height()));
}

void TextEditor::keyPressEvent(QKeyEvent *e)
{
    // Ctrl+0 恢复默认字号（浏览器/NPP 习惯）
    if (e->modifiers() == Qt::ControlModifier && e->key() == Qt::Key_0) {
        applyZoom(basePointSize_ - (font().pointSize() > 0 ? font().pointSize() : basePointSize_));
        e->accept();
        return;
    }
    QPlainTextEdit::keyPressEvent(e);
    emit cursorMoved();
}

void TextEditor::mouseReleaseEvent(QMouseEvent *e)
{
    QPlainTextEdit::mouseReleaseEvent(e);
    emit cursorMoved();
}

void TextEditor::paintLineNumberArea(QPaintEvent *event)
{
    QPainter p(lineNumberArea_);
    p.fillRect(event->rect(), palette().color(QPalette::Window).darker(108));

    QTextBlock block = firstVisibleBlock();
    int bn = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    const int curLine = textCursor().blockNumber();
    const int markerW = 14;
    const int numW = lineNumberAreaWidth() - markerW - 6;
    // 超大文档跳过行号文字，只画标记（借鉴 klogg 行号缓存上限策略）
    const bool showNums = blockCount() <= 200000;

    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            const quint32 m = markers_.value(bn, 0);
            const int h = qMax(10, bottom - top);
            if (m & Bookmark) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(214, 78, 68));
                p.drawPolygon(QPolygonF() << QPointF(numW + 8, top + (h - 9) / 2.0)
                                          << QPointF(numW + 8, top + (h + 9) / 2.0)
                                          << QPointF(numW + 16, top + h / 2.0));
            } else if (m & MarkHit) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(240, 173, 78));
                p.drawEllipse(QPointF(numW + 12, top + h / 2.0), 3.5, 3.5);
            }
            if (showNums) {
                p.setPen(bn == curLine ? palette().color(QPalette::WindowText)
                                       : palette().color(QPalette::Mid));
                p.drawText(0, top, numW, h, Qt::AlignRight | Qt::AlignVCenter,
                           QString::number(bn + 1));
            }
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++bn;
    }
}

void TextEditor::updateExtraSelections()
{
    QList<QTextEdit::ExtraSelection> sels;

    // 当前行浅色高亮
    {
        QTextEdit::ExtraSelection sel;
        sel.format.setBackground(palette().color(QPalette::Highlight).lighter(180));
        sel.format.setProperty(QTextFormat::FullWidthSelection, true);
        sel.cursor = textCursor();
        sel.cursor.clearSelection();
        sels.append(sel);
    }

    // 选中词即时刷新（NPP 行为：选中即高亮所有相同词）
    {
        const QString sel = textCursor().selectedText();
        selectionWord_ = (sel.size() >= 1 && sel.size() <= 120
                          && !sel.contains(QChar(0x2029)) && !sel.contains(QLatin1Char('\n')))
                             ? sel : QString();
    }

    // 视口内绘制时匹配：词级高亮规则 + 选中词 + 捕获组片段 + 搜索命中整行
    if (!currentHits_.isEmpty() || !wordHls_.isEmpty() || !selectionWord_.isEmpty()
        || !groupHits_.isEmpty()) {
        QTextBlock block = firstVisibleBlock();
        int bn = block.blockNumber();
        int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
        int bottom = top + qRound(blockBoundingRect(block).height());
        while (block.isValid() && top <= viewport()->rect().bottom()) {
            if (block.isVisible() && bottom >= viewport()->rect().top()) {
                const QString text = block.text();
                bool anyWordHl = false;
                // 词级高亮规则（klogg QuickHighlighter：绘制时匹配，编辑后自动正确）
                for (const WordHighlight &w : wordHls_) {
                    int from = 0, guard = 0;
                    const Qt::CaseSensitivity cs =
                        w.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
                    int idx;
                    while (guard < 100 && (idx = text.indexOf(w.word, from, cs)) >= 0) {
                        QTextEdit::ExtraSelection sel;
                        sel.format.setBackground(w.color);
                        QTextCursor c(block);
                        c.setPosition(block.position() + idx);
                        c.setPosition(block.position() + idx + w.word.size(),
                                      QTextCursor::KeepAnchor);
                        sel.cursor = c;
                        sels.append(sel);
                        from = idx + qMax(1, int(w.word.size()));
                        anyWordHl = true;
                        ++guard;
                    }
                }
                // 选中词的临时高亮（淡蓝，区别于搜索黄色）
                if (!selectionWord_.isEmpty()) {
                    int from = 0, guard = 0;
                    int idx;
                    while (guard < 100
                           && (idx = text.indexOf(selectionWord_, from, Qt::CaseSensitive)) >= 0) {
                        if (idx != textCursor().selectionStart() - block.position()
                            || selectionWord_.size() != textCursor().selectionEnd() - textCursor().selectionStart()) {
                            QTextEdit::ExtraSelection sel;
                            sel.format.setBackground(QColor(140, 190, 255, 110));
                            QTextCursor c(block);
                            c.setPosition(block.position() + idx);
                            c.setPosition(block.position() + idx + selectionWord_.size(),
                                          QTextCursor::KeepAnchor);
                            sel.cursor = c;
                            sels.append(sel);
                        }
                        from = idx + qMax(1, selectionWord_.size());
                        ++guard;
                    }
                }
                const auto frags = groupHits_.value(bn);
                if (!frags.isEmpty()) {
                    // 有捕获组：只给各字段片段上色，不铺整行
                    for (const GroupFrag &f : frags) {
                        QTextEdit::ExtraSelection sel;
                        sel.format.setBackground(groupPalette(f.groupIdx));
                        QTextCursor c(block);
                        c.setPosition(block.position() + f.col);
                        c.setPosition(block.position() + f.col + f.len, QTextCursor::KeepAnchor);
                        sel.cursor = c;
                        sels.append(sel);
                    }
                } else if (!anyWordHl && (markers_.value(bn, 0) & MarkHit)) {
                    QTextEdit::ExtraSelection sel;
                    sel.format.setBackground(QColor(250, 220, 100, 130));
                    sel.format.setProperty(QTextFormat::FullWidthSelection, true);
                    sel.cursor = QTextCursor(block);
                    sels.append(sel);
                }
            }
            block = block.next();
            top = bottom;
            bottom = top + qRound(blockBoundingRect(block).height());
            ++bn;
        }
    }

    setExtraSelections(sels);
}

void TextEditor::toggleBookmarkAtLine(int line)
{
    quint32 m = markers_.value(line, 0);
    if (m & Bookmark)
        markers_.remove(line);
    else
        markers_.insert(line, m | Bookmark);
    lineNumberArea_->update();
}

void TextEditor::setHitLines(const QVector<int> &lines)
{
    clearHits();
    currentHits_ = lines;
    for (int ln : lines)
        markers_.insert(ln, markers_.value(ln, 0) | MarkHit);
    lineNumberArea_->update();
    updateExtraSelections();
}

void TextEditor::setGroupHits(const QVector<MatchRec> &matches)
{
    groupHits_.clear();
    for (const MatchRec &m : matches) {
        if (m.line < 0 || m.groups.isEmpty())
            continue;
        QVector<GroupFrag> &frags = groupHits_[m.line];
        for (int g = 0; g < m.groups.size(); ++g)
            frags.append({m.groups.at(g).first, m.groups.at(g).second, g});
    }
    updateExtraSelections();
}

void TextEditor::clearHits()
{
    groupHits_.clear();
    for (int ln : currentHits_) {
        quint32 m = markers_.value(ln, 0) & ~quint32(MarkHit);
        if (m)
            markers_.insert(ln, m);
        else
            markers_.remove(ln);
    }
    currentHits_.clear();
    lineNumberArea_->update();
    updateExtraSelections();
}

void TextEditor::clearAllMarks()
{
    markers_.clear();
    currentHits_.clear();
    groupHits_.clear();
    wordHls_.clear();
    lineNumberArea_->update();
    updateExtraSelections();
}

void TextEditor::addWordHighlight(const QString &word, const QColor &color, bool caseSensitive)
{
    if (word.isEmpty())
        return;
    for (int i = 0; i < wordHls_.size(); ++i) {
        if (wordHls_.at(i).word == word) {   // 同词重复设置 = 换色
            wordHls_[i].color = color;
            wordHls_[i].caseSensitive = caseSensitive;
            updateExtraSelections();
            return;
        }
    }
    if (wordHls_.size() >= 24)
        wordHls_.removeFirst();   // 规则上限，最早的淘汰
    wordHls_.append({word, color, caseSensitive});
    updateExtraSelections();
}

void TextEditor::clearWordHighlights()
{
    wordHls_.clear();
    updateExtraSelections();
}

void TextEditor::setSelectionWord(const QString &w)
{
    selectionWord_ = (w.size() >= 1 && w.size() <= 120) ? w : QString();
    updateExtraSelections();
}

QVector<int> TextEditor::bookmarkLines() const
{
    QVector<int> out;
    for (auto it = markers_.constBegin(); it != markers_.constEnd(); ++it)
        if (it.value() & Bookmark)
            out.append(it.key());
    std::sort(out.begin(), out.end());
    return out;
}

void TextEditor::centerOnLine(int line)
{
    Q_UNUSED(line)
    // 关键修复：setTextCursor 不会滚动视口（Qt 经典陷阱），而手写
    // blockBoundingGeometry 差值对未布局的远端行几何值错误。
    // 用 QPlainTextEdit 自带的 centerCursor()，它正确处理惰性布局。
    centerCursor();
    lineNumberArea_->update();
    updateExtraSelections();
}

void TextEditor::gotoAndSelect(int line, int col, int length)
{
    QTextBlock block = document()->findBlockByNumber(line);
    if (!block.isValid())
        return;
    const int start = block.position() + qMin(col, block.length() - 1);
    QTextCursor cur(document());
    cur.setPosition(start);
    cur.setPosition(qMin(start + length, block.position() + block.length() - 1),
                    QTextCursor::KeepAnchor);
    setTextCursor(cur);
    centerOnLine(line);
    // 超长行：水平滚动把匹配片段带到视野内（否则选区在屏幕外，看似没高亮）
    if (lineWrapMode() == QPlainTextEdit::NoWrap) {
        const int charW = qMax(1, fontMetrics().horizontalAdvance(QLatin1Char('9')));
        horizontalScrollBar()->setValue(qMax(0, col * charW - viewport()->width() / 3));
    }
    emit cursorMoved();
}
