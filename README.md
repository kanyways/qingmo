# 青墨 QingMo

[![Build](https://github.com/kanyways/qingmo/actions/workflows/build.yml/badge.svg)](https://github.com/kanyways/qingmo/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Version](https://img.shields.io/badge/version-0.1.0-informational.svg)](https://github.com/kanyways/qingmo/releases)

青墨（QingMo）是一款轻量、注重性能的跨平台 Markdown 编辑器：C++17 · Qt 5.15 Widgets · 自研 QPainter 图表渲染 · md4c。原生桌面程序，无 Electron / 无 WebView，文件优先、离线可用，启动快、内存占用低。

> QingMo 是独立实现的新项目，不包含任何第三方闭源编辑器的源码或二进制资产。

## 界面截图

| 浅色主题 | 深色主题 |
| :---: | :---: |
| ![浅色主题](docs/screenshots/light.png) | ![深色主题](docs/screenshots/dark.png) |

全预览模式（隐藏源码编辑区）：

![全预览模式](docs/screenshots/full-preview.png)

| Tokyo Night | 北境（Nord） | 暖纸（Solarized Light） |
| :---: | :---: | :---: |
| ![Tokyo Night](docs/screenshots/theme-tokyo.png) | ![Nord](docs/screenshots/theme-nord.png) | ![Solarized](docs/screenshots/theme-solarized.png) |

## 核心特性

- **原生轻量**：纯 C++17 + Qt 5.15 Widgets 实现，不使用 Electron 或 WebView；Markdown 解析采用 md4c，数学公式由内嵌 MicroTeX 真排版。
- **多种编辑视图**：分屏 / 纯源码 / 即时渲染（IR）/ 全预览四种模式；支持专注模式、打字机模式、上下或左右分栏、文档思维导图。
- **Markdown 增强**：GFM 表格、任务列表、删除线、自动链接、脚注、内嵌 HTML、`==高亮==`、`[TOC]` 自动目录、Callout 提示块、图片尺寸语法、代码块语法高亮、`[[` Wiki 补全。
- **离线图表**：纯 QPainter 自绘 Mermaid 10 类图表（流程图、时序图、状态图、类图、饼图、甘特图、ER 图、用户旅程、Git 提交图、思维导图），无浏览器 / Node / 网络依赖。
- **全格式导出**：独立 HTML、A4 PDF、Word（.docx）、EPUB 3 以及知识库静态站点，统一复用预览主题结构。
- **知识库能力**：工作区笔记索引、Wiki 双链与反向链接、块引用与嵌入预览、数据库多视图、知识图谱、间隔重复闪卡、模板与代码片段。
- **效率与可靠性**：多标签、文件树、文件夹全文搜索（标签过滤 / 高亮 / 历史）、查找替换、命令面板、草稿自动保存与崩溃恢复、外部修改检测、编码与换行保真、原子写盘、SQLite 本地历史版本。
- **外观与扩展**：23 套内置主题（关键配色对比度满足 WCAG ≥4.5）、自定义外观高级设置、声明式零代码插件（导出样式与插件主题）、离线 / 可选在线 HTTPS 模板集市、本地目录 / WebDAV / Git 同步与备份。
- **文档工具**：Markdown 合并与拆分、全屏沉浸式图片 / Mermaid 查看器、大文档分块增量渲染与加载进度。

更完整的功能操作说明见 [docs/USAGE.md](docs/USAGE.md)。

## 支持平台

| 平台 | 架构 / 最低系统 | 构建与验证状态 |
| --- | --- | --- |
| Linux x64 | x86_64，内核 5.15+ / glibc 2.28+ | **已实机验证**；Debian 10 容器（glibc 2.28）生成自包含便携包与标准 `/usr` 布局 deb |
| Linux arm64 | aarch64，系统 Qt 5.15 | 由 GitHub Actions 构建，未实机验证 |
| Windows x64 | x86_64，Windows 7 SP1–11 兼容配置 | 由 GitHub Actions 构建，未实机验证，未签名 |
| macOS Intel | x86_64，macOS 10.15 Catalina+ | 由 GitHub Actions 构建，未实机验证，未签名 / 未公证 |
| macOS Apple Silicon | arm64，macOS 11+ | 由 GitHub Actions 构建，未实机验证，未签名 / 未公证 |
| FreeBSD x64 | x86_64，14.1（实验性） | 由 GitHub Actions 实验性构建，未实机验证 |

- 除 Linux x64 外，各平台均由 [GitHub Actions](.github/workflows/build.yml) 构建并上传 artifacts，尚未在对应实机完成完整验证，也未做代码签名 / 公证。
- Windows x86 不再由 CI 构建：MSYS2 mingw32 仓库已下架 i686 版 `qt5-base` 与 `cmake` 等包。
- 详细依赖、手动构建命令与 CI 任务见 [docs/BUILDING.md](docs/BUILDING.md)。

## 下载与安装

预构建产物发布在 [GitHub Releases](https://github.com/kanyways/qingmo/releases)；若尚无对应发布，可在 [Actions](https://github.com/kanyways/qingmo/actions/workflows/build.yml) 的运行记录中下载 artifacts。

当前 Linux x64 产物：

- `qingmo-0.1.0-linux-x64.tar.gz`：自包含便携包，内置 Qt 运行库与插件，解压即用
- `com.qingmo.editor_0.1.0-1_amd64.deb`：标准 Debian 安装包（`/usr/bin/qingmo`、`/usr/lib/qingmo`、`/usr/share/applications` 等）

```bash
# 便携包
tar -xzf qingmo-0.1.0-linux-x64.tar.gz
./qingmo-linux-x64/qingmo

# deb 安装包
sudo dpkg -i com.qingmo.editor_0.1.0-1_amd64.deb
qingmo
```

便携包内附带用户级桌面入口注册脚本 `install-desktop.sh`（无需 root，支持 `--uninstall`）；deb 安装时会注册桌面入口与 Markdown MIME 关联。更多安装与卸载说明见 [docs/USAGE.md](docs/USAGE.md)。

## 快速开始

启动后通过「文件 ▸ 打开」或命令行 `qingmo 文档.md` 打开文件，支持一次传入多个路径、拖入文件以及单实例转发（再次打开文件会转发给已有窗口并激活）。

常用快捷键：

| 操作 | 快捷键 |
| --- | --- |
| 新建 / 打开 / 保存 / 另存为 | `Ctrl+N` / `Ctrl+O` / `Ctrl+S` / `Ctrl+Shift+S` |
| 打开文件夹 / 关闭标签页 | `Ctrl+Shift+O` / `Ctrl+W` |
| 查找 / 替换 / 文件夹全文搜索 | `Ctrl+F` / `Ctrl+H` / `Ctrl+Shift+F` |
| 命令面板 | `Ctrl+Shift+P` |
| 切换侧边栏 / 切换预览 | `Ctrl+B` / `Ctrl+Shift+E` |
| 全预览 / 即时渲染（IR） | `Ctrl+Alt+P` / `Ctrl+Alt+I` |
| 专注模式 / 打字机模式 | `F8` / `F9` |
| 外观设置 / 切换深浅主题 | `Ctrl+,` / `Ctrl+Shift+D` |
| 本地历史版本 / 思维导图 | `Ctrl+Alt+H` / `Ctrl+Alt+M` |

完整使用说明、功能操作与全部快捷键见 [docs/USAGE.md](docs/USAGE.md)。

## 从源码构建

依赖：CMake ≥ 3.13、C++17 编译器、Qt 5.15（Core / Gui / Widgets / PrintSupport / Concurrent / Sql / Network，测试另需 Test）、SQLite `QSQLITE` 驱动。md4c 与 MicroTeX（均为 MIT）已随仓库 `third_party/` 内置，无需额外安装。

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/qt/5.15
cmake --build build -j4
ctest --test-dir build --output-on-failure
./build/QingMo examples/welcome.md
```

- 使用系统 Qt 5.15 开发包时，可省略 `-DCMAKE_PREFIX_PATH`，直接执行 `cmake -S . -B build`。
- 无显示环境（如 CI）运行测试可加 `QT_QPA_PLATFORM=offscreen`。
- 测试包含 30 个 ctest 目标与 `qingmo-bench` 微基准。
- Windows（MSYS2 MinGW64）、macOS（Intel / Apple Silicon）、FreeBSD 的依赖安装、手动构建与打包流程，以及 GitHub Actions 矩阵见 [docs/BUILDING.md](docs/BUILDING.md)。

## 主题与外观

内置 23 套主题（12 套浅色 + 11 套深色），关键配色对比度满足 WCAG ≥4.5：

| 浅色 | 深色 |
| --- | --- |
| 简约（默认）、Notion、Lapis、公文、Purple、报刊、Pixyll、素白、青墨·纸白、清晓、暖纸（Solarized Light）、拿铁 | 青墨·墨夜（默认）、Notion 暗色、Lapis 暗色、公文·暗色、夜幕、哥特暗红、Vue 森夜、Tokyo Night、北境（Nord）、德古拉（Dracula）、暮色（Solarized Dark） |

- 在「视图 ▸ 主题样式」或工具栏右侧主题下拉中选择主题；插件可贡献附加主题。
- `Ctrl+Shift+D` 在最近使用的浅色 / 深色主题间切换，选择会记忆到下次启动。
- `Ctrl+,` 打开自定义外观高级设置：字体族、行距、页边距、自定义 CSS（经安全清洗，≤ 64 KiB），并接入预览、HTML、EPUB、PDF 导出。

## 文档索引

| 文档 | 内容 |
| --- | --- |
| [docs/USAGE.md](docs/USAGE.md) | 使用指南、功能操作与完整快捷键 |
| [docs/BUILDING.md](docs/BUILDING.md) | 各平台依赖、手动构建、测试、打包与 GitHub Actions 说明 |
| [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) | 第三方组件与许可证说明 |

## 已知限制

- **预览渲染**：纯常见 Markdown 默认走 `QTextDocument` 兼容渲染；检测到复杂 HTML/CSS（`<style>`、`details`/`div`/`span`/`kbd`/`mark` 等标签、inline `style`/`class`、flex/grid、圆角/阴影/渐变、CSS 变量等）自动切换到 litehtml + QPainter 高保真静态渲染（离线、无脚本、不联网、不加载远程资源）。超过 256K 字符、渲染高度超限或渲染失败会自动回退 `QTextDocument` 并给出状态提示；高保真模式下 `<details>` 为静态展示，暂不支持文本选择与预览内查找高亮，滚动同步与大纲定位为比例映射，部分主题专属结构装饰（如胶囊标题、公文首行缩进）以主题 CSS 近似；打印与 HTML / PDF / DOCX / EPUB 导出仍走原 `QTextDocument` / 主题管线，复杂 CSS 在导出中仍会降级（DOCX / EPUB 还会丢弃 Callout 样式与代码高亮颜色）。
- **PDF 中文复制**：视觉渲染正确，但 `pdftotext` 抽取中文可能得到康熙部首码位，复制 / 搜索受影响（Qt PDF 字体 ToUnicode 限制）。
- **IR 模式**：支持 ≤ 64 KiB 与受支持顶层块；遇到 HTML 块、链接引用、分散脚注或含 `[TOC]` / Callout 的文档时回退分屏。
- **Mermaid 图表**：支持 10 类图表的常用语法子集，部分图型为简化实现（如甘特图按天粒度、ER 图确定性分层、思维导图节点上限 300）。
- **同步与扩展**：同步与备份的第三方 WebDAV / HTTPS / Git 远端与在线模板集市尚未联网实测；原生插件沙箱未实现。
- **平台与输入法**：非 Linux x64 平台未实机验证、未签名 / 公证；Windows x86 不再构建；旧式 Quick Look 生成器仅适用 macOS 10.15–14；高 DPI / Wayland / X11 与系统原生文件框、IME 未深度验证。

## 贡献与反馈

- 欢迎通过 [GitHub Issues](https://github.com/kanyways/qingmo/issues) 提交缺陷报告与功能建议。
- 提交代码前请先阅读 [docs/USAGE.md](docs/USAGE.md) 与 [docs/BUILDING.md](docs/BUILDING.md)，保持变更聚焦并补充或更新对应测试。
- 合并前请确保 `ctest --test-dir build --output-on-failure` 通过，并在涉及界面改动时补充离屏测试或截图验证。

## 许可证

- 项目代码采用 [MIT License](LICENSE)。
- Qt 5.15 以 LGPLv3 动态链接方式分发；md4c 0.5.2（MIT）、MicroTeX（MIT）、tinyxml2（zlib）随仓库内置。商用分发前请阅读 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) 并履行相应许可义务。
