import * as vscode from 'vscode';
import * as fs from 'fs';
import * as path from 'path';

// ---------- 模型 ----------

interface GroupRange { c: number; l: number; }
interface SessionMatch {
  uri: string;
  line: number;          // 0-based
  col: number;
  len: number;
  preview: string;
  groups: GroupRange[];  // 捕获组 1..N
}
interface Session {
  id: string;
  pattern: string;
  regex: boolean;
  caseSensitive: boolean;
  wholeWord: boolean;
  scope: 'current' | 'open' | 'workspace';
  time: string;
  matches: SessionMatch[];
  truncated: boolean;
}

type Node = { kind: 'root' } | { kind: 'session'; s: Session } | { kind: 'match'; s: Session; m: SessionMatch };

const GROUP_COLORS = 9;
const PREVIEW_LEN = 2000;

// ---------- 状态 ----------

let ctx: vscode.ExtensionContext;
let sessions: Session[] = [];
let tree: SessionTree;
const groupTypes: vscode.TextEditorDecorationType[] = [];
let selectionType: vscode.TextEditorDecorationType;
const wordTypes = new Map<string, vscode.TextEditorDecorationType>();
const filterMaps = new Map<string, { uri: string; line: number; col: number; len: number }[]>();

export function activate(context: vscode.ExtensionContext): void {
  ctx = context;

  for (let i = 0; i < GROUP_COLORS; i++) {
    groupTypes.push(vscode.window.createTextEditorDecorationType({
      backgroundColor: new vscode.ThemeColor(`npadSearch.group${i + 1}`),
      overviewRulerColor: new vscode.ThemeColor(`npadSearch.group${i + 1}`),
      overviewRulerLane: vscode.OverviewRulerLane.Center,
    }));
  }
  selectionType = vscode.window.createTextEditorDecorationType({
    backgroundColor: new vscode.ThemeColor('npadSearch.selection'),
    border: '1px solid',
    borderColor: new vscode.ThemeColor('npadSearch.selection'),
    borderRadius: '2px',
  });

  sessions = context.workspaceState.get<Session[]>('sessions', []);
  tree = new SessionTree(sessions);
  context.subscriptions.push(vscode.window.registerTreeDataProvider('npadSearch.sessions', tree));
  context.subscriptions.push(
    vscode.languages.registerDocumentLinkProvider({ scheme: 'untitled' }, new FilterLinks()),
  );

  // eslint-disable-next-line @typescript-eslint/no-explicit-any
  const reg = (name: string, fn: (...a: any[]) => unknown) =>
    context.subscriptions.push(vscode.commands.registerCommand(name, fn));

  reg('npad.searchCurrent', () => { void guard(() => runSearch('current')); return undefined; });
  reg('npad.searchOpenDocs', () => { void guard(() => runSearch('open')); return undefined; });
  reg('npad.searchWorkspace', () => { void guard(() => runSearch('workspace')); return undefined; });
  reg('npad.clearSessions', () => { clearSessions(); return undefined; });
  reg('npad.rerunSession', (n?: Node) => { withSession(n, rerun); return undefined; });
  reg('npad.refilterSession', (n?: Node) => { withSession(n, refilter); return undefined; });
  reg('npad.deleteSession', (n?: Node) => { withSession(n, deleteSession); return undefined; });
  reg('npad.filterToDocument', (n?: Node) => { withSession(n, (s) => { void filterToDocument(s); }); return undefined; });
  reg('npad.exportSession', (n?: Node) => { withSession(n, (s) => { void exportSession(s); }); return undefined; });
  reg('npad.highlightWordSelection', () => { void highlightWordSelection(); return undefined; });
  reg('npad.clearWordHighlights', () => { clearWordHighlights(); return undefined; });
  reg('npad.jumpToSource', (uriStr: string, line: number, col?: number, len?: number) => { void jumpToSource(uriStr, line, col, len); return undefined; });
  reg('npad.clearSearchHistory', () => { clearHistory(); return undefined; });
  reg('npad.enableWheelZoom', () => {
    void vscode.workspace.getConfiguration('editor').update('mouseWheelZoom', true, vscode.ConfigurationTarget.Global);
    vscode.window.setStatusBarMessage('NPAD: 已启用 Ctrl+滚轮缩放字号', 3000);
    return undefined;
  });

  // 引导启用原生 Ctrl+滚轮缩放（一次性提示）
  if (!vscode.workspace.getConfiguration('editor').get('mouseWheelZoom', false)
      && !ctx.globalState.get('wheelZoomAsked', false)) {
    void ctx.globalState.update('wheelZoomAsked', true);
    void vscode.window.showInformationMessage(
      'NPAD: 是否启用 Ctrl+滚轮 缩放编辑器字号？', '启用').then((r) => {
        if (r === '启用') {
          void vscode.workspace.getConfiguration('editor').update('mouseWheelZoom', true, vscode.ConfigurationTarget.Global);
        }
      });
  }

  let selTimer: ReturnType<typeof setTimeout> | undefined;
  context.subscriptions.push(
    vscode.window.onDidChangeTextEditorSelection(() => {
      if (selTimer) { clearTimeout(selTimer); }
      selTimer = setTimeout(() => { updateSelectionHighlight(); applyWordHighlights(); }, 120);
    }),
    vscode.window.onDidChangeActiveTextEditor(() => { redrawDecorations(); updateSelectionHighlight(); applyWordHighlights(); }),
  );
  redrawDecorations();
}

