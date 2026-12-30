# Linux Notepad

**A Notepad++-like text editor & log filter for Linux, built with Qt 5.**

Born from a simple wish: get the Notepad++ editing + log-filtering experience on
Linux. It combines the strengths of [klogg](https://github.com/klogg-org/klogg)
(blazing large-file filtering) and [Geany](https://www.geany.org/) (a real
editable editor), while fixing the pain points of both:

| Pain point | Linux Notepad |
|---|---|
| Geany: each regex filter **overwrites** the previous results | Search results **accumulate as sessions** in a tree — never overwritten, individually removable/re-runnable |
| Geany: no marking/highlighting | Full-line match highlight, gutter marks, bookmarks, **per-capture-group colors**, word highlights in **custom colors** |
| klogg: documents are **read-only** | Fully editable: find/replace (regex, `\1..\9` groups), undo, multi-tab |
| klogg: no blank document | `Ctrl+N` anytime |
| Both: filtered output is second-class | **Filter view**: matched lines become a new *editable* tab you can re-filter (pipeline-style), double-click maps back to the source line |

> 中文说明见下方[中文文档](#中文说明)。

## Screenshots

Search sessions accumulate (never overwritten), matches highlighted, bookmarks in the gutter:

![sessions accumulate](docs/screenshots/sessions-accumulate.png)

200 MB / 3M-line log in the memory-mapped `LogView` (~120 MB RSS), search + jump:

![big file logview](docs/screenshots/bigfile-logview.png)

## Quick start

### Run (x86_64 Linux)

Download from [Releases](../../releases) — three formats, all self-contained
(bundled Qt 5.15 + ICU; only a standard X11/wxcb desktop needed):

```bash
# AppImage (any distro, no install)
chmod +x linux-notepad-0.1.0-x86_64.AppImage
./linux-notepad-0.1.0-x86_64.AppImage yourfile.log
./linux-notepad-0.1.0-x86_64.AppImage --logview huge.log   # force big-file view

# Debian/Ubuntu
sudo dpkg -i linux-notepad_0.1.0_amd64.deb      # or: sudo apt install ./...
linux-notepad yourfile.log

# Fedora/RHEL (built in a Fedora 40 container)
sudo rpm -i linux-notepad-0.1.0-1.x86_64.rpm
linux-notepad yourfile.log
```

Packages install to `/opt/linux-notepad` with a `/usr/bin/linux-notepad`
launcher, desktop entry and icon. Build your own: `scripts/make-appimage.sh`,
`scripts/make-deb.sh`, `scripts/make-rpm.sh` (needs docker for rpm).

### Build from source

```bash
# deps: Qt5 Widgets (apt install qtbase5-dev) or a Qt 5.15 install
./build.sh
./build/linux-notepad
# regression tests (24 assertions, offscreen):
QT_QPA_PLATFORM=offscreen ./build/tst_jump samples/demo.log
# package AppImage (needs appimagetool):
./scripts/make-appimage.sh
```

## Features

- **Editor**: multi-tab, blank docs, undo, find/replace with regex + capture-group
  replacement (`\1..\9`, `\n` `\t`), encoding detection (UTF-8/GBK/BOM), EOL
  preservation (LF/CRLF/CR), line numbers, current-line highlight, NoWrap + horizontal scroll
- **Search sessions**: every explicit search becomes a persistent node in the
  results tree (`[time] pattern → N matches / M lines`); double-click any result to
  jump (vertical + horizontal scroll to the exact fragment); right-click a session
  to re-filter it with another regex, re-run it, or delete it
- **Search scope**: 当前文件 / 全部打开的文件 — multi-file sessions merge all
  matches into one tree (positions prefixed with filenames), F3 continues across
  files in tab order, and filter views remember each row's source document
- **Highlighting**: match lines (yellow), per-capture-group colors (9-color cycle),
  select-a-word → all occurrences highlighted instantly (Notepad++ style),
  persistent word highlights in preset (Alt+1..9) or **custom colors** (Ctrl+M) —
  implemented as *paint-time matching* (klogg QuickHighlighter style), so they
  survive edits automatically and cost nothing on huge files
- **Bookmarks**: Ctrl+F2 toggle, F2 / Shift+F2 navigate, red triangles in the gutter
- **Position keeping**: markers shift with edits (`contentsChange` → offset shift);
  stale sessions auto-rerun on click and re-locate by content
- **Filter view** (Ctrl+Shift+F): matched lines → new editable tab, chainable
  re-filtering, double-click maps back to source
- **Big files** (>64 MB): `LogView` — mmap + line-end offset index, paint-time
  matching, cancellable progress search, gutter-click bookmarks; ~120 MB RSS for
  a 200 MB file (vs 500 MB+ loading into an editor)
- **History**: search/replace history dropdown (dedup, newest-first, persisted via
  QSettings), open-by-path dialog with history (Ctrl+Shift+O, klogg-style)
- **Session restore**: exit remembers open files (both view types), cursor
  positions and active tab; next launch reopens them automatically

### Keyboard map (Notepad++ aligned)

| Action | Shortcut |
|---|---|
| New / Open / Save / Close tab | Ctrl+N / O / S / W |
| Open by path (history) | Ctrl+Shift+O |
| Find/Replace panel (modeless) | Ctrl+F |
| Find next / previous | F3 / Shift+F3 (wrap-around) |
| Go to line | Ctrl+G |
| Search & keep session | Enter in panel / Alt+F7 |
| Filter view (editable result tab) | Ctrl+Shift+F |
| Custom-color word highlight | Ctrl+M (or right-click) |
| Font zoom in/out / reset | Ctrl+wheel / Ctrl+0 |
| Word highlight presets | Alt+1..9 |
| Bookmark toggle / next / prev | Ctrl+F2 / F2 / Shift+F2 |
| Panel options: regex / case / word / back | Alt+X / C / W / B |

## How it compares (Geany / klogg / Linux Notepad)

Full matrix: [docs/COMPARISON.md](docs/COMPARISON.md). Summary:

| Capability | Geany | klogg | Linux Notepad |
|---|---|---|---|
| Editable docs / blank doc | ✓ | ✗ read-only | ✓ |
| GB-size logs | ✗ freezes | ✓ mmap+index | ✓ mmap+index |
| Search results kept across searches | ✗ overwritten | △ per-query tabs | ✓ accumulating session tree + rerun/re-filter |
| Per-capture-group colors | ✗ | ✗ | ✓ |
| Filter output re-usable | ✗ | read-only view | ✓ editable chainable tab |
| Highlights survive edits | ✗ | ✓ | ✓ + custom colors |
| tail -f / syntax highlight / split | ✗/✓/✓ | ✓/✗/✗ | roadmap |

## Architecture

```
src/editor/TextEditor   QPlainTextEdit subclass: gutter (line numbers, bookmarks,
                        hit dots), paint-time word/group highlighting, filter-view mapping
src/editor/LogView      QAbstractScrollArea: mmap + line-offset index + paint-time matching
src/search/             FindDialog (modeless, history combos), MatchRec types
src/ui/MainWindow       tabs, session tree (accumulating results), doc dispatch layer
tests/tst_jump          offscreen regression suite
docs/DESIGN.md          design notes incl. klogg 24.11 architecture analysis
docs/COMPARISON.md      feature matrix vs Geany & klogg
scripts/make-{appimage,deb,rpm}.sh   packaging (rpm via fedora container)
```

TextEditor and LogView share one dispatch interface (`docName/docSetHits/...`),
so search, results tree, filter export and jump work identically on both —
the same `ViewInterface` idea klogg uses. See [docs/DESIGN.md](docs/DESIGN.md)
for what was borrowed from klogg (Roaring-style hit vectors, fakeFinalLF,
paint-time matching, session caching) and the roadmap.

## Roadmap

- [x] M1 editor + sessions + bookmarks
- [x] M2 keep-results, per-group colors, session re-filter, color labels
- [x] M3 marker position keeping across edits + stale session auto-rerun
- [x] M4 big-file LogView (mmap + index)
- [x] word highlights with custom colors, search history
- [ ] tail -f live filtering (incremental index + head/tail hash, klogg-style)
- [ ] syntax highlighting (lexilla tables, sources vendored in Geany)
- [ ] split view, multi-caret, column editor
- [ ] find-in-files (directory, parallel workers)
- [ ] LogView word highlights & session persistence

## 中文说明

本项目目标：**在 Linux 上获得 Notepad++ 式的编辑 + 日志过滤体验**。
参考 klogg 与 Geany 的架构（源码分析见 [docs/DESIGN.md](docs/DESIGN.md)），
并针对两者痛点做了改进：搜索结果按会话累积不覆盖、捕获组按组着色、选中词
自定义颜色全局高亮、过滤结果生成可编辑标签页（可二次过滤成管道、双击映射
跳回原文）、>64MB 日志走 mmap 大文件视图（200MB 文件内存 ~120MB）。

发布产物为自包含 AppImage（内嵌 Qt 5.15 + ICU），任意 x86_64 Linux 桌面可直接运行。

## License

GPL-3.0-only. Design inspired by [klogg](https://github.com/klogg-org/klogg)
(GPL-2+) and [Geany](https://www.geany.org/) (GPL-2+); no code copied —
architecture analyzed from their sources.
