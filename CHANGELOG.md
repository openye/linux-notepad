# Changelog

## v0.1.5 — 2026-12-31

### Added
- **Ctrl+wheel font zoom** (6–32 pt) in both the editor and the big-file view,
  **Ctrl+0** to reset; LogView keeps the top line anchored while zooming;
  status bar shows the current size. Tab stops and line-number gutter scale too.

## v0.1.4 — 2026-12-31

### Changed
- **Find panel layout (Geany/Notepad++ style)**: the scope dropdown is replaced
  by an explicit "查找全部" button group —
  **[在当前文档中] [在所有打开的文档中] [保留结果为新页]**.
  Clicking triggers the search immediately and the chosen scope sticks
  (subsequent Enter / F3 / keep-results reuse it); the active scope button is
  visually highlighted.

## v0.1.3 — 2026-12-31

### Added
- **Results panel context menu**: right-click anywhere (including empty area)
  now offers 清除所有搜索结果（N 个会话）with a confirm dialog — previously
  sessions could only be deleted one at a time, and right-click on blank space
  did nothing
- **Search history clearing**: 搜索菜单 → 清除搜索历史（下拉记录）wipes the
  find/replace combo history including QSettings persistence

### Tests
- 43 assertions (clear-all sessions, dropdown history + persistence clearing)

## v0.1.2 — 2026-12-30

### Added
- **Search scope selector** in the find panel: 当前文件 / 全部打开的文件
  - multi-file sessions merge matches into one tree node, position column
    prefixed with `filename:line:col`
  - F3/Shift+F3 continue across files in tab order (wrap included)
  - filter views (Ctrl+Shift+F) support multi-source: each exported row
    remembers its own source document for double-click jump-back
- Regression suite grown to 39 assertions (scope merge, cross-file F3,
  per-run config isolation)

### Fixed
- `openLogView` did not dedupe: `--logview`/session restore could open the same
  file as multiple big-file tabs

## v0.1.1 — 2026-12-30

### Added
- **Session restore** (Notepad++/klogg style): on exit the app remembers open
  files (editor + big-file view), cursor positions and the active tab; next
  launch reopens everything automatically. Deleted files are skipped silently;
  big files reopen straight into LogView without prompting. Filter-view tabs
  (derived content) and unsaved blank buffers are not restored yet.
- `docs/COMPARISON.md`: Geany vs klogg vs Linux Notepad feature matrix
- DEB & RPM packaging scripts (self-contained Qt5 + ICU)

### Fixed
- deb: `/usr/bin/linux-notepad` launcher symlink was relative and resolved to
  a nonexistent path (v0.1.0 deb asset replaced)

## v0.1.0 — 2026-12-30

First release.

### Editor
- Multi-tab editing, blank documents, undo, modified markers
- Find/replace: regex (QRegularExpression/PCRE), capture-group replacement
  (`\1..\9`, `\n\t\r`), wrap-around F3, modeless panel
- Encoding detection (UTF-8 / UTF-8 BOM / GBK), EOL preservation (LF/CRLF/CR)
- Line numbers, current-line highlight, no-wrap horizontal scrolling

### Search results (the "never overwrite" model)
- Every explicit search accumulates as a session node in the results tree
- Per-match fragments color-coded by capture group (9-color cycle)
- Session context menu: re-filter by regex, re-run (refresh positions), delete
- Double-click / single-click jumps: tab switch, vertical centering, horizontal
  scroll to the exact fragment, active selection highlight

### Highlighting & marks
- Whole-line match highlight + gutter marks
- Bookmarks (Ctrl+F2, F2/Shift+F2, gutter click)
- Select-a-word → instant highlight of all occurrences (Notepad++ style)
- Persistent word highlights: 9 presets (Alt+1..9) or custom color (Ctrl+M),
  paint-time matching so they survive edits (klogg QuickHighlighter design)
- Marker position keeping across edits; stale sessions auto-rerun on click,
  re-located by content

### Big files
- `LogView`: mmap + line-end offset index, ~120 MB RSS for a 200 MB file
- Cancellable progress search, paint-time highlighting, gutter bookmarks
- `--logview` CLI flag; open-by-path dialog with history (Ctrl+Shift+O)

### History
- Search/replace history dropdowns, dedup + newest-first, persisted (QSettings)

### Quality
- 34-assertion offscreen regression suite (`tst_jump`)
- Packaging: AppImage + DEB + RPM scripts (self-contained Qt 5.15 + ICU)
- Docs: bilingual README, Geany/klogg comparison matrix (docs/COMPARISON.md)

### Known limitations
- LogView is read-only (export filter results to an editable tab to edit)
- Big-file search is single-threaded (no Hyperscan/multi-worker yet)
- No tail -f live mode, syntax highlighting, or split view yet