export function deactivate(): void {
  for (const t of groupTypes) { t.dispose(); }
  selectionType.dispose();
}

// ---------- 搜索 ----------

// 命令兜底：任何异常都以 NPAD 前缀报出，便于定位归属
async function guard(fn: () => Promise<unknown>): Promise<void> {
  try { await fn(); }
  catch (e) {
    const msg = e instanceof Error ? `${e.name}: ${e.message}` : String(e);
    void vscode.window.showErrorMessage(`NPAD 搜索异常: ${msg}`);
  }
}

function buildRegex(pattern: string, regex: boolean, cs: boolean, ww: boolean): RegExp | undefined {
  let src = regex ? pattern : pattern.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  if (ww) { src = `\\b(?:${src})\\b`; }
  // 刻意不使用 d(hasIndices) 标志：个别 VS Code 运行时会拒绝它。
  // 捕获组区间由 collect() 回查计算，兼容性最好。
  try { return new RegExp(src, 'g' + (cs ? '' : 'i')); } catch { return undefined; }
}

/** 无 d 标志时回查捕获组位置：从整匹配起点开始定位第 g 组文本 */
function groupRangeAt(line: string, matchStart: number, groupText: string | undefined,
                      cs: boolean): GroupRange | undefined {
  if (!groupText) { return undefined; }
  if (cs) {
    const at = line.indexOf(groupText, matchStart);
    return at >= 0 ? { c: at, l: groupText.length } : undefined;
  }
  const lower = line.toLowerCase();
  const at = lower.indexOf(groupText.toLowerCase(), matchStart);
  return at >= 0 ? { c: at, l: groupText.length } : undefined;
}

async function askFlags(regex: boolean, cs: boolean, ww: boolean): Promise<[boolean, boolean, boolean] | undefined> {
  const pick = await vscode.window.showQuickPick(
    [
      { label: '$(regex) 正则表达式', description: 'r', picked: regex },
      { label: '$(case-sensitive) 区分大小写', description: 'c', picked: cs },
      { label: '$(whole-word) 全词匹配', description: 'w', picked: ww },
    ],
    { canPickMany: true, title: '搜索选项（勾选后回车）' },
  );
  if (pick === undefined) { return undefined; }
  const on = (d: string) => pick.some((x) => x.description === d);
  return [on('r'), on('c'), on('w')];
}

function collect(doc: vscode.TextDocument, re: RegExp, out: SessionMatch[], max: number): boolean {
  const cs = !re.flags.includes('i');
  const lines = doc.getText().split('\n');
  for (let ln = 0; ln < lines.length; ln++) {
    const line = lines[ln];
    re.lastIndex = 0;
    let m: RegExpExecArray | null;
    while ((m = re.exec(line)) !== null) {
      if (m[0].length === 0) { re.lastIndex++; continue; }
      const groups: GroupRange[] = [];
      for (let g = 1; g < m.length; g++) {
        const gr = groupRangeAt(line, m.index, m[g], cs);
        if (gr) { groups.push(gr); }
      }
      out.push({ uri: doc.uri.toString(), line: ln, col: m.index, len: m[0].length,
        preview: line.slice(0, PREVIEW_LEN), groups });
      if (out.length >= max) { return true; }
    }
  }
  return false;
}

