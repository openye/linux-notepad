# 设计文档

## 1. 定位

Linux 下的 Notepad++ 式编辑器 + 日志过滤器。底座：**Qt 5.15 Widgets（QPlainTextEdit）**，
不依赖 QScintilla/GTK（本机离线可编译）。将来若拿到 QScintilla 源码包，可将编辑层替换为
真正的 Scintilla 引擎（接口已尽量收敛在 `TextEditor` 内）。

## 2. 对 klogg 源码的分析结论（v2，已按 24.11.0 实际代码勘误）

klogg（third_party/klogg-master，版本 24.11.0）核心设计。
**注意**：网上常见的 FileToRead/LinesHierarchy/Query/MatchData/SearchPanel/QScintilla 是
glogg 时代的旧类名，klogg 已全部重构，对照如下：

| 旧概念（glogg） | klogg 24.11 现状 | 文件 |
|---|---|---|
| FileToRead+LinesHierarchy | `LogData`+`IndexingData`+`LinePosition` | src/logdata/include/logdata.h 等 |
| PageList 分页缓存 | `CompressedLinePositionStorage`（streamvbyte 压缩索引） | compressedlinestorage.h |
| Query/SearchOptions | `RegularExpressionPattern`（pattern+4 bool 值类型） | regularexpressionpattern.h |
| MatchData | `SearchResultArray = roaring::Roaring64Map`（行号位图） | logfiltereddataworker.h:86 |
| RESearch | `RegularExpression` + `HsRegularExpression`（Intel Hyperscan） | hsregularexpression.h |
| SearchPanel | 已删除 → `CrawlerWidget` 内多 Tab `FilteredView` | crawlerwidget.cpp |
| QScintilla | **已弃用，纯自绘** `QAbstractScrollArea`（全树 grep scintilla=0） | abstractlogview.h |

### 关键设计要点

- **大文件不用 mmap**：按 5MB 块读，索引**只存每行行尾字节偏移**，取行时 seek 回读；
  TBB flow_graph 流水线让 IO 与解析重叠、内存有界；偏移数组超阈值后切 streamvbyte
  delta 压缩（8 倍省内存换 CPU）。
- **增量 tail 三件套**：① 假行尾 `fakeFinalLF_`（EOF 无 \n 时补假行，追加时自动撤销）；
  ② 索引完成时记录文件**头/尾 5MB xxHash**，变更检测 O(1)（区分 DataAdded/Truncated，
  截断必须全量失效因为行号漂移）；③ 增量搜索只跑新行段 `updateSearch(lastProcessed→newEnd)`，
  结果 Roaring 位图并集并入。
- **结果即虚拟文档**：`LogFilteredData` 与主视图实现同一 `AbstractLogData` 接口
  （`ViewInterface::setData(源|过滤投影)` NVI 模式），UI 代码零改动渲染两种视图；
  匹配行文本不复制，位图 rank/select 反查源行。
- **会话保留**：`searchResultsCache_: map<(pattern,区间) → Roaring>` 搜索缓存秒切旧查询；
  UI 层 **"keep search results" 按钮** → 新建独立结果集 + 新 FilteredView Tab，旧 Tab 冻结保留。
- **高亮 = 绘制时匹配**：paint 时把 搜索词+高亮规则集+QuickFind+选区 合成
  `HighlightedMatch(列区间,色)` 列表（排序去重叠、clamp 到可视列）再切 chunk 绘制，
  只算可视行，天然适配百万行；书签是另一个 Roaring；颜色标签=9 组 QuickHighlighter。
- **布尔查询**：exprtk 把 `"A && !B"` 的原子匹配位图做布尔求值。
- **并行搜索**：TBB function_node 每线程独立 matcher（Hyperscan scratch 非线程安全），
  单节点串行合并位图；AtomicFlag 可中断，中断时只采纳已完成块。

### 已落实到本项目的

