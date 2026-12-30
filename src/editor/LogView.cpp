#include "LogView.h"

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QProgressDialog>
#include <QRegularExpression>
#include <QScrollBar>
#include <algorithm>
#include <cstring>

LogView::LogView(QWidget *parent) : QAbstractScrollArea(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setFrameShape(QFrame::NoFrame);
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    basePointSize_ = font().pointSize() > 0 ? font().pointSize() : 11;
    horizontalScrollBar()->setSingleStep(4);
    connect(verticalScrollBar(), &QScrollBar::valueChanged,
            viewport(), qOverload<>(&QWidget::update));
    connect(horizontalScrollBar(), &QScrollBar::valueChanged,
            viewport(), qOverload<>(&QWidget::update));
}

LogView::~LogView()
{
    if (file_ && mapAddr_) {
        file_->unmap(reinterpret_cast<uchar *>(mapAddr_));
        mapAddr_ = nullptr;
    }
    delete file_;
}

QString LogView::viewName() const
{
    return QFileInfo(filePath_).fileName();
}

bool LogView::openFile(const QString &path, bool *partial, QString *err)
{
    filePath_ = path;
    file_ = new QFile(path);
    if (!file_->open(QIODevice::ReadOnly)) {
        *err = file_->errorString();
        return false;
    }
    fileSize_ = file_->size();
    mapAddr_ = reinterpret_cast<char *>(file_->map(0, fileSize_));
    if (mapAddr_) {
        mapLen_ = fileSize_;
    } else {
        fallback_ = file_->readAll();   // 回退：整读内存（仍比 QString 省一半）
        mapAddr_ = fallback_.data();
        mapLen_ = fallback_.size();
    }
    bool part = false;
    if (!buildIndex())
        part = true;
    if (partial)
        *partial = part;
    updateBarRanges();
    viewport()->update();
    return true;
}

bool LogView::buildIndex()
{
    QProgressDialog dlg(QStringLiteral("正在为大文件建立行索引…"),
                        QStringLiteral("取消"), 0, 100, this);
    dlg.setWindowModality(Qt::ApplicationModal);
    dlg.setMinimumDuration(200);
    dlg.setValue(0);

    lineEnds_.reserve(int(mapLen_ / 40));   // 假设平均 40 字节/行，可增长
    const char *base = mapAddr_;
    qint64 pos = 0;
    qint64 lineStartPos = 0;
    int nextPct = 5;
    while (pos < mapLen_) {
        const void *nl = std::memchr(base + pos, '\n', size_t(mapLen_ - pos));
        if (!nl)
            break;
        const qint64 end = pos + (static_cast<const char *>(nl) - (base + pos));
        lineEnds_.append(end);
        const int len = int(end - lineStartPos);
        if (len > maxLineBytes_)
            maxLineBytes_ = len;
        lineStartPos = end + 1;
        pos = end + 1;
        const int pct = int(pos * 100 / qMax<qint64>(1, mapLen_));
        if (pct >= nextPct) {
            dlg.setValue(pct);
            nextPct = pct + 5;
            if (dlg.wasCanceled()) {
                indexDone_ = false;      // 保留部分索引，可继续浏览/搜索已索引部分
                return false;
            }
        }
    }
    if (pos < mapLen_) {                 // 无结尾换行的“假行尾”（借鉴 klogg fakeFinalLF）
        lineEnds_.append(mapLen_ - 1);
        const int len = int(mapLen_ - 1 - lineStartPos);
        if (len > maxLineBytes_)
            maxLineBytes_ = len;
    }
    dlg.setValue(100);
    indexDone_ = true;
    return true;
}

qint64 LogView::lineStart(int line) const
{
    return line <= 0 ? 0 : lineEnds_.at(line - 1) + 1;
}