// ---- 搜索历史（下拉可复用，可一键清除） ----

function getHistory(): string[] {
  return ctx.workspaceState.get<string[]>('patternHistory', []);
}

function pushHistory(pattern: string): void {
  const h = getHistory().filter((x) => x !== pattern);
  h.unshift(pattern);
  void ctx.workspaceState.update('patternHistory', h.slice(0, 20));
}

function clearHistory(): void {
  void ctx.workspaceState.update('patternHistory', []);
  vscode.window.setStatusBarMessage('NPAD: 已清除搜索历史', 3000);
}

async function askPattern(scopeTitle: string, prefill: string): Promise<string | undefined> {
  const box = vscode.window.createQuickPick();
  box.title = scopeTitle;
  box.placeholder = '输入新搜索（回车），或从历史中选择';
  box.value = prefill;
  const hist = getHistory();
  box.items = hist.map((p) => ({ label: `$(history) ${p}`, description: '' }));
  const picked = await new Promise<{ value: string } | undefined>((resolve) => {
    box.onDidAccept(() => {
      const selItem = box.selectedItems[0];
      resolve({ value: selItem ? selItem.label.replace('$(history) ', '') : box.value });
      box.hide();
    });
    box.onDidHide(() => resolve(undefined));
    box.show();
  });
  box.dispose();
  return picked?.value || undefined;
}

async function runSearch(scope: Session['scope']): Promise<void> {
  const cfg = vscode.workspace.getConfiguration('npadSearch');
  const editor = vscode.window.activeTextEditor;
  const sel = editor ? editor.document.getText(editor.selection) : '';
  const scopeTitle = scope === 'current' ? '在当前文档搜索' : scope === 'open' ? '在所有打开文档搜索' : '在工作区搜索';
  const pattern = await askPattern(scopeTitle,
    sel.length > 0 && sel.length < 120 && !sel.includes('\n') ? sel : '');
  if (!pattern) { return; }
  pushHistory(pattern);
  const flags = await askFlags(cfg.get('regex', false), cfg.get('caseSensitive', false), cfg.get('wholeWord', false));
  if (!flags) { return; }
  const [regex, cs, ww] = flags;
  void cfg.update('regex', regex, vscode.ConfigurationTarget.Workspace);
  const re = buildRegex(pattern, regex, cs, ww);
  if (!re) { void vscode.window.showErrorMessage(`NPAD: 正则无效: ${pattern}`); return; }

  const max = cfg.get('maxResults', 20000);
  const matches: SessionMatch[] = [];
  let truncated = false;

  if (scope === 'current') {
    if (!editor) { return; }
    truncated = collect(editor.document, re, matches, max);
  } else if (scope === 'open') {
    for (const d of vscode.workspace.textDocuments) {
      if (collect(d, re, matches, max)) { truncated = true; break; }
    }
  } else {
    const files = await vscode.workspace.findFiles('**/*',
      '**/{node_modules,.git,dist,build,out,third_party}/**', 5000);
    const maxMB = cfg.get('workspaceMaxFileMB', 20);
    for (const f of files) {
      if (matches.length >= max) { truncated = true; break; }
      try {
        const st = fs.statSync(f.fsPath);
        if (st.size > maxMB * 1024 * 1024) { continue; }
        const buf = fs.readFileSync(f.fsPath);
        if (buf.includes(0)) { continue; }   // 粗略跳过二进制
        const doc = await vscode.workspace.openTextDocument(f);
        if (collect(doc, re, matches, max)) { truncated = true; break; }
      } catch { /* 跳过不可读 */ }
    }
  }

  sessions.unshift({
    id: `${Date.now()}`, pattern, regex, caseSensitive: cs, wholeWord: ww, scope,
    time: new Date().toLocaleTimeString(), matches, truncated,
  });
  persist();
  tree.refresh();
  redrawDecorations();
  const scopeTxt = scope === 'current' ? '当前文档' : scope === 'open' ? '所有打开文档' : '工作区';
  vscode.window.setStatusBarMessage(
    `NPAD: ${scopeTxt} 共 ${matches.length}${truncated ? '+' : ''} 处匹配（会话累积，不覆盖）`, 5000);
}

