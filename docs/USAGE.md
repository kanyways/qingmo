# 使用指南

> 适用版本：QingMo 0.1.0。构建方法见 [BUILDING.md](BUILDING.md)。

## 启动与打开文件

- 启动：`qingmo [文件...]`（从源码构建时二进制位于 `build/QingMo`，便携包内为 `qingmo-linux-x64/qingmo`）。
- 支持一次在命令行传入多个文件路径、拖入文件打开；`--` 之后的参数一律按文件路径处理。
- 单实例转发：已有 QingMo 窗口运行时，再次执行 `qingmo 文件.md` 会把路径转发给已有窗口并激活，本进程以 0 退出；`QINGMO_SINGLE_INSTANCE_KEY` 可隔离 socket 名称；`--smoke-test` / `--screenshot` 等特殊模式不参与转发。
- 文件树仅显示目录与 `.md` / `.txt` 文件，按自然顺序排序，记住展开的目录；关闭或切换到无文件标签页时会清除选中项。
- 支持最近打开与会话恢复（标签页、光标与滚动位置）。
- 编码识别与保真：UTF-8 / UTF-8 BOM / UTF-16 LE / UTF-16 BE / GB18030；换行符保真 LF / CRLF / CR，混合换行时提示。
- 原子写盘（QSaveFile），避免写盘中途损坏文件。
- 未保存草稿自动保存（1.2 秒防抖、版本化 JSON、原子写盘）与异常退出恢复。
- 检测外部修改 / 删除，提示「重新加载 / 保留当前 / 另存为」。
- 本地历史版本与时间线（`Ctrl+Alt+H`）：SQLite 存储（schema v1，默认每文档保留 200 个版本），SHA-256 幂等去重；对话框支持时间线、只读预览、恢复、删除、清空、刷新，并随主题配色。

## 编辑与视图

### 视图模式

- 工具栏分段胶囊（`ViewModeSwitcher`）与「视图 ▸ 视图模式」互斥菜单可在 **分屏 / 纯源码 / 即时（IR）/ 预览** 四种模式间切换。
- 纯源码模式：仅源码占满编辑区，保留查找、表格与大纲功能；切回时恢复预览与滚动比例。
- 切换前会先提交活跃的 IR 浮层；若提交失败则中止切换，避免丢失输入。
- 保留原有快捷键：全预览 `Ctrl+Alt+P`、即时渲染 `Ctrl+Alt+I`、预览显示 `Ctrl+Shift+E`。
- 其他模式：专注模式 `F8`、打字机模式 `F9`、上下分栏 `Ctrl+Shift+H`、切换侧边栏 `Ctrl+B`、刷新预览 `F5`、自动换行 `Alt+Z`。
- 字号缩放：`Ctrl++` / `Ctrl+-` / `Ctrl+0`，或 `Ctrl+滚轮`。

### 即时渲染（IR）模式

- 以 Markdown 源文为唯一真值，展示整篇预览；点击映射到的顶层块，在块位置打开浮层编辑该块 Markdown 原文。
- `Esc` 取消，`Ctrl+Enter` 或点击外部提交；保存、切标签、切主题 / 外观、导出前自动提交；支持单步撤销。
- 仅支持 ≤ 64 KiB 与受支持的顶层块；HTML 块、链接引用定义、缩进代码、分散多组脚注、含 `[TOC]` / Callout、含块级嵌入等文档会整篇回退分屏；脚注区域只读；状态不跨重启持久化。

### 编辑与输入