| 借鉴点 | 落地 |
|---|---|
| 结果会话累积不覆盖 | 结果树顶层=会话节点，Enter 新建会话，F3 只在会话内移动（addSessionNode） |
| keep results → 独立结果集 Tab | createFilterView()：匹配行 → 新**可编辑**标签页 + 行号映射，双击跳回原文 |
| 只算可视行 | ExtraSelections 仅视口内命中行；30ms 节流重建 |
| 大文档保护 | >40MB 跳过实时扫描；>20 万行跳过行号文字 |
| 零长匹配跳过 / 上限 | capturedLength==0 跳过；100k 匹配上限 + 结果树 10k 子项上限 |
| **ViewInterface 双视图统一**（M4） | MatchRec.doc=QPointer<QObject>；currentDoc()+docName/docLineCount/docLineText/docSetHits/docClearHits 分发 TextEditor/LogView；搜索/结果树/过滤导出/跳转对两种视图透明 |
| **行尾偏移索引**（M4，LogView） | mmap 整文件 + QVector<qint64> lineEnds_（memchr 扫描，200MB 秒级建完）；取行按需 fromUtf8 不复制全文；无结尾换行补虚拟行尾（fakeFinalLF） |
| **绘制时匹配高亮**（M4） | hits_ 有序向量 + binary_search；paint 只转换/绘制视口行；当前匹配片段 selCol_/selLen_ 叠加色块 |
| 搜索可取消（M4） | scanMatchesSync 带 QProgressDialog，取消返回部分结果 |

**M4 实测**：200MB / 2,995,931 行日志，索引后进程 RSS ~120MB（编辑器全载需 500MB+）；
ERROR 全文件扫描出结果并入会话树；跳回定位+片段高亮正常；`--logview` 命令行直开。

**已知取舍**：M4 索引/搜索为同步+进度框（klogg 是 TBB 流水线+Hyperscan 多线程），
GB 级文件的搜索并行化、streamvbyte 索引压缩、增量 tail 留给后续。

### 路线图（按投入产出排序，机制名已对齐 klogg 24.11）

- ~~**M2** 结果面板增强~~ **已完成**：处数/行数统计、PreviewDelegate 列内匹配片段高亮、
  会话右键再过滤、9 色标签。
- ~~**M3** 位置保持~~ **已完成**：contentsChange→shiftMarkers 平移书签/高亮/颜色标签，
  会话 ⚠ 过期标记 + 右键重跑。
- ~~**M4** 大文件~~ **已完成**：LogView（mmap+行尾偏移数组+按需取行+绘制时匹配），
  >64MB 询问选视图，`--logview` 直开，见上表实测数据。
- **M5** 体验补齐（剩余）：分屏、列编辑、多光标、语法高亮（lexilla 表驱动移植，
  geany-master/scintilla/lexilla 已有源码）、tail -f（假行尾 + 头尾 hash + 增量搜索三件套）、
  目录级"在文件中查找"（QThread 分块并行 + 位图合并）、LogView 搜索多线程化、
  索引 streamvbyte 压缩。

## 3. 模块结构

```
TextEditor (QPlainTextEdit)
 ├─ 行号槽+标记槽：书签(红三角)/命中(橙点)，仅画视口内
 ├─ markers_: QHash<line, flags>   —— 标记唯一真源
 ├─ ExtraSelections               —— 只含视口内命中行，30ms 节流重建
 └─ 过滤视图元数据                 —— filterSourceDoc + filterSourceLines[]

MainWindow
 ├─ QTabWidget（多文档，● 修改标记）
 ├─ 扫描：scanMatches(逐行 globalMatch, 上限 100k)
 ├─ 会话：activeSession_ 缓存；textChanged 置失效（F3 触发重扫）
 ├─ 结果树：会话节点(时间+模式+计数) → 匹配子项(文件:行:列 预览 + MatchRec role data)
 └─ 替换：逐行重组 + begin/endEditBlock（零匹配安全）
```

## 4. 参考源码索引

- klogg 关键文件：`src/logdata/{logdata,logdataworker,logfiltereddata*,linepositionarray,
  compressedlinestorage}.*`、`src/regex/{regularexpressionpattern,regularexpression,
  hsregularexpression,booleanevaluator}.*`、`src/ui/{crawlerwidget,filteredview,
  logmainview,abstractlogview,overview}.*`
- geany 关键：`scintilla/`（含 lexilla，可离线移植词法器）、`src/search.c`（结果窗口）、
  `src/editor.c`（标记/高亮 API 用法）