// ---------- 会话操作 ----------

function withSession(n: Node | undefined, fn: (s: Session) => void): void {
  if (n && n.kind === 'session') { fn(n.s); }
}

async function rerun(s: Session): Promise<void> {
  const re = buildRegex(s.pattern, s.regex, s.caseSensitive, s.wholeWord);
  if (!re) { return; }
  const uris = [...new Set(s.matches.map((m) => m.uri))];
  const fresh: SessionMatch[] = [];
  for (const u of uris) {
    const doc = await openDoc(u);
    if (doc) { collect(doc, re, fresh, 20000); }
  }
  s.matches = fresh;
  s.time = new Date().toLocaleTimeString();
  persist(); tree.refresh(); redrawDecorations();
}

async function openDoc(uriStr: string): Promise<vscode.TextDocument | undefined> {
  try { return await vscode.workspace.openTextDocument(vscode.Uri.parse(uriStr)); }
  catch { return undefined; }
}

async function refilter(s: Session): Promise<void> {
  const pat = await vscode.window.showInputBox({ title: '再过滤本会话（仅保留匹配行）', prompt: '正则或文本' });
  if (!pat) { return; }
  const re = buildRegex(pat, true, false, false);
  if (!re) { return; }
  s.matches = s.matches.filter((m) => { re.lastIndex = 0; return re.test(m.preview); });
  persist(); tree.refresh(); redrawDecorations();
}

function deleteSession(s: Session): void {
  // 原地修改：SessionTree 持有同一数组引用，重新赋值会导致树不更新
  const idx = sessions.findIndex((x) => x.id === s.id);
  if (idx >= 0) { sessions.splice(idx, 1); }
  persist(); tree.refresh(); redrawDecorations();
}

function clearSessions(): void {
  if (sessions.length === 0) { return; }
  void vscode.window.showWarningMessage(`清除全部 ${sessions.length} 个搜索会话？`, '清除').then((r) => {
    if (r === '清除') { sessions.length = 0; persist(); tree.refresh(); redrawDecorations(); }
  });
}

// ---- 导出结果到文件（log / csv，不截断） ----

async function exportSession(s: Session): Promise<void> {
  const ws = vscode.workspace.workspaceFolders?.[0];
  const safe = s.pattern.replace(/[^\w.-]+/g, '_').slice(0, 40) || 'search';
  const target = await vscode.window.showSaveDialog({
    title: `导出「${s.pattern}」的 ${s.matches.length} 条结果`,
    defaultUri: (ws ? ws.uri : vscode.Uri.file(require('os').homedir()))
      .with({ path: `${ws ? '' : 'npad-'}${safe}-${Date.now()}` }),
    filters: { '日志文本 (*.log)': ['log', 'txt'], 'CSV (*.csv)': ['csv'] },
  });
  if (!target) { return; }
  const isCsv = target.fsPath.toLowerCase().endsWith('.csv');
  const esc = (x: string) => `"${x.replace(/"/g, '""')}"`;
  const lines: string[] = isCsv
    ? ['file,line,col,length,preview']
    : [`# NPAD export  pattern=${s.pattern}  matches=${s.matches.length}  ${new Date().toISOString()}`];
  for (const m of s.matches) {
    const file = vscode.Uri.parse(m.uri).fsPath;
    if (isCsv) {
      lines.push([esc(path.basename(file)), m.line + 1, m.col + 1, m.len, esc(m.preview)].join(','));
    } else {
      lines.push(`${path.basename(file)}:${m.line + 1}:${m.col + 1}  ${m.preview}`);
    }
  }
  try {
    fs.writeFileSync(target.fsPath, lines.join('\n') + '\n', 'utf8');
    const open = '打开';
    void vscode.window.showInformationMessage(
      `NPAD: 已导出 ${s.matches.length} 条到 ${path.basename(target.fsPath)}`, open).then((r) => {
        if (r === open) {
          void vscode.workspace.openTextDocument(target).then((d) =>
            vscode.window.showTextDocument(d, vscode.ViewColumn.One));
        }
      });
  } catch (e) {
    void vscode.window.showErrorMessage(`NPAD: 导出失败 ${e instanceof Error ? e.message : e}`);
  }
}

