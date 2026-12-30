#pragma once

#include <QColor>
#include <QMetaType>
#include <QPair>
#include <QPointer>
#include <QString>
#include <QVector>

class QObject;

// 单条匹配记录：随结果树节点保存，双击可跳回源文档位置。
// M4 起 doc 可以是 TextEditor（可编辑）或 LogView（大文件只读），
// 由 MainWindow 的 docXxx 辅助函数统一分发（借鉴 klogg ViewInterface）。
struct MatchRec {
    QPointer<QObject> doc;
    int line = -1;      // 0-based
    int col = 0;        // 整匹配的列偏移
    int len = 0;
    QString preview;    // 截断后的行内容
    // 捕获组区间 (col,len)，按组号 1..N 顺序；空=无捕获组（按整匹配单色处理）
    QVector<QPair<int, int>> groups;
};

Q_DECLARE_METATYPE(MatchRec)

// 捕获组配色（9 色循环，借鉴 klogg QuickHighlighter 槽位思路）
inline const QColor &groupPalette(int idx)
{
    static const QColor pal[9] = {
        QColor(240, 120, 120, 150), QColor(245, 170, 90, 150), QColor(250, 220, 100, 150),
        QColor(140, 220, 140, 150), QColor(120, 215, 220, 150), QColor(130, 170, 250, 150),
        QColor(190, 140, 240, 150), QColor(245, 140, 200, 150), QColor(170, 170, 170, 150)};
    return pal[((idx % 9) + 9) % 9];
}

// 行内彩色片段（组号 -> 颜色）
struct GroupFrag {
    int col = 0;
    int len = 0;
    int groupIdx = 0;
};
