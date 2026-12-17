#!/bin/bash
set -e
# 从便携目录构建 deepin 布局 deb（/opt/apps/<appid>/files/qingmo）
# 用法: make_deb.sh <bundle_dir> <out.deb> <packaging_src_dir>
BUNDLE="$1"
OUT="$2"
SRCS="$3"
APPID="${APPID:-com.qingmo.editor}"
VERSION="${VERSION:-0.1.0}"
DEB_VERSION="${DEB_VERSION:-${VERSION}-1}"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
DEST="$STAGE/opt/apps/$APPID"

[ -x "$BUNDLE/qingmo" ] || { echo "❌ bundle 内没有可执行 qingmo"; exit 1; }
[ -f "$SRCS/$APPID.desktop" ] || { echo "❌ 缺少 desktop 蓝本 $SRCS/$APPID.desktop"; exit 1; }
[ -f "$SRCS/$APPID.mime.xml" ] || { echo "❌ 缺少 MIME 定义 $SRCS/$APPID.mime.xml"; exit 1; }
[ -f "$SRCS/$APPID.png" ] || { echo "❌ 缺少图标 $SRCS/$APPID.png"; exit 1; }

mkdir -p "$DEST/files/qingmo" "$DEST/info" \
         "$DEST/entries/applications" \
         "$DEST/entries/mime/packages" \
         "$DEST/entries/icons/hicolor/256x256/apps" \
         "$STAGE/DEBIAN"

cp -a "$BUNDLE/." "$DEST/files/qingmo/"
chmod 755 "$DEST/files/qingmo/qingmo"
find "$DEST/files/qingmo" -name "*.so*" -type f -exec chmod 755 {} +

cp "$SRCS/$APPID.desktop" "$DEST/entries/applications/$APPID.desktop"
chmod 644 "$DEST/entries/applications/$APPID.desktop"
cp "$SRCS/$APPID.mime.xml" "$DEST/entries/mime/packages/$APPID.xml"
chmod 644 "$DEST/entries/mime/packages/$APPID.xml"
cp "$SRCS/$APPID.png" "$DEST/entries/icons/hicolor/256x256/apps/$APPID.png"

cat > "$STAGE/DEBIAN/control" <<EOF
Package: $APPID
Version: $DEB_VERSION
Section: editors
Priority: optional
Architecture: amd64
Depends: libc6 (>= 2.28), libstdc++6, libgcc1 | libgcc-s1, libx11-6, libxext6, libxrandr2, libxi6, libxcursor1, libx11-xcb1, libxkbcommon0, libxkbcommon-x11-0, libxcb1, libxcb-icccm4, libxcb-image0, libxcb-keysyms1, libxcb-render-util0, libxcb-shape0, libxcb-shm0, libxcb-util1 | libxcb-util0, libxcb-render0, libxcb-xfixes0, libxcb-randr0, libxcb-sync1, libxcb-xkb1, libxcb-xinerama0, libice6, libsm6, libfontconfig1, libfreetype6, libglib2.0-0, libdbus-1-3, libgl1, libegl1, libcups2
Recommends: xdg-utils, shared-mime-info
Installed-Size: $(du -sk "$DEST" | cut -f1)
Maintainer: QingMo Developers <qingmo@localhost>
Description: QingMo - lightweight cross-platform Markdown editor
 QingMo (青墨) is a lightweight Markdown editor written in C++17 with
 Qt 5.15 Widgets and md4c. It provides live preview, GFM tables and
 task lists, outline, file tree, find and light/dark themes.
EOF

cat > "$STAGE/DEBIAN/postinst" <<'POST_EOF'
#!/bin/bash
APPID=__APPID__
mkdir -p /usr/share/applications /usr/bin /usr/share/icons/hicolor/256x256/apps /usr/share/mime/packages
ln -sfn /opt/apps/$APPID/entries/applications/$APPID.desktop /usr/share/applications/$APPID.desktop
ln -sfn /opt/apps/$APPID/files/qingmo/qingmo /usr/bin/qingmo
cp -f /opt/apps/$APPID/entries/icons/hicolor/256x256/apps/$APPID.png /usr/share/icons/hicolor/256x256/apps/$APPID.png 2>/dev/null || true
cp -f /opt/apps/$APPID/entries/mime/packages/$APPID.xml /usr/share/mime/packages/$APPID.xml 2>/dev/null || true
gtk-update-icon-cache -f -t /usr/share/icons/hicolor 2>/dev/null || true
update-mime-database /usr/share/mime 2>/dev/null || true
update-desktop-database /usr/share/applications 2>/dev/null || true
U="${SUDO_USER:-}"
if [ -n "$U" ] && [ -d "/home/$U" ]; then
  H="/home/$U"
  mkdir -p "$H/.local/share/icons/hicolor/256x256/apps"
  cp -f /opt/apps/$APPID/entries/icons/hicolor/256x256/apps/$APPID.png "$H/.local/share/icons/hicolor/256x256/apps/$APPID.png" 2>/dev/null || true
  chown -R "$U:$U" "$H/.local/share/icons/hicolor" 2>/dev/null || true
  gtk-update-icon-cache -f "$H/.local/share/icons/hicolor" 2>/dev/null || true
  if command -v xdg-mime >/dev/null 2>&1; then
    su - "$U" -c "xdg-mime default $APPID.desktop text/markdown text/x-markdown application/x-markdown" 2>/dev/null || true
  fi
fi
exit 0
POST_EOF

cat > "$STAGE/DEBIAN/prerm" <<'PRERM_EOF'
#!/bin/bash
APPID=__APPID__
rm -f /usr/share/applications/$APPID.desktop /usr/bin/qingmo
rm -f /usr/share/icons/hicolor/256x256/apps/$APPID.png
rm -f /usr/share/mime/packages/$APPID.xml
gtk-update-icon-cache -f -t /usr/share/icons/hicolor 2>/dev/null || true
update-mime-database /usr/share/mime 2>/dev/null || true
update-desktop-database /usr/share/applications 2>/dev/null || true
exit 0
PRERM_EOF

cat > "$STAGE/DEBIAN/postrm" <<'POSTRM_EOF'
#!/bin/bash
update-mime-database /usr/share/mime 2>/dev/null || true
update-desktop-database /usr/share/applications 2>/dev/null || true
exit 0
POSTRM_EOF

chmod 755 "$STAGE/DEBIAN/postinst" "$STAGE/DEBIAN/prerm" "$STAGE/DEBIAN/postrm"
sed -i "s/__APPID__/$APPID/g" "$STAGE/DEBIAN/postinst" "$STAGE/DEBIAN/prerm"
(cd "$STAGE" && find opt -type f -print0 | sort -z | xargs -0 md5sum > DEBIAN/md5sums)
dpkg-deb -b --root-owner-group "$STAGE" "$OUT" > /dev/null
echo "✅ deb 生成: $OUT ($(du -h "$OUT" | cut -f1))"
