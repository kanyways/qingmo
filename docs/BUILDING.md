# 构建与测试指南

> 适用版本：QingMo 0.1.0。Linux x64 已完成实机验证；其余平台由 GitHub Actions 构建并上传 artifacts，尚未在对应实机验证，也未做代码签名 / 公证。平台状态摘要见 [README.md](../README.md#支持平台)。

## 依赖

- CMake ≥ 3.13、支持 C++17 的编译器；Ninja（可选构建工具）
- Qt 5.15 组件：Core / Gui / Widgets / PrintSupport / Concurrent / Sql / Network；构建测试时另需 Test
- SQLite 驱动：Qt `QSQLITE` 驱动（本地历史版本、数据库视图等使用）
- Linux 额外依赖：OpenGL 开发头文件（`libgl1-mesa-dev`，或 `libgl-dev` + `libdrm-dev`），供 Qt 查找 `GL/gl.h`
- 第三方库：md4c 0.5.2 与 MicroTeX（均为 MIT）、litehtml v0.10（BSD-3-Clause）与内置 gumbo-parser（Apache-2.0）均已随仓库 `third_party/` 内置，无需额外安装（许可声明见 `THIRD_PARTY_NOTICES.md`）

CMake 选项：

| 选项 | 默认值 | 说明 |
| --- | --- | --- |
| `QINGMO_BUILD_TESTS` | `ON` | 构建 30 个 QtTest 测试目标 |
| `QINGMO_BUILD_BENCH` | `ON` | 构建 `qingmo-bench` 微基准 |

## 通用构建步骤

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/qt/5.15
cmake --build build -j4
ctest --test-dir build --output-on-failure
./build/QingMo examples/welcome.md
./build/qingmo-bench
```

使用系统 Qt 5.15 开发包时可不传 `-DCMAKE_PREFIX_PATH`。以 Debian / Ubuntu 为例：

```bash
sudo apt-get install -y build-essential cmake qtbase5-dev libqt5sql5-sqlite libgl1-mesa-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DQINGMO_BUILD_TESTS=ON
cmake --build build -j4
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
```

使用 Ninja：

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/path/to/qt/5.15
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
```

> 使用 Qt 官方预编译二进制时，若 `Qt5GuiConfigExtras.cmake` 因缺少 `GL/gl.h` 报错，安装 `libgl1-mesa-dev`（或提供对应 GL 头文件目录）即可。

## 测试方法

- 全量测试：`ctest --test-dir build --output-on-failure`
- 无显示环境：`QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure`
- 当前共有 30 个 ctest 目标。
- `sync` 目标包含 1 个按条件启用的亮暗截图用例 `dialogScreenshotsLightDark`：未设置 `QINGMO_SYNC_SHOT_DIR` 时按条件跳过，设置后执行。
- 微基准：`./build/qingmo-bench`（源码位于 `tests/bench_markdown.cpp`）。

## Linux

### 本地构建

按上方「通用构建步骤」使用系统 Qt 5.15 或指定 Qt 前缀即可。启动程序：

```bash
./build/QingMo examples/welcome.md
```

### Linux x64 自包含包与 deb

Linux x64 发布只提供自包含包（内置 Qt 运行库与插件）与标准 `/usr` 布局 deb，不提供依赖本机 Qt 环境的 x64 native 包。

- 最低运行环境：内核 5.15+、glibc 2.28+（已在 Linux x64 桌面环境实机验证；未在更老内核测试）。
- CI `linux` job 在 `ubuntu-latest` 上启动 Debian 10（glibc 2.28）容器内联编译、运行测试、组装便携目录 `qingmo-linux-x64/` 与标准 `/usr` 布局 deb，并上传 `QingMo-linux-x64` artifacts（包含 `qingmo-0.1.0-linux-x64.tar.gz` 与 `com.qingmo.editor_0.1.0-1_amd64.deb`）。
- 容器构建所需资源与辅助文件位于 `packaging/`（`Dockerfile`、desktop / MIME 定义、便携包与 deb 组装资源等）。
- 便携包会把 Qt 库与插件（含 `QSQLITE` 驱动）、示例、许可文档一并打包，并附带用户级桌面入口注册脚本 `install-desktop.sh`。

安装与卸载：

```bash
sudo dpkg -i com.qingmo.editor_0.1.0-1_amd64.deb
qingmo            # 实际可执行文件：/usr/lib/qingmo/qingmo（/usr/bin/qingmo 为其软链接）
sudo apt-get remove com.qingmo.editor
```

便携包运行：

```bash
tar -xzf qingmo-0.1.0-linux-x64.tar.gz
./qingmo-linux-x64/qingmo
./qingmo-linux-x64/install-desktop.sh
```

deb 安装后会刷新图标/MIME/桌面数据库，并为 `SUDO_USER` / `DOAS_USER` / `PKEXEC_UID` 对应用户写入 Markdown 默认关联（优先调用 `xdg-mime default`，不可用或失败时回退维护 `~/.config/mimeapps.list` 的 `[Default Applications]`；支持 `.md` / `.markdown` / `.mdown` / `.mkd` / `.mkdn` / `.mdwn` / `.mdtxt` / `.mdtext` / `.mdx`）。若默认打开方式仍未切换，可手动执行：

```bash
xdg-mime default com.qingmo.editor.desktop text/markdown text/x-markdown application/x-markdown
```

### Linux arm64 与其他架构

- CI `linux-arm64` job 在 `ubuntu-24.04-arm` 上使用系统 Qt 5.15 与 `fonts-noto-cjk`（图表测试字体基准）内联完成构建、全量测试与打包，上传 `QingMo-linux-arm64` artifacts（arm64 native tar.gz 与 arm64 deb）。
- armhf / i386 / riscv64 / loongarch64 / ppc64el 等其他架构可在目标机安装 Qt 5.15 开发与运行库（如 `qtbase5-dev`、`libqt5sql5-sqlite`）后，按「通用构建步骤」本地构建；需目标机自备 Qt 运行库，未在对应实机验证。

## Windows x64（MSYS2 MinGW64）

**兼容目标**：Windows 7 SP1 / 8 / 8.1 / 10 / 11 x64。CMake 在 `WIN32` 下定义 `_WIN32_WINNT=0x0601`、`WINVER=0x0601`、`NTDDI_VERSION=0x06010000`，仅使用 Windows 7 及以上 API（Qt 5.15 官方支持 Windows 7 SP1+）。`packaging/windows/qingmo.manifest` 经 `qingmo.rc` 内嵌到可执行文件，包含 supportedOS、Per-Monitor V2 DPI 感知与 Common-Controls 6 清单。

安装 [MSYS2](https://www.msys2.org/) 后，在 **MSYS2 MinGW64** 终端安装依赖：

```bash
pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja mingw-w64-x86_64-qt5-base
```

构建与测试：

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/mingw64
cmake --build build
./build/test_core.exe
ctest --test-dir build --output-on-failure
```

手动打包（等价于 CI 中的部署步骤）：

```bash
mkdir -p dist/QingMo
cp build/QingMo.exe dist/QingMo/
windeployqt --release --no-translations --no-angle --no-opengl-sw dist/QingMo/QingMo.exe
```

> 说明：MSYS2 当前软件源可能已不包含 `qt5-tools` 包；若缺少 `windeployqt`，可从 `repo.msys2.org` 的 `mingw-w64-x86_64-qt5-tools-5.15.19-2` 归档提取 `windeployqt-qt5.exe`（CI 的 Windows job 会自动完成），或手动复制所需的 Qt DLL 与 `platforms/`、`styles/`、`imageformats/`、`sqldrivers/` 插件。

部署后确认 `dist/QingMo/sqldrivers/qsqlite.dll`（Qt SQLite 驱动）存在，并按需复制 `examples/`、示例插件 `examples/plugins/student-kit`（至 `qingmo-plugins/`）与许可文档。文件关联可通过 `packaging/windows/register-file-association.ps1` 为当前用户注册（HKCU，无需管理员权限，自动探测同目录 `QingMo.exe`）：

```powershell
powershell -ExecutionPolicy Bypass -File dist\QingMo\register-file-association.ps1 -ExePath dist\QingMo\QingMo.exe
```

`-Unregister` 可移除关联；`packaging/windows/qingmo-fileassoc.reg` 为模板，导入前需将示例路径替换为实际安装路径。

CI `windows` job 在 `windows-latest` 上经 `msys2/setup-msys2` 安装 MinGW64 依赖，内联执行构建、测试、`windeployqt` 与 zip 打包，上传 `QingMo-win64` artifacts（`releases/windows/QingMo-*-win64.zip`）。

**Windows x86 说明**：MSYS2 mingw32 仓库已下架 `mingw-w64-i686-qt5-base`、`cmake` 等 i686 包，当前 CI 不再构建 Windows x86，也不再提供 32 位产物。以上 Windows 流程尚未在 Windows 实机验证，且未做代码签名。

## macOS

### Intel x86_64（macOS 10.15 Catalina+）

需要使用 Mac 与 Xcode 命令行工具（交叉编译需要 macOS SDK），Qt 5.15.2（clang_64）或兼容的 Qt 5.15 安装。最低支持 macOS 10.15（`CMAKE_OSX_DEPLOYMENT_TARGET=10.15`，`Info.plist` 写入 `LSMinimumSystemVersion=10.15`）。

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/path/to/Qt/5.15.2/clang_64 \
  -DCMAKE_OSX_ARCHITECTURES=x86_64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=10.15
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
cmake --install build --prefix dist/stage
macdeployqt dist/stage/QingMo.app -dmg
```

- CMake 通过 `packaging/Info.plist.in` 生成应用包 `Info.plist`，注册 Markdown 文档类型（`.md` / `.markdown` / `.mdown` / `.mkd` 等，角色 `Editor`，`LSHandlerRank=Alternate`）与 `com.qingmo.editor.markdown` UTI。
- CI `macos-intel` job 在 `macos-15-intel` 上安装 Qt 5.15.2 clang_64，内联完成构建、测试与 dmg 打包，上传 `QingMo-macos-x86_64` artifacts。
- 尚未在 macOS 实机验证，未签名 / 未公证。

### Apple Silicon arm64（macOS 11+）

Qt 官方 5.15.2 的 macOS 二进制仅提供 x86_64；Apple Silicon 推荐使用 Homebrew `qt@5`（提供 arm64 原生 bottle）原生构建。最低系统版本为 macOS 11.0（M 系列硬件与 Qt 版本限制，`CMAKE_OSX_DEPLOYMENT_TARGET=11.0`）。需要 Apple Silicon Mac（macOS 11+）、Xcode Command Line Tools 与 Homebrew：

```bash
brew install qt@5
QT_PREFIX="$(brew --prefix qt@5)"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$QT_PREFIX" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 \
  -DQINGMO_BUILD_TESTS=ON -DQINGMO_BUILD_BENCH=OFF
cmake --build build --parallel
./build/test_core
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
cmake --install build --prefix dist/stage
export PATH="$QT_PREFIX/bin:$PATH"
macdeployqt dist/stage/QingMo.app -dmg -always-overwrite
```

- CI `macos-arm64` job 在 `macos-15` 上通过 Homebrew 安装 `qt@5`，内联完成构建、测试与 dmg 打包，上传 `QingMo-macos-arm64` artifacts。
- 若只需在 Apple Silicon 上运行现有 x86_64 版本，可安装 Rosetta 2（`softwareupdate --install-rosetta`）后运行 Intel 版 dmg，但推荐上述原生 arm64 构建。
- Qt 5 macOS 默认提供 `offscreen` QPA 插件；若环境缺失，`test_core` 可独立运行，GUI 测试需在有界面会话下执行 `ctest`。
- 尚未在 macOS 实机验证，未签名 / 未公证。

### 旧式 Quick Look 生成器（macOS 10.15–14）

- 源码与 plist 模板位于 `packaging/macos/QuickLook/`（`QingMoQuickLook.m`、`Info.plist.in`），基于 md4c 将 Markdown 渲染为 HTML 供 Quick Look 预览。
- 旧式 `.qlgenerator` 自 macOS 10.15 起被 Apple 标记弃用、macOS 15（Sequoia）起不再加载，仅适用于 macOS 10.15–14；macOS 15+ 需要 Quick Look Preview Extension（当前未实现）。
- CI 的 macOS job 会尝试内联编译该生成器（失败不阻塞主产物），成功时复制到应用包的 `Contents/Library/QuickLook/`；也可在 macOS 上使用 Xcode Command Line Tools 的 `clang` 手动编译并安装到应用包或 `~/Library/QuickLook`。尚未在 macOS 实机编译 / 运行验证。

## FreeBSD x64（实验性）

CI `freebsd-x64` job 通过 `vmactions/freebsd-vm`（FreeBSD 14.1）尝试构建，标记为实验性且 `continue-on-error`，不影响其他平台产物。

```bash
pkg install -y cmake ninja pkgconf qt5-qmake qt5-buildtools qt5-widgets qt5-concurrent qt5-network qt5-sql qt5-printsupport qt5-testlib
pkg install -y qt5-sqldrivers-sqlite3 || true
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQINGMO_BUILD_TESTS=ON -DQINGMO_BUILD_BENCH=OFF
cmake --build build
./build/test_core
tar -C build -czf QingMo-0.1.0-freebsd-x64.tar.gz QingMo
```

CI 上传 `QingMo-freebsd-x64` artifacts（`QingMo-*-freebsd-x64.tar.gz`）。未在 FreeBSD 实机验证。

## GitHub Actions 与构建矩阵

工作流文件：[`.github/workflows/build.yml`](../.github/workflows/build.yml)，触发条件为 `push`、`pull_request` 与 `workflow_dispatch`。各平台编译、测试、打包步骤均在工作流内联执行，产物通过 `actions/upload-artifact@v4` 上传：

| Job | Runner / 环境 | 产物与说明 | Artifact 名称 |
| --- | --- | --- | --- |
| `linux` | `ubuntu-latest`，Debian 10（glibc 2.28）容器 | 自包含便携 tar.gz + 标准 `/usr` 布局 deb；缓存 Qt 5.15.2 归档 | `QingMo-linux-x64` |
| `linux-arm64` | `ubuntu-24.04-arm`，系统 Qt 5.15 + `fonts-noto-cjk` | arm64 native tar.gz + arm64 deb | `QingMo-linux-arm64` |
| `windows` | `windows-latest`，MSYS2 MinGW64 | Windows x64 zip（Windows 7 SP1+ 兼容清单） | `QingMo-win64` |
| `macos-intel` | `macos-15-intel` + Qt 5.15.2 clang_64 | x86_64 dmg（最低 macOS 10.15） | `QingMo-macos-x86_64` |
| `macos-arm64` | `macos-15` + Homebrew `qt@5` | arm64 dmg（最低 macOS 11.0） | `QingMo-macos-arm64` |
| `freebsd-x64` | `vmactions/freebsd-vm`（实验性，`continue-on-error`） | FreeBSD x64 tar.gz | `QingMo-freebsd-x64` |

- Linux x64 在容器内构建后会在宿主校验依赖与 GLIBC 符号版本，并执行便携包 offscreen 冒烟测试。
- **GitHub Releases 自动发布**：`main` 分支（或 `refs/tags/*` tag）上全部必需平台构建成功后，`release` job 会汇总各平台 artifacts，自动创建或更新 `v<版本号>`（如 `v0.1.0`）Release 并上传 Linux tar.gz/deb、Windows zip、macOS dmgs 及可用时的 FreeBSD tar.gz；同版本重复发布会覆盖同名资产，版本升级请在 `CMakeLists.txt` 修改 `project(QingMo VERSION ...)`。
- 除 Linux x64 已完成实机验证外，其余平台仅由 GitHub Actions 构建，尚未在对应实机验证，也未签名 / 公证。