QString LogView::lineText(int line) const
{
    if (line < 0 || line >= lineEnds_.size())
        return QString();
    const qint64 s = lineStart(line);
    const qint64 e = lineEnds_.at(line);
    if (e < s)
        return QString();
    return QString::fromUtf8(mapAddr_ + s, int(e - s));
}

int LogView::lineHeight() const
{
    return fontMetrics().height();
}

int LogView::marginWidth() const
{
    int digits = 6;
    if (lineCount() > 0)
        digits = QString::number(lineCount()).size();
    return 8 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits + 18;
}

void LogView::updateBarRanges()
{
    const int lh = lineHeight();
    const int total = lineCount();
    verticalScrollBar()->setRange(0, qMax(0, total * lh - viewport()->height() + lh));
    verticalScrollBar()->setPageStep(qMax(1, viewport()->height() / lh));
    const int charW = qMax(1, fontMetrics().horizontalAdvance(QLatin1Char('9')));
    horizontalScrollBar()->setRange(0,
        qMax(0, int(maxLineBytes_ * charW) - viewport()->width() + marginWidth()));
    horizontalScrollBar()->setPageStep(viewport()->width());
}

void LogView::resizeEvent(QResizeEvent *e)
{
    QAbstractScrollArea::resizeEvent(e);
    updateBarRanges();
}

bool LogView::isHit(int line) const
{
    return std::binary_search(hits_.begin(), hits_.end(), line);
}

void LogView::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    const QFontMetricsF fm(font());
    const int lh = lineHeight();
    const int ascent = qRound(fm.ascent());
    const int marginW = marginWidth();
    const int voff = verticalScrollBar()->value();
    const int hoff = horizontalScrollBar()->value();
    const int first = voff / lh;
    int y = -(voff % lh);
    const int count = lineCount();
    const int charW = qMax(1, fontMetrics().horizontalAdvance(QLatin1Char('9')));

    p.fillRect(viewport()->rect(), palette().color(QPalette::Base));
    p.setFont(font());

    for (int line = first; y < viewport()->height() && line < count; ++line, y += lh) {
        // 行号槽背景
        p.fillRect(0, y, marginW, lh, palette().color(QPalette::Window).darker(108));
        const bool hit = isHit(line);
        const auto frags = groupHits_.value(line);
        if (hit && frags.isEmpty())
            p.fillRect(marginW, y, viewport()->width() - marginW, lh, QColor(250, 220, 100, 130));
        if (line == curLine_)
            p.fillRect(marginW, y, viewport()->width() - marginW, lh,
                       palette().color(QPalette::Highlight).lighter(185));
        // 书签三角 / 命中圆点
        if (bookmarks_.contains(line)) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(214, 78, 68));
            p.drawPolygon(QPolygonF() << QPointF(marginW - 15, y + (lh - 9) / 2.0)
                                      << QPointF(marginW - 15, y + (lh + 9) / 2.0)
                                      << QPointF(marginW - 7, y + lh / 2.0));
        } else if (hit) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(240, 173, 78));
            p.drawEllipse(QPointF(marginW - 11.0, y + lh / 2.0), 3.5, 3.5);
        }
        // 行号
        p.setPen(line == curLine_ ? palette().color(QPalette::WindowText)
                                  : palette().color(QPalette::Mid));
        p.drawText(0, y, marginW - 20, lh, Qt::AlignRight | Qt::AlignVCenter,
                   QString::number(line + 1));
        // 内容
        const int x = marginW + 4 - hoff;
        if (x < viewport()->width()) {
            p.setPen(palette().color(QPalette::Text));
            p.drawText(x, y + ascent, lineText(line));
        }
        // 捕获组片段按组着色（绘制时叠加，借鉴 klogg LineChunk）
        if (!frags.isEmpty()) {
            p.setClipRect(QRect(marginW, y, viewport()->width() - marginW, lh));
            for (const GroupFrag &f : frags)
                p.fillRect(QRect(marginW + 4 + f.col * charW - hoff, y + 1,
                                 f.len * charW, lh - 2),
                           groupPalette(f.groupIdx));
            p.setClipping(false);
        }
        // 当前匹配片段（绘制时叠加，借鉴 klogg LineChunk 思路）
        if (line == curLine_ && selLen_ > 0) {
            p.setClipRect(QRect(marginW, y, viewport()->width() - marginW, lh));
            p.fillRect(QRect(marginW + 4 + selCol_ * charW - hoff, y + 1,
                             selLen_ * charW, lh - 2),
                       QColor(250, 200, 60, 180));
            p.setClipping(false);
        }
    }
    // 末行以下的槽背景
    if (y < viewport()->height())
        p.fillRect(0, y, marginW, viewport()->height() - y,
                   palette().color(QPalette::Window).darker(108));
}