- 源码编辑：Markdown 语法高亮、行号、当前行高亮、Tab / Shift+Tab 缩进、智能列表续行（含任务列表）。
- 富文本粘贴：`Ctrl+V` 将 Word / Excel / 网页剪贴板 HTML 转为干净 Markdown（标题、列表、表格、引用、代码块、链接、图片；忽略 Word 条件注释与 `mso-*` 样式；合并单元格降级）；`Ctrl+Shift+V` 粘贴纯文本。
- 图片：`Ctrl+V` 粘贴截图或拖入图片，自动保存到文档 `assets/` 并插入 Markdown。
- 预览图片安全边界：仅允许文档目录内相对栅格图片（png / jpg / jpeg / gif / bmp / webp）；头部预检 20 MB、单边 16384 px、总像素 64 MP；拒绝绝对路径、越界 `..`、越界符号链接、SVG、远程 URL 与 data URI，失败时显示 `[图片已阻止：…]` 占位。
- 表格：表格编辑工具条提供 12 个动作（插入表格、上 / 下插行、删行、左 / 右插列、删列、四种对齐、整理表格），并接入表格菜单与右键菜单；支持 `Tab` / `Shift+Tab` 单元格导航与单步撤销。
- 任务列表：预览中点击复选框直接切换 `[ ]` / `[x]`。
- 源码与预览双向滚动同步：标题锚点 + 比例映射、防回环防抖；超过 12000 块的大文档自动降级比例同步。
- 超大文档预览：> 64K 字符自动分块增量渲染，不阻塞输入；文件 ≥ 256 KiB 或（≥ 128 KiB 且采样估算 ≥ 128K 字符）的大文档路径显示真实阶段加载遮罩（读取/解析/准备），64K–128K 字符文档在准备阶段显示预览胶囊，源文档就绪并完成解析后交棒预览胶囊显示真实分块进度。
- Markdown 合并（`Ctrl+Shift+M`）：多文件按序合并，支持空行 / `---` 分隔线 / 自定义分隔、源一级标题、GitHub 锚点自动目录、BOM / 换行规范化与原子写；同文件拒绝、二进制与超限校验。
- Markdown 拆分（`Ctrl+Shift+L`）：按 ATX 标题级别 / 行数 / 字节上限拆分，保护围栏代码块、HTML 注释与 front matter；支持前言独立 / 合并、文件名清理 / 保留名 / 唯一化，失败清理本次新建文件。

### Markdown 语法与渲染增强

- 基础语法：GFM 表格、任务列表、删除线、自动链接、脚注、内嵌 HTML（`details` / `kbd` / `mark` 等样式化与 Qt 降级；含 `<style>`、flex/grid、圆角阴影渐变、CSS 变量等复杂 HTML/CSS 时自动切换高保真静态渲染）、`==高亮==`；front matter 在预览与普通导出中隐藏（IR 保留元数据卡片）。
- 高保真预览：复杂 HTML/CSS 自动切换 litehtml + QPainter 离线静态渲染（无脚本、不联网、不加载远程资源，本地图片仍受目录安全边界限制）；支持标题/列表/表格/代码块/引用/Callout/脚注/任务复选框（静态符号与源码回写）/链接与内部锚点/本地图片与 Mermaid 图表点击查看/数学公式渲染显示；`<details>` 为静态展示；渲染在后台线程执行，主题/自定义 CSS/外观字体/字号/页边距/窗口宽度变化自动重渲染并保持滚动比例；超过 256K 字符、渲染高度超限或失败时自动回退 `QTextDocument` 并在状态栏提示；滚动同步与大纲定位在高保真模式使用比例映射。
- `[TOC]` 自动目录：生成 GitHub slug 锚点，预览点击滚动，导出保留。
- Callout 提示块：`> [!NOTE]` / `TIP` / `IMPORTANT` / `WARNING` / `CAUTION`，支持自定义标题；预览与导出使用语义色卡片（嵌套或内含表格时降级）。
- 图片尺寸语法：`![alt](path =300x200)`、`=300x`、`=x200`，在预览、查看器及 HTML / PDF / DOCX / EPUB 导出中生效并限制尺寸上限。
- 代码块语法高亮：预览与导出支持 c / cpp / java / js / ts / python / go / json / bash / sql / html / css / yaml 等语言，亮暗双调色板；超过 2000 行或 200 KiB 跳过。
- 数学公式：MicroTeX 内嵌真排版，支持分式、根号、上下标、希腊字母、矩阵、对齐与 `\text{}` 中文；预览为高清图像，HTML / DOCX / EPUB 内嵌 PNG，PDF 写入图片资源；解析失败或不可用时保留 `$...$` / `$$...$$` 样式化降级。
- Mermaid 离线图表（10 类）：`flowchart` / `graph`、`sequenceDiagram`、`stateDiagram`、`classDiagram`、`pie`、`gantt`、`erDiagram`、`journey`、`gitGraph`、`mindmap`；纯 Qt / QPainter 绘制，无浏览器 / Node / 网络依赖；随主题配色，HTML / PDF / DOCX / EPUB 导出保留图表。
- Wiki 链接：`[[笔记]]` / `[[笔记#标题|别名]]` 预览可点击跳转并定位标题，未解析链接可一键新建笔记；输入 `[[` 时基于工作区索引提供标题 / 文件名自动补全（仅补全笔记名，不补全 `#` 标题）。
- 块锚点 `^id`、块引用 `((id "文本"))` 与块级嵌入：`![[笔记#标题]]`、`![[笔记]]`、`!((block-id))` 展开为引用块卡片；缺失或空内容显示占位，跳过代码 / 行内代码 / 数学 / HTML 注释区域，带防环与深度上限。
- 全屏沉浸式图片 / Mermaid 查看器：`Esc` 关闭，滚轮以鼠标为锚点缩放，拖拽平移，双击适应 / 100%，`F` / `0` / `1`、`+` / `-`、方向键、`Tab` 纯图模式、`Shift+F10` / `Menu` 右键菜单；支持亮暗中立令牌、错误态、多屏与焦点归还。

