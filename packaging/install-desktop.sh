#!/bin/bash
set -e
# 为便携版 QingMo 注册当前用户的桌面入口与 Markdown 文件关联（无需 root）
# 用法: ./install-desktop.sh [--uninstall]
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APPID="com.qingmo.editor"
BIN="$SELF_DIR/qingmo"
DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
APPLICATIONS_DIR="$DATA_HOME/applications"
MIME_DIR="$DATA_HOME/mime/packages"
ICON_DIR="$DATA_HOME/icons/hicolor/256x256/apps"
DESKTOP_FILE="$APPLICATIONS_DIR/$APPID.desktop"
MIME_FILE="$MIME_DIR/$APPID.xml"
ICON_FILE="$ICON_DIR/$APPID.png"

refresh_caches() {
    if command -v update-mime-database >/dev/null 2>&1; then
        update-mime-database "$DATA_HOME/mime" >/dev/null 2>&1 || true
    fi
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database "$APPLICATIONS_DIR" >/dev/null 2>&1 || true
    fi
    if command -v gtk-update-icon-cache >/dev/null 2>&1; then
        gtk-update-icon-cache -f -t "$DATA_HOME/icons/hicolor" >/dev/null 2>&1 || true
    fi
}

if [ "${1:-}" = "--uninstall" ]; then
    rm -f "$DESKTOP_FILE" "$MIME_FILE" "$ICON_FILE"
    refresh_caches
    echo "已移除当前用户的 QingMo 桌面入口与 Markdown 文件关联"
    exit 0
fi

[ -x "$BIN" ] || { echo "❌ 未找到可执行文件 $BIN"; exit 1; }
SRC_DESKTOP="$SELF_DIR/share/applications/$APPID.desktop"
SRC_MIME="$SELF_DIR/share/mime/packages/$APPID.xml"
SRC_ICON="$SELF_DIR/share/icons/hicolor/256x256/apps/$APPID.png"
[ -f "$SRC_DESKTOP" ] || { echo "❌ 缺少桌面蓝本 $SRC_DESKTOP"; exit 1; }
[ -f "$SRC_MIME" ] || { echo "❌ 缺少 MIME 定义 $SRC_MIME"; exit 1; }
[ -f "$SRC_ICON" ] || { echo "❌ 缺少图标 $SRC_ICON"; exit 1; }

mkdir -p "$APPLICATIONS_DIR" "$MIME_DIR" "$ICON_DIR"
# 用便携包实际路径替换桌面蓝本中的 Exec（蓝本默认指向 deb 的 /usr/bin/qingmo）
awk -v bin="$BIN" '/^Exec=/{ print "Exec=\"" bin "\" %F"; next } { print }' "$SRC_DESKTOP" > "$DESKTOP_FILE"
chmod 644 "$DESKTOP_FILE"
cp -f "$SRC_MIME" "$MIME_FILE"
chmod 644 "$MIME_FILE"
cp -f "$SRC_ICON" "$ICON_FILE"
chmod 644 "$ICON_FILE"
refresh_caches
if command -v xdg-mime >/dev/null 2>&1; then
    xdg-mime default "$APPID.desktop" text/markdown text/x-markdown application/x-markdown >/dev/null 2>&1 || true
fi
echo "✅ 已为当前用户注册桌面入口与 Markdown 文件关联：$DESKTOP_FILE"
echo "   若菜单未立即刷新，请重新登录或执行 update-desktop-database \"$APPLICATIONS_DIR\""