void LogView::moveCursorTo(int line)
{
    const int count = lineCount();
    if (count == 0)
        return;
    curLine_ = qBound(0, line, count - 1);
    const int lh = lineHeight();
    const int voff = verticalScrollBar()->value();
    const int vh = viewport()->height();
    if (curLine_ * lh < voff)
        verticalScrollBar()->setValue(curLine_ * lh);
    else if ((curLine_ + 1) * lh > voff + vh)
        verticalScrollBar()->setValue((curLine_ + 1) * lh - vh);
    viewport()->update();
    emit cursorMoved();
}

void LogView::gotoLine(int line, int col, int len)
{
    selCol_ = col;
    selLen_ = len;
    moveCursorTo(line);
    // 超长行：水平滚动到匹配片段，保证可见
    if (selLen_ > 0) {
        const int charW = qMax(1, fontMetrics().horizontalAdvance(QLatin1Char('9')));
        horizontalScrollBar()->setValue(qMax(0, selCol_ * charW - viewport()->width() / 3));
        viewport()->update();
    }
}

void LogView::applyZoom(int delta)
{
    QFont f = font();
    const int ps = f.pointSize() > 0 ? f.pointSize() : basePointSize_;
    const int next = qBound(6, ps + delta, 32);
    if (next == ps)
        return;
    // 缩放保持当前行在视口顶部附近的相对位置：换算新行高后恢复滚动比例
    const int oldLh = lineHeight();
    const int anchor = verticalScrollBar()->value() / qMax(1, oldLh);
    f.setPointSize(next);
    setFont(f);
    updateBarRanges();
    verticalScrollBar()->setValue(anchor * lineHeight());
    viewport()->update();
    emit zoomChanged(next);
}

void LogView::wheelEvent(QWheelEvent *e)
{
    if (e->modifiers() & Qt::ControlModifier) {
        applyZoom(e->angleDelta().y() > 0 ? 1 : -1);
        e->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(e);
}

void LogView::keyPressEvent(QKeyEvent *e)
{
    if (e->modifiers() == Qt::ControlModifier && e->key() == Qt::Key_0) {
        applyZoom(basePointSize_ - (font().pointSize() > 0 ? font().pointSize() : basePointSize_));
        return;
    }
    const int count = lineCount();
    switch (e->key()) {
    case Qt::Key_Up:    moveCursorTo(curLine_ - 1); return;
    case Qt::Key_Down:  moveCursorTo(curLine_ + 1); return;
    case Qt::Key_PageUp:   moveCursorTo(curLine_ - verticalScrollBar()->pageStep()); return;
    case Qt::Key_PageDown: moveCursorTo(curLine_ + verticalScrollBar()->pageStep()); return;
    case Qt::Key_Home:
        moveCursorTo(e->modifiers() & Qt::ControlModifier ? 0 : curLine_);
        if (!(e->modifiers() & Qt::ControlModifier))
            horizontalScrollBar()->setValue(0);
        return;
    case Qt::Key_End:
        moveCursorTo(e->modifiers() & Qt::ControlModifier ? count - 1 : curLine_);
        if (!(e->modifiers() & Qt::ControlModifier))
            horizontalScrollBar()->setValue(horizontalScrollBar()->maximum());
        return;
    case Qt::Key_F2:
        if (e->modifiers() & Qt::ControlModifier) {
            toggleBookmark(curLine_);
            return;
        }
        break;
    case Qt::Key_C:
        if (e->modifiers() & Qt::ControlModifier) {
            QApplication::clipboard()->setText(currentLineText());
            return;
        }
        break;
    default: break;
    }
    QAbstractScrollArea::keyPressEvent(e);
}

void LogView::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) {
        const int lh = lineHeight();
        const int line = (verticalScrollBar()->value() + e->pos().y()) / lh;
        if (e->pos().x() < marginWidth()) {
            toggleBookmark(qBound(0, line, qMax(0, lineCount() - 1)));
        } else if (line >= 0 && line < lineCount()) {
            selLen_ = 0;
            moveCursorTo(line);
        }
        setFocus();
    }
    QAbstractScrollArea::mousePressEvent(e);
}