## 查找、搜索与导航

- 文档内查找与替换：`Ctrl+F` / `Ctrl+H`，支持区分大小写、全词、正则、仅选区、全部替换（单次撤销），640px 窄窗口可用。
- 文件夹全文搜索：`Ctrl+Shift+F`，异步搜索，支持区分大小写 / 全词 / 正则，结果双击跳转；支持标签过滤（frontmatter `tags` 与行内 `#tag`、`tag:名称` 语法、AND / OR）、上下文富文本高亮、搜索历史（最多 10 条、持久化 JSON、历史菜单与补全器、清除历史）。
- 标题大纲：点击同步跳转源码与预览。
- 命令面板：`Ctrl+Shift+P`。
- 文档思维导图（`Ctrl+Alt+M` / 视图 ▸ 思维导图…）：按 ATX 标题层级生成左右双翼思维导图，支持折叠、搜索高亮、滚轮锚点缩放、拖拽平移、键盘导航、双击跳转编辑行、2x PNG 导出（亮 / 暗 / 透明底）；节点上限 2000、深度 16，仅支持 ATX 标题。

## 导出

- **独立 HTML**：本地栅格图片 base64 内嵌，路径穿越与 20 MB 上限校验，数学与 Mermaid 图片内嵌，主题结构后处理，front matter 隐藏、标题去扩展名；支持 `[TOC]`、Callout、图片尺寸、代码块高亮与插件 `exportStyles`（净化 CSS）。
- **A4 PDF**：本地图片、数学与 Mermaid 嵌入，复用主题结构与格式，页边距接入外观设置；支持 `[TOC]`、Callout、图片尺寸、代码块高亮；不追加插件导出样式。
- **Word（.docx）**：纯 C++ 生成 OOXML ZIP（Store + 自实现 CRC32，确定性字节），支持标题、列表、表格、引用、代码块、本地图片、数学 PNG、Mermaid PNG 与主题结构；Callout 样式与代码高亮颜色受序列化器限制会丢弃，不使用 CSS / 自定义页边距。
- **EPUB 3**：首项不压缩 `mimetype`，包含 `container.xml`、`content.opf`、`nav.xhtml`，按最高级标题拆章，支持 XHTML / CSS / 图片 / 数学 / Mermaid 与插件导出样式；Callout 样式与高亮颜色丢弃，标题空锚点丢弃。
- **静态站点**（知识库 ▸ 导出静态站点…）：生成 `index.html`、`style.css`、`search.js`、`search-index.js`、`notes/*.html` 与 `media/`；front matter 隐藏，Wiki 与 `.md` 链接重写，Mermaid / 数学 PNG 内嵌，带反链 / 标签 / 搜索索引、路径安全与单文件 20 MiB 上限，拒绝非空输出目录并在失败时清理。
- 预览与各导出格式复用同一主题结构后处理（全宽表格、公文自动编号、Lapis 胶囊、Purple 装饰、引用竖条、代码块表格 / 圆角等）。

