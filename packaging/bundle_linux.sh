#!/bin/bash
set -e
# 组装 Linux 便携目录：qingmo 可执行文件 + lib/（Qt/ICU）+ plugins/ + qt.conf
# 用法: bundle_linux.sh <build_dir> <qt_prefix> <out_dir> [smoke_markdown]
BUILD_DIR="$1"
QT="$2"
OUT="$3"
SMOKE_MD="${4:-}"
APPID="${APPID:-com.qingmo.editor}"

[ -x "$BUILD_DIR/QingMo" ] || { echo "❌ 未找到可执行文件 $BUILD_DIR/QingMo"; exit 1; }
[ -d "$QT/lib" ] || { echo "❌ 未找到 Qt 前缀 $QT"; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT/lib" "$OUT/plugins"

# 可选：随包附带 Qt 标准对话框中文翻译（Qt 发行包提供 qtbase_zh_CN.qm 时）
if [ -f "$QT/translations/qtbase_zh_CN.qm" ]; then
    mkdir -p "$OUT/translations"
    cp -f "$QT/translations/qtbase_zh_CN.qm" "$OUT/translations/qtbase_zh_CN.qm"
fi

# 复制示例内置插件（如存在）：便携包通过 qingmo-plugins/ 提供只读内置插件
PACKAGING_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$PACKAGING_DIR/.."
if [ -d "$REPO_DIR/examples/plugins" ]; then
    mkdir -p "$OUT/qingmo-plugins"
    for plugin_dir in "$REPO_DIR/examples/plugins"/*/; do
        [ -d "$plugin_dir" ] || continue
        cp -R "$plugin_dir" "$OUT/qingmo-plugins/$(basename "$plugin_dir")"
    done
fi

# 随包附带许可声明、说明与示例文档（商用分发合规）
for doc in README.md LICENSE THIRD_PARTY_NOTICES.md; do
    [ -f "$REPO_DIR/$doc" ] && cp -f "$REPO_DIR/$doc" "$OUT/$doc"
done
if [ -d "$REPO_DIR/examples" ]; then
    mkdir -p "$OUT/examples"
    for ex in welcome.md diagrams.md; do
        [ -f "$REPO_DIR/examples/$ex" ] && cp -f "$REPO_DIR/examples/$ex" "$OUT/examples/$ex"
    done
fi

# 直接用构建产物并改写 RPATH（兼容 buster 的 CMake 3.13，不支持 cmake --install）
cp -f "$BUILD_DIR/QingMo" "$OUT/qingmo"
chmod 755 "$OUT/qingmo"
patchelf --set-rpath '$ORIGIN/lib' "$OUT/qingmo"

# 复制运行所需插件（只挑必要类别，控制体积）
PLUGINS="$QT/plugins"
copy_plugin() {
    local src="$1" rel dest
    [ -f "$src" ] || return 0
    rel="${src#"$PLUGINS"/}"
    dest="$OUT/plugins/$(dirname "$rel")"
    mkdir -p "$dest"
    cp -Lf "$src" "$dest/$(basename "$rel")"
}
for name in libqxcb.so libqoffscreen.so libqminimal.so; do
    copy_plugin "$PLUGINS/platforms/$name"
done
for src in "$PLUGINS"/xcbglintegrations/*.so \
           "$PLUGINS"/platforminputcontexts/*.so \
           "$PLUGINS"/imageformats/*.so \
           "$PLUGINS"/iconengines/*.so \
           "$PLUGINS"/styles/*.so; do
    copy_plugin "$src"
done
# SQLite 驱动（知识库历史版本/数据库视图使用 Qt5::Sql）；libqsqlite 内嵌 sqlite，不依赖系统 libsqlite3
for name in libqsqlite.so; do
    copy_plugin "$PLUGINS/sqldrivers/$name"
done
[ -f "$OUT/plugins/sqldrivers/libqsqlite.so" ] || { echo "❌ 缺少 SQLite 驱动插件 libqsqlite.so"; exit 1; }

# 收集 Qt 目录下的依赖库（Qt5*.so* / libicu*.so* 等）
copy_qt_deps() {
    local f lib
    for f in "$@"; do
        [ -f "$f" ] || continue
        while read -r lib; do
            case "$lib" in
                "$QT"/*)
                    cp -Lf "$lib" "$OUT/lib/$(basename "$lib")"
                    ;;
            esac
        done < <(LD_LIBRARY_PATH="$QT/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ldd "$f" 2>/dev/null | awk '{print $3}')
    done
    # 保留可执行权限（部分 .so 默认 644 也能加载，统一 755 便于排查）
    find "$OUT/lib" -type f -name '*.so*' -exec chmod 755 {} +
}

mapfile -t plugin_files < <(find "$OUT/plugins" -type f -name '*.so')
copy_qt_deps "$OUT/qingmo" "${plugin_files[@]}"
# 二次扫描：被拷入的库自身可能还依赖其他 Qt 库（ldd 已递归列出，这里兜底）
mapfile -t lib_files < <(find "$OUT/lib" -type f -name '*.so*')
copy_qt_deps "${lib_files[@]}"

# 单实例转发依赖 Qt5::Network（由 ldd 自动收集），确认确实进入便携包
if ! ls "$OUT/lib"/libQt5Network.so* >/dev/null 2>&1; then
    echo "❌ 便携包缺少 libQt5Network.so*（单实例转发依赖）"; exit 1
fi

# 统一改写 RPATH：lib/ 内库互相用 $ORIGIN，插件相对定位到 bundle/lib
# （这样即使不使用 LD_LIBRARY_PATH，库之间也能独立解析依赖；也便于静态核对）
find "$OUT/lib" -type f -name '*.so*' -exec patchelf --set-rpath '$ORIGIN' {} +
find "$OUT/plugins" -type f -name '*.so' -exec patchelf --set-rpath '$ORIGIN/../../lib' {} +

# qt.conf：插件目录固定在 bundle/plugins（系统插件路径由程序在 Linux 下补充）
cat > "$OUT/qt.conf" <<'EOF'
[Paths]
Prefix = .
Plugins = plugins
EOF

# 桌面入口 / MIME 定义 / 图标 + 用户级注册脚本（便携包无需 root 即可注册文件关联）
PACKAGING_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
for f in "$PACKAGING_DIR/$APPID.desktop" "$PACKAGING_DIR/$APPID.mime.xml" "$PACKAGING_DIR/$APPID.png" "$PACKAGING_DIR/install-desktop.sh"; do
    [ -f "$f" ] || { echo "❌ 缺少打包资源 $f"; exit 1; }
done
mkdir -p "$OUT/share/applications" "$OUT/share/mime/packages" "$OUT/share/icons/hicolor/256x256/apps"
cp -f "$PACKAGING_DIR/$APPID.desktop" "$OUT/share/applications/$APPID.desktop"
cp -f "$PACKAGING_DIR/$APPID.mime.xml" "$OUT/share/mime/packages/$APPID.xml"
cp -f "$PACKAGING_DIR/$APPID.png" "$OUT/share/icons/hicolor/256x256/apps/$APPID.png"
cp -f "$PACKAGING_DIR/install-desktop.sh" "$OUT/install-desktop.sh"
chmod 755 "$OUT/install-desktop.sh"

# 静态核对：可执行文件靠 RPATH=$ORIGIN/lib 解析；插件由已加载的主程序库提供 Qt 依赖
if env -u LD_LIBRARY_PATH ldd "$OUT/qingmo" 2>&1 | grep -q "not found"; then
    echo "❌ 可执行文件存在缺失依赖:"; env -u LD_LIBRARY_PATH ldd "$OUT/qingmo" | grep "not found"; exit 1
fi
# 容器内没有 X11/xcb 运行库（由目标系统提供，deb 的 Depends 已声明），这里只核对 Qt/ICU 依赖是否齐全
for p in "${plugin_files[@]}"; do
    missing="$(LD_LIBRARY_PATH="$OUT/lib" ldd "$p" 2>&1 | grep "not found" | grep -E 'libQt5|libicu' || true)"
    if [ -n "$missing" ]; then
        echo "❌ 插件缺少 Qt 依赖: $p"; echo "$missing"; exit 1
    fi
done

# 冒烟测试（无 X 环境下用 offscreen）
if [ -n "$SMOKE_MD" ] && [ -f "$SMOKE_MD" ]; then
    HOME_TMP="$(mktemp -d)"
    HOME="$HOME_TMP" XDG_CONFIG_HOME="$HOME_TMP/.config" QT_QPA_PLATFORM=offscreen \
        "$OUT/qingmo" --smoke-test "$SMOKE_MD"
    rm -rf "$HOME_TMP"
    echo "✅ 便携目录冒烟测试通过"
fi

echo "✅ 便携目录: $OUT ($(du -sh "$OUT" | cut -f1))"