void LogView::setHitLines(const QVector<int> &lines)
{
    hits_ = lines;
    std::sort(hits_.begin(), hits_.end());
    hits_.erase(std::unique(hits_.begin(), hits_.end()), hits_.end());
    viewport()->update();
}

void LogView::setGroupHits(const QVector<MatchRec> &matches)
{
    groupHits_.clear();
    for (const MatchRec &m : matches) {
        if (m.line < 0 || m.groups.isEmpty())
            continue;
        QVector<GroupFrag> &frags = groupHits_[m.line];
        for (int g = 0; g < m.groups.size(); ++g)
            frags.append({m.groups.at(g).first, m.groups.at(g).second, g});
    }
    viewport()->update();
}

void LogView::clearHits()
{
    hits_.clear();
    groupHits_.clear();
    viewport()->update();
}

void LogView::clearAllMarks()
{
    hits_.clear();
    groupHits_.clear();
    bookmarks_.clear();
    viewport()->update();
}

void LogView::toggleBookmark(int line)
{
    if (bookmarks_.contains(line))
        bookmarks_.remove(line);
    else
        bookmarks_.insert(line);
    viewport()->update();
}

QVector<int> LogView::bookmarkLines() const
{
    QVector<int> out(bookmarks_.begin(), bookmarks_.end());
    std::sort(out.begin(), out.end());
    return out;
}

QVector<MatchRec> LogView::scanMatchesSync(const QRegularExpression &re, int maxMatches,
                                           bool *cancelled)
{
    QVector<MatchRec> out;
    if (cancelled)
        *cancelled = false;
    const int total = lineCount();
    QProgressDialog dlg(QStringLiteral("正在扫描大文件（只读视图，可取消）…"),
                        QStringLiteral("取消"), 0, qMax(1, total), this);
    dlg.setWindowModality(Qt::ApplicationModal);
    dlg.setMinimumDuration(300);
    for (int line = 0; line < total; ++line) {
        if (line % 5000 == 0) {
            dlg.setValue(line);
            if (dlg.wasCanceled()) {
                if (cancelled)
                    *cancelled = true;
                break;
            }
        }
        const QString text = lineText(line);
        if (text.isEmpty())
            continue;
        QRegularExpressionMatchIterator it = re.globalMatch(text);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0)
                continue;
            MatchRec rec{nullptr, line, m.capturedStart(), m.capturedLength(), text.left(600)};
            const int ng = m.lastCapturedIndex();
            for (int g = 1; g <= ng; ++g)
                if (m.capturedStart(g) >= 0 && m.capturedLength(g) > 0)
                    rec.groups.append({m.capturedStart(g), m.capturedLength(g)});
            out.append(rec);
            if (out.size() >= maxMatches) {
                dlg.setValue(total);
                return out;
            }
        }
    }
    dlg.setValue(total);
    return out;
}