function persist(): void {
  void ctx.workspaceState.update('sessions',
    sessions.slice(0, 50).map((s) => ({ ...s, matches: s.matches.slice(0, 5000) })));
}

// ---------- 过滤文档（多源映射 + 跳回） ----------

async function filterToDocument(s: Session): Promise<void> {
  const lines: string[] = [];
  const map: { uri: string; line: number; col: number; len: number }[] = [];
  let lastUri = '', lastLine = -1;
  for (const m of s.matches) {
    if (m.uri === lastUri && m.line === lastLine) { continue; }
    lastUri = m.uri; lastLine = m.line;
    const name = path.basename(vscode.Uri.parse(m.uri).fsPath);
    lines.push(`${name}:${m.line + 1}  ${m.preview}`);
    map.push({ uri: m.uri, line: m.line, col: m.col, len: m.len });
  }
  const doc = await vscode.workspace.openTextDocument({ language: 'log', content: lines.join('\n') });
  filterMaps.set(doc.uri.toString(), map);
  const ed = await vscode.window.showTextDocument(doc, vscode.ViewColumn.Beside);
  // 长行自动换行：wordWrap 是配置项而非编辑器选项，用切换命令（已是 on 则跳过）
  const wrapNow = vscode.workspace.getConfiguration('editor', ed.document.uri).get<string>('wordWrap', 'off');
  if (wrapNow !== 'on') {
    await vscode.commands.executeCommand('editor.action.toggleWordWrap');
  }
  void vscode.window.setStatusBarMessage('NPAD: 点击每行链接可跳回原文（Ctrl+点击）', 6000);
}

class FilterLinks implements vscode.DocumentLinkProvider {
  provideDocumentLinks(doc: vscode.TextDocument): vscode.DocumentLink[] {
    const map = filterMaps.get(doc.uri.toString());
    if (!map) { return []; }
    const links: vscode.DocumentLink[] = [];
    for (let i = 0; i < map.length && i < doc.lineCount; i++) {
      const arg = encodeURIComponent(JSON.stringify([map[i].uri, map[i].line, map[i].col, map[i].len]));
      links.push(new vscode.DocumentLink(new vscode.Range(i, 0, i, doc.lineAt(i).text.length),
        vscode.Uri.parse(`command:npad.jumpToSource?${arg}`)));
    }
    return links;
  }
}

let jumpFlashStrong: vscode.TextEditorDecorationType | undefined;
let jumpFlashWeak: vscode.TextEditorDecorationType | undefined;
let jumpSuppressUntil = 0;
let jumpPulseTimer: ReturnType<typeof setInterval> | undefined;
let jumpClearTimer: ReturnType<typeof setTimeout> | undefined;

function ensureFlashTypes(): void {
  if (jumpFlashStrong) { return; }
  jumpFlashStrong = vscode.window.createTextEditorDecorationType({
    isWholeLine: true,
    backgroundColor: new vscode.ThemeColor('npadSearch.group3'),
  });
  jumpFlashWeak = vscode.window.createTextEditorDecorationType({
    isWholeLine: true,
    backgroundColor: new vscode.ThemeColor('npadSearch.group6'),
  });
}

/** 整行闪烁脉冲：强弱交替 4 轮后淡出清除 */
function flashLine(editor: vscode.TextEditor, range: vscode.Range): void {
  ensureFlashTypes();
  if (jumpPulseTimer) { clearInterval(jumpPulseTimer); }
  if (jumpClearTimer) { clearTimeout(jumpClearTimer); }
  let toggle = 0;
  editor.setDecorations(jumpFlashStrong!, [range]);
  editor.setDecorations(jumpFlashWeak!, []);
  jumpPulseTimer = setInterval(() => {
    toggle++;
    if (toggle % 2 === 0) {
      editor.setDecorations(jumpFlashStrong!, [range]);
      editor.setDecorations(jumpFlashWeak!, []);
    } else {
      editor.setDecorations(jumpFlashStrong!, []);
      editor.setDecorations(jumpFlashWeak!, [range]);
    }
    if (toggle >= 8) {
      if (jumpPulseTimer) { clearInterval(jumpPulseTimer); jumpPulseTimer = undefined; }
      jumpClearTimer = setTimeout(() => {
        editor.setDecorations(jumpFlashStrong!, []);
        editor.setDecorations(jumpFlashWeak!, []);
      }, 700);
    }
  }, 260);
}

