# 差异对比：Geany vs klogg vs Linux Notepad

> 本项目的出发点：在 Linux 上获得 Notepad++ 式体验。Geany 与 klogg 各解决了
> 一半问题，也各留下一半痛点。下表基于本项目对三者源码/实际使用的分析
> （klogg 24.11、Geany 2.0），✓=支持 ✗=不支持 △=部分支持。

## 功能矩阵

| 能力 | Geany 2.0 (GTK3+Scintilla) | klogg 24.11 (Qt 自绘) | Linux Notepad (Qt5 Widgets) |
|---|---|---|---|
| 定位 | 轻量 IDE / 通用编辑器 | 只读大日志查看器 | **编辑器 + 日志过滤器混合体** |
| 文档可编辑 | ✓ 完整编辑 | ✗ 只读 | ✓ 编辑 + 替换（`\1..\9`）+ 撤销 |
| 新建空白文档 | ✓ | ✗ | ✓ Ctrl+N |
| GB 级大文件 | ✗ 全量载入 Scintilla，卡死 | ✓ mmap + 行索引 + 多线程搜索 | ✓ mmap + 行尾偏移索引（搜索单线程、可取消） |
| **搜索结果保留** | ✗ 单一结果窗口，新搜索覆盖旧结果 | △ 每查询一个 Tab（keep results），相互独立视图 | ✓ **同一面板会话树累积**，可重跑/再过滤/单删 |
| **正则捕获组按组着色** | ✗ | ✗（按规则着色，非组内字段） | ✓ 组号 1..N → 9 色循环 |
| 标记/高亮 | △ 搜索 Mark 临时性 | ✓ 高亮规则集 + 9 色 QuickHighlighter | ✓ 词级高亮 + **自定义取色器** + 选中即高亮 |
| 高亮跟随编辑 | ✗ 结果行号失效 | ✓ 偏移校正 | ✓ contentsChange 平移 + 会话过期自动重跑 |
| 书签 | ✓ marker | ✓ | ✓ Ctrl+F2 / 点击行号槽 |
| **过滤视图** | ✗ | ✓ ClippedView 只读 + 双向跳转 | ✓ **可编辑 Tab** + 二次过滤成管道 + 双向跳转 |
| tail -f 实时过滤 | ✗ | ✓ follow + 增量搜索 + 头尾 hash 截断检测 | ✗（路线图 M5） |
| 搜索历史 | △ 对话框记忆 | ✓ SavedSearches | ✓ 下拉 + QSettings 持久化 |
| 布尔查询 `A && !B` | ✗ | ✓ exprtk | ✗（路线图） |
| 语法高亮 | ✓ Scintilla lexers | ✗ | ✗（路线图：lexilla 表驱动） |
| 分屏 / 多光标 | △ 分屏 ✓ | ✗ | ✗（路线图） |
| 匹配密度总览条 | ✗ | ✓ Overview | ✗（路线图） |
| 搜索性能 | 单线程 GLib 正则 | Hyperscan + 多 worker 并行 | QRegularExpression 单线程（进度+取消） |
| 编码处理 | ✓ 多编码 | △ UTF-8/UTF-16 | ✓ UTF-8/BOM/GBK 探测 + EOL 保持 |
| 依赖 | GTK3 + Scintilla | Qt + 自绘 + (可选 Hyperscan/TBB) | **仅 Qt5 Widgets** |
| 打包 | 发行版包 | AppImage / 发行版包 | AppImage + deb + rpm |
| 许可证 | GPL-2+ | GPL-2+ | GPL-3 |

## 从两者借鉴的设计（已注明来源）

- **klogg**：行尾偏移索引 + 按需取行（LogView）；绘制时匹配高亮（词级高亮/组着色只算可视行）；
  keep-results 独立结果集（过滤视图）；假行尾 fakeFinalLF；9 色标签槽位；ViewInterface 双数据源。
- **Geany/Notepad++**：编辑器交互习惯（快捷键、非模态查找面板、书签键位）；
  Scintilla/lexilla 源码可供后续语法高亮离线移植。

## 相对两者的独有能力

1. **会话树累积 + 过期自动重跑**：geany 覆盖、klogg 分 Tab 冻结；本项目同面板累积且可按内容找回重跑。
2. **捕获组按组着色**：多字段正则（如 `(\d{2}:\d{2}:\d{2}).*\[(\w+)\]`）各字段不同颜色，三处同步
   （编辑器/大文件视图/结果面板）。
3. **过滤结果可编辑、可链式再过滤**：klogg 的 ClippedView 只读；本项目的过滤页是完整编辑器标签。
4. **编辑与过滤同体**：klogg 只能看、geany 过滤弱；本项目一个窗口内完成"看→过滤→改→再过滤"。

## 相对两者的已知短板（诚实清单）

- 无 tail -f / 实时增量（klogg 强项，路线图 M5，方案已设计：假行尾+头尾 hash+增量搜索）
- 搜索单线程、无 Hyperscan（GB 级全文正则慢于 klogg；可取消、有进度）
- 无语法高亮 / 分屏 / 多光标 / 布尔查询 / 密度总览条
- 大文件视图只读（编辑需导出过滤页；klogg 同样只读，geany 大文件直接不可用）