## 知识库功能

- 工作区笔记索引：递归扫描 `.md`，解析 front matter、标题、标签、字数 / 行数，保存与外部修改时增量更新。
- 侧栏「链接」面板：当前笔记的反向链接、出链、未解析链接与标签；单击 / 双击 / 回车跳转来源位置，长上下文自适应行高。
- 数据库多视图（`Ctrl+Alt+D`）：搜索、标签筛选、列排序、front matter 自定义列；保存 / 更新 / 重命名 / 删除 / 设为默认视图、自定义列可见性、切换自动持久化；支持导出当前视图为 CSV（UTF-8 BOM、RFC 4180）或 GFM Markdown 管道表格。
- 知识图谱（`Ctrl+Alt+G` / 知识库 ▸ 知识图谱…）：确定性力导向布局（≤ 500 节点裁剪），支持组色节点、曲线边、未解析虚线、搜索过滤、滚轮锚点缩放、拖拽平移、适应窗口、详情、双击或回车打开笔记与导出站点。
- 间隔重复闪卡（`Ctrl+Alt+R`）：从笔记 `Q:` / `A:` 块抽取，简化 SM-2 四档评分与本地到期调度；牌组（全部 / 标签 / 无标签 / 文件夹 / 文件）、每日新卡 / 复习上限（默认 20 / 100）、复习日志与近 12 周热力图、完成页操作、CSV 导入导出（UTF-8 BOM、RFC 4180、Skip / Overwrite）、旧 JSON 迁移。
- 模板与代码片段（`Ctrl+Alt+T`）：内置会议纪要 / 代码审查 / TODO 等模板；支持 `{{date}}`、`{{time}}`、`{{title}}`、`{{cursor}}`、`{{selection}}` 变量、用模板包裹选区、当前文档另存为模板；支持 `.qingmo-template` v1 分享包导出 / 导入（Skip / Rename / Overwrite 冲突策略）。
- 同步与备份（文件 ▸ 同步与备份…）：支持本地目录、WebDAV、Git 三种后端；单向备份或双向同步；冲突策略 `KeepNewest` / `KeepLocal` / `KeepRemote` / `RenameConflictCopy`（`.conflict-时间戳` 副本），删除默认不传播；使用 manifest `.qingmo-sync-manifest.json`，带路径安全、符号链接与大小上限校验；不保存凭据。真实第三方 WebDAV / HTTPS / Git 远端尚未联网实测。
- 插件：声明式零代码 `qingmo-plugin` manifest（SemVer、`apiVersion` 1、权限白名单 `templates` / `commands` / `exportStyles` / `themes`）；支持内置与用户插件目录、安装 / 升级 / 启用 / 禁用 / 卸载、策略禁用列表、状态持久化；扩展菜单提供「插件命令」子菜单，插件主题进入主题菜单「插件主题」子菜单。
- 模板集市：离线扫描本地目录 `*.qingmo-template` 或导入 `qingmo-market` 索引 JSON（≤ 1 MiB / ≤ 500 项）；可选在线 HTTPS 源默认关闭、仅手动触发、仅 HTTPS（测试模式允许 localhost）、同源重定向 ≤ 3、超时 15s、索引 ≤ 1 MiB / 包 ≤ 2 MiB、SHA-256 校验、离线缓存 `market-cache/`；无遥测 / Cookie / 凭据。
- 示例文件与插件位于 `examples/`：`welcome.md`、`diagrams.md`、`plugins/student-kit/`、`plugins/theme-demo/`、`market/`。

## 主题与外观