async function jumpToSource(uriStr: string, line: number, col?: number, len?: number): Promise<void> {
  const doc = await openDoc(uriStr);
  if (!doc) { void vscode.window.showWarningMessage('源文档已不可访问'); return; }
  const editor = await vscode.window.showTextDocument(doc, vscode.ViewColumn.One);
  const start = new vscode.Position(line, Math.max(0, col ?? 0));
  const end = new vscode.Position(line, Math.max(0, (col ?? 0) + (len ?? 0)));
  // 短时抑制"选中词全亮"，否则目标选区会被满屏同词淹没
  jumpSuppressUntil = Date.now() + 2000;
  for (const ed of vscode.window.visibleTextEditors) { ed.setDecorations(selectionType, []); }
  // 有匹配长度时选中匹配片段，否则仅定位行
  editor.selection = len ? new vscode.Selection(start, end) : new vscode.Selection(start, start);
  const range = new vscode.Range(start, end);
  // 整行闪烁脉冲（强弱交替 4 轮后淡出），大文件上比原生选区更易辨认
  flashLine(editor, new vscode.Range(line, 0, line, 0));
  // 大文件布局未完成时单次 reveal 会失败：立即 + 延迟双滚动
  editor.revealRange(range, vscode.TextEditorRevealType.InCenter);
  setTimeout(() => { editor.revealRange(range, vscode.TextEditorRevealType.InCenter); }, 120);
  setTimeout(() => { editor.revealRange(range, vscode.TextEditorRevealType.InCenterIfOutsideViewport); }, 400);
}

// ---------- 装饰 ----------

function redrawDecorations(): void {
  const editor = vscode.window.activeTextEditor;
  if (!editor) { return; }
  const uri = editor.document.uri.toString();
  const byGroup = new Map<number, vscode.Range[]>();
  const push = (g: number, r: vscode.Range) => {
    const arr = byGroup.get(g) ?? [];
    arr.push(r);
    byGroup.set(g, arr);
  };
  for (const s of sessions) {
    for (const m of s.matches) {
      if (m.uri !== uri) { continue; }
      if (m.groups.length > 0) {
        m.groups.forEach((gr, g) => push(g % GROUP_COLORS,
          new vscode.Range(m.line, gr.c, m.line, gr.c + gr.l)));
      } else {
        push(2, new vscode.Range(m.line, 0, m.line, 0));   // 无捕获组：整行黄色
      }
    }
  }
  for (let i = 0; i < GROUP_COLORS; i++) {
    editor.setDecorations(groupTypes[i], byGroup.get(i) ?? []);
  }
}

