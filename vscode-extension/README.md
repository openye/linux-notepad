# NPAD Search (VS Code 插件)

把 [Linux Notepad](https://github.com/openye/linux-notepad) 的搜索体验带进 VS Code：

## 功能

- **会话累积搜索**：每次搜索成为一个可折叠会话节点（活动栏 NPAD Search 侧栏），
  永不互相覆盖；支持重跑、按正则再过滤、删除、一键清除
- **三种范围**：当前文档（`Ctrl+Alt+F`）/ 所有打开文档（`Ctrl+Alt+Shift+F`）/ 工作区
- **捕获组按组着色**：正则捕获组 1..N 自动用 9 色区分（主题色 `npadSearch.group1..9` 可在
  `workbench.colorCustomizations` 自定义）；无捕获组整行黄色
- **选中词即时高亮**：选中单词，全部相同词淡蓝高亮（可关：`npadSearch.highlightSelection`）
- **词级持久高亮 + 选色**：右键「NPAD: 高亮选中词(可选颜色)」
- **过滤视图**：会话右键「过滤结果到新文档」——匹配行导出为可编辑文档，
  每行自带链接 Ctrl+点击跳回源文件对应行（多源会话每行记住各自来源）
- **会话持久化**：随工作区保存，重启 VS Code 自动恢复

## 安装

从 [Releases](https://github.com/openye/linux-notepad/releases) 下载 `npad-search-*.vsix`：

```bash
code --install-extension npad-search-0.1.0.vsix
```

## 本地构建

```bash
npm install --registry=https://registry.npmmirror.com
npm run compile
npm run package   # 产出 .vsix
```

## 说明

- 正则使用 JS 引擎（非 PCRE），与独立版略有差异；不支持多行正则
- 大文件（>50MB）建议继续使用独立版 AppImage（VS Code 内核限制）

License: GPL-3.0-only