- 23 套内置主题（12 浅色 + 11 深色）见 [README.md](../README.md#主题与外观)；`Ctrl+Shift+D` 在最近使用的浅色 / 深色主题间切换，选择会记忆到下次启动。
- 在「视图 ▸ 主题样式」或工具栏右侧主题下拉中选择；插件主题位于「插件主题」子菜单，插件禁用 / 卸载后自动回退内置主题。
- 自定义外观高级设置（`Ctrl+,`）：字体族、行距（1.0–2.5）、页边距（0–120px 或跟随主题）、自定义 CSS（≤ 64 KiB，安全清洗禁止脚本 / 外部资源等危险内容）；JSON 与 QSettings 持久化，对话框提供实时预览、校验与重置 / 应用 / 取消。
- 自定义外观接入预览、HTML、EPUB 与 PDF 页边距；DOCX 不使用 CSS，暂不支持自定义页边距。
- Qt 标准对话框中文本地化依赖 `qtbase_zh_CN.qm`（便携包 `translations/`、macOS `Resources/translations/` 与系统 Qt 翻译目录多路径查找）；找不到时回退系统翻译或保持英文按钮。

## 快捷键一览

| 操作 | 快捷键 |
| --- | --- |
| 新建 / 打开 / 保存 / 另存为 | `Ctrl+N` / `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S` |
| 打开文件夹 | `Ctrl+Shift+O` |
| 合并 Markdown 文档 / 拆分当前文档 | `Ctrl+Shift+M` / `Ctrl+Shift+L` |
| 关闭标签页 | `Ctrl+W` |
| 历史版本 | `Ctrl+Alt+H` |
| 查找 / 替换 | `Ctrl+F` / `Ctrl+H` |
| 文件夹全文搜索 | `Ctrl+Shift+F` |
| 命令面板 | `Ctrl+Shift+P` |
| 切换侧边栏 / 预览 | `Ctrl+B` / `Ctrl+Shift+E` |
| 视图模式切换（分屏 / 源码 / 即时 / 预览） | 工具栏分段胶囊（`ViewModeSwitcher`）/ 视图 ▸ 视图模式 |
| 全预览模式 | `Ctrl+Alt+P` |
| 即时渲染模式（IR） | `Ctrl+Alt+I` |
| 文档思维导图 | `Ctrl+Alt+M` |
| 知识图谱 | `Ctrl+Alt+G` |
| 同步与备份 / 导出静态站点 | 文件 ▸ 同步与备份… / 知识库 ▸ 导出静态站点… |
| 外观设置 | `Ctrl+,` |
| 上下分栏 | `Ctrl+Shift+H` |
| 专注模式 / 打字机模式 | `F8` / `F9` |
| 刷新预览 | `F5` |
| 自动换行 | `Alt+Z` |
| 放大 / 缩小 / 重置字号 | `Ctrl++` / `Ctrl+-` / `Ctrl+0`（或 `Ctrl+滚轮`） |
| 切换深浅主题 | `Ctrl+Shift+D` |
| 数据库视图 / 闪卡复习 / 模板片段 | `Ctrl+Alt+D` / `Ctrl+Alt+R` / `Ctrl+Alt+T` |
| 表格内单元格导航 | `Tab` / `Shift+Tab` |
| 图片 / Mermaid 查看器 | `Esc` 关闭、滚轮锚点缩放、拖拽、双击适应 / 100%、`F` / `0` / `1`、`+` / `-`、方向键、`Tab` 纯图、`Shift+F10` / `Menu` 菜单 |

## 已知限制

主要限制见 [README.md](../README.md#已知限制)。使用中主要注意：

- 预览对纯 Markdown 仍使用 Qt `QTextDocument` 子集；复杂 HTML/CSS 自动切换 litehtml + QPainter 高保真静态渲染，超限或失败回退 `QTextDocument`。高保真模式不支持脚本、远程资源与表单交互，`<details>` 静态展开，暂不支持文本选择/复制与预览内查找高亮，滚动同步为比例映射；打印与 HTML / PDF / DOCX / EPUB 导出仍沿用原 `QTextDocument` / 主题管线（复杂 CSS 在导出中仍会近似或降级），DOCX / EPUB 对 Callout 样式与代码高亮颜色支持有限。
- PDF 中文文本抽取可能出现康熙部首码位，视觉渲染正确但复制 / 搜索可能受影响。
- IR 模式与思维导图、合并 / 拆分等工具对文档结构有范围限制（详见对应章节与设计文档）。
- 同步与备份、在线模板集市未针对真实第三方服务 / 公网 HTTPS 做联网实测；非 Linux x64 平台未实机验证、未签名 / 公证。