function scanRanges(ed: vscode.TextEditor, word: string, max: number): vscode.Range[] {
  const ranges: vscode.Range[] = [];
  const re = new RegExp(word.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'), 'g');
  const text = ed.document.getText();
  let m: RegExpExecArray | null;
  let count = 0;
  while ((m = re.exec(text)) !== null && count++ < max) {
    if (m[0].length === 0) { re.lastIndex++; continue; }
    ranges.push(new vscode.Range(ed.document.positionAt(m.index),
      ed.document.positionAt(m.index + m[0].length)));
  }
  return ranges;
}

function updateSelectionHighlight(): void {
  for (const ed of vscode.window.visibleTextEditors) { ed.setDecorations(selectionType, []); }
  // 跳转后 2 秒内不做"选中词全亮"：跳转自身会设置选区，此时全亮会淹没目标
  if (Date.now() < jumpSuppressUntil) { return; }
  if (!vscode.workspace.getConfiguration('npadSearch').get('highlightSelection', true)) { return; }
  const ed = vscode.window.activeTextEditor;
  if (!ed || ed.selection.isEmpty) { return; }
  const word = ed.document.getText(ed.selection);
  if (!word || word.length > 120 || word.includes('\n')) { return; }
  ed.setDecorations(selectionType, scanRanges(ed, word, 5000));
}

async function highlightWordSelection(): Promise<void> {
  const ed = vscode.window.activeTextEditor;
  if (!ed || ed.selection.isEmpty) {
    void vscode.window.showInformationMessage('先选中要高亮的词');
    return;
  }
  const word = ed.document.getText(ed.selection).trim();
  if (!word || word.length > 120 || word.includes('\n')) { return; }
  const icons = ['red', 'orange', 'yellow', 'green', 'azure', 'blue', 'purple', 'pink', 'chrome'];
  const pick = await vscode.window.showQuickPick(
    Array.from({ length: GROUP_COLORS }, (_, i) => ({
      label: `$(${icons[i]}) 颜色 ${i + 1}`, id: i,
    })),
    { title: `高亮全部「${word}」— 选择颜色` },
  );
  if (!pick) { return; }
  wordTypes.get(word)?.dispose();
  wordTypes.set(word, vscode.window.createTextEditorDecorationType({
    backgroundColor: new vscode.ThemeColor(`npadSearch.group${pick.id + 1}`),
  }));
  applyWordHighlights();
  vscode.window.setStatusBarMessage(`NPAD: 已高亮全部「${word}」（右键菜单可清除）`, 4000);
}

function applyWordHighlights(): void {
  for (const ed of vscode.window.visibleTextEditors) {
    for (const [word, type] of wordTypes) {
      ed.setDecorations(type, scanRanges(ed, word, 5000));
    }
  }
}

function clearWordHighlights(): void {
  for (const t of wordTypes.values()) { t.dispose(); }
  wordTypes.clear();
}

// ---------- 树 ----------

class SessionTree implements vscode.TreeDataProvider<Node> {
  private emitter = new vscode.EventEmitter<Node | undefined>();
  readonly onDidChangeTreeData = this.emitter.event;
  constructor(private items: Session[]) {}
  refresh(): void { this.emitter.fire(undefined); }
  getTreeItem(n: Node): vscode.TreeItem {
    if (n.kind === 'root') {
      const t = new vscode.TreeItem(`NPAD 搜索会话（${this.items.length}）`, vscode.TreeItemCollapsibleState.Expanded);
      t.contextValue = 'root';
      return t;
    }
    if (n.kind === 'session') {
      const scope = n.s.scope === 'current' ? '' : n.s.scope === 'open' ? ' @全部打开' : ' @工作区';
      const t = new vscode.TreeItem(
        `[${n.s.time}] "${n.s.pattern}"${scope} → ${n.s.matches.length}${n.s.truncated ? '+' : ''} 处`,
        vscode.TreeItemCollapsibleState.Collapsed);
      t.contextValue = 'session';
      t.tooltip = `${n.s.regex ? '正则' : '文本'}${n.s.caseSensitive ? ' · 大小写' : ''}${n.s.wholeWord ? ' · 全词' : ''}（右键：重跑/再过滤/过滤到新文档/删除）`;
      return t;
    }
    const name = path.basename(vscode.Uri.parse(n.m.uri).fsPath);
    // 树节点单行是 VS Code 平台限制；标签取"以匹配点为中心"的窗口，
    // 完整内容看 tooltip 或"打开完整结果"
    const p = n.m.preview, c = n.m.col;
    const win = c > 60 ? `…${p.slice(c - 60, c + 140)}` : p.slice(0, 200);
    const t = new vscode.TreeItem(`${name}:${n.m.line + 1}  ${win}`);
    t.command = { command: 'npad.jumpToSource', title: 'jump', arguments: [n.m.uri, n.m.line, n.m.col, n.m.len] };
    t.tooltip = new vscode.MarkdownString(
      `**${name}:${n.m.line + 1}**\n\n\`${n.m.preview.replace(/`/g, "'")}\`\n\n点击跳回原文 · 会话右键「打开完整结果」看全文`);
    return t;
  }
  getChildren(n?: Node): Node[] {
    if (!n) { return this.items.length > 0 ? [{ kind: 'root' }] : []; }
    if (n.kind === 'root') { return this.items.map((s) => ({ kind: 'session', s })); }
    if (n.kind === 'session') { return n.s.matches.slice(0, 2000).map((m) => ({ kind: 'match', s: n.s, m })); }
    return [];
  }
}
