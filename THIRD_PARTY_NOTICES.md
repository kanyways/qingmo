# QingMo（青墨）第三方组件与许可声明

> 本文档面向 QingMo 的分发与商用场景，列出自研代码之外的第三方组件、许可证与合规注意事项。
> 本文件不构成法律意见；正式销售前请由法务复核随包分发方式与许可义务。
> 最近核对：2026-12-17。

## 一、宽松许可组件（随源码/二进制分发，保留原始版权与许可）

| 组件 | 版本/来源 | 许可证 | 仓库内位置 | 用途 | 修改说明 |
|---|---|---|---|---|---|
| md4c | 0.5.x，Martin Mitáš | MIT | `third_party/md4c/LICENSE.md` | Markdown 解析 | 未修改 |
| MicroTeX | NanoMichael/MicroTeX | MIT | `third_party/microtex/LICENSE` | LaTeX 数学公式排版（`\frac`、根号、矩阵、上下标等） | 本地最小补丁，见 `third_party/microtex/PATCHES.txt`（支持 Qt 资源路径、移除 `std::filesystem`、断行修复） |
| tinyxml2 | leethomason/tinyxml2（随 MicroTeX 引入） | zlib | `third_party/microtex/third_party/tinyxml2/LICENSE.txt` | MicroTeX 解析公式/字体 XML | 未修改 |
| litehtml | v0.10（tag `v0.10`，commit `9bc84b8b8d15a4e50f18b327aa30955048b441c2`，https://github.com/litehtml/litehtml ） | BSD-3-Clause | `third_party/litehtml/`（许可见 `third_party/litehtml/LICENSE`） | 高保真 HTML/CSS 布局与样式解析（离线预览渲染层 `src/rendering/highfidelityhtmlrenderer.*`，无 JS/网络） | 本地最小补丁：支持 `box-shadow` 与 `letter-spacing`（见 `third_party/litehtml/PATCHES.txt`）；裁掉 containers/doc/cmake 等示例与非构建文件 |
| gumbo-parser | 随 litehtml v0.10 内置（Apache-2.0，见 `third_party/litehtml/src/gumbo/LICENSE`） | Apache-2.0 | `third_party/litehtml/src/gumbo/` | litehtml 的 HTML5 解析依赖（纯 C99，无外部依赖） | 未修改（仅移除 char_ref.rl/tag.in/visualc 等非构建文件） |

### MicroTeX 字体资源许可

`third_party/microtex/res/fonts/licences/` 保留了内置数学字体的原始许可文件：

- `Knuth_License.txt`：Computer Modern 系列（Donald E. Knuth；修改后须改用不同名称）
- `License_for_dsrom.txt`：dsrom 字体（可自由使用与分发；修改后不得改用 Knuth 为 Computer Modern 选择的字体名）
- `OFL.txt`：AMS Euler / msam / msbm 等字体（eufb10 / eufm10 / msam10 / msbm10 等），SIL Open Font License 1.1（允许随软件嵌入分发与销售；须保留版权与许可文本、不得单独出售字体、修改后不得使用保留字体名）

**商用合规注意：**
- 上游 MicroTeX 的 `res/greek/` 与 `res/cyrillic/` 字体包为 GNU GPLv3，已在本仓库整套删除且未编译/未分发；希腊字母改由 Computer Modern 符号（Knuth/dsrom 许可）提供，详见 `PATCHES.txt`。
- OFL 1.1 属于宽松字体许可，但若贵司法务白名单仅接受 MIT/BSD/Apache-2.0/zlib/CC0，请在发布前确认是否接受 OFL 字体，或替换 `res/fonts/maths/` 相关 TTF 并接受 `\mathbb`/Euler 字形变化。
- 分发时请确保上述许可文本随安装包/源码一并提供。

## 二、Qt 5.15.2 与 LGPLv3 合规提示（重要）

QingMo 使用 Qt 5.15.2（Core / Gui / Widgets / PrintSupport / Concurrent / Sql / Network / Test），Qt 官方提供 **LGPLv3 / GPLv3 / 商业许可** 三种授权方式。QingMo 当前以 **动态链接** 方式打包 Qt 动态库（Linux 便携包 `lib/`、`plugins/`；macOS 框架；Windows DLL）。

若以商用闭源方式销售 QingMo 而不购买 Qt 商业许可，需要自行满足 LGPLv3 对最终用户的分发义务，至少包括：

1. 随分发物提供 Qt 的版权声明与 LGPLv3 / GPLv3 许可文本（Qt 官方许可文本可从 https://www.qt.io/licensing 获取并随包附带）。
2. 明确告知用户 QingMo 使用了 Qt 动态库，并说明用户有权替换/重链接 Qt 库（动态链接的 `libQt5*.so`/DLL/框架本身满足可替换条件；不要静态链接 Qt）。
3. 不限制用户为调试/修改 Qt 而进行的反向工程（法律允许范围内）。
4. 若修改了 Qt 本身源码，需按 LGPLv3 公开修改部分源码；当前项目未修改 Qt 源码。
5. 其他 LGPLv3 条款（安装信息、有效技术保护措施限制等）以官方许可文本为准。

> 若目标市场对闭源商用合规要求严格，建议评估购买 Qt 商业许可，可同时免除上述 LGPLv3 义务。
>
> 当前 Linux 动态打包的 Qt 依赖还包括 ICU（Unicode 许可，宽松）及系统 X11/xcb 运行库（目标系统提供）。Linux 容器打包生成的 `qingmo-linux-x64/` 中 `lib/` 即 Qt 动态库，请随发行包附带本声明与 Qt 许可文本。

## 三、自研部分

除上表列出的组件外，QingMo 的应用源码、主题样式、离线 Mermaid 渲染器、代码块语法高亮器、图形界面与图标、以及本地历史/插件/集市/同步备份/知识图谱/静态站点导出/思维导图/视图模式/知识库增强等模块均为本项目自研（MIT，见仓库根 `LICENSE`）。未复制思源笔记（AGPL-3.0）等不兼容许可证项目的代码。

- **图标风格说明**：`src/ui/appicons.*` 与 `src/editor/tableactions.*` 中的图标几何采用 Lucide Icons（ISC 许可）式 24×24 单色线性网格与圆角描边语言作为风格参考，**全部路径/图形为 QingMo 原创重绘，未复制 Lucide 源码或 SVG 资产，也未随包分发 Lucide 文件**；如后续直接引入 Lucide 资产，需另行遵循 ISC 许可保留版权与许可声明。

## 四、动态打包的系统库与插件

- Linux 便携包：Qt 库、ICU、Qt 平台/图片格式/图标引擎/SQLite 驱动等插件（均随 Qt 分发，受 Qt 许可约束）；xcb/X11 运行库由目标系统提供。
- macOS：`macdeployqt` 随包框架（同 Qt 许可）。
- Windows：`windeployqt` 随包 DLL（同 Qt 许可）。
- 用户自行安装的第三方插件/模板（`.qingmo-plugin` / `.qingmo-template`）由用户或插件作者负责其内容与许可，QingMo 默认禁用新装入的第三方声明式插件并提供权限说明。
- 同步与备份的 Git 后端仅调用用户系统已安装的 `git` 可执行文件（GPLv2，仅作为独立进程外部工具调用，不随 QingMo 分发也不链接其代码）；WebDAV 与在线 HTTPS 模板集市使用 Qt Network 与目标系统提供的 SSL 运行库（如 OpenSSL，由系统/发行版提供，受其自身许可约束）；在线 HTTPS 集市默认关闭、仅手动触发，无遥测/Cookie/凭据。
