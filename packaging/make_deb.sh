#!/bin/bash
set -e
# 从便携目录构建标准 Debian /usr 布局 deb：
#   /usr/bin/qingmo -> ../lib/qingmo/qingmo（自包含运行目录：qingmo + lib/ + plugins/ + qt.conf + examples）
#   /usr/share/applications、/usr/share/mime/packages、/usr/share/icons、/usr/share/doc
# 用法: make_deb.sh <bundle_dir> <out.deb> <packaging_src_dir>
BUNDLE="$1"
OUT="$2"
SRCS="$3"
APPID="${APPID:-com.qingmo.editor}"
VERSION="${VERSION:-0.1.0}"
DEB_VERSION="${DEB_VERSION:-${VERSION}-1}"
DEB_ARCH="${DEB_ARCH:-amd64}"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
LIBDIR="$STAGE/usr/lib/qingmo"
DOCDIR="$STAGE/usr/share/doc/$APPID"

[ -x "$BUNDLE/qingmo" ] || { echo "❌ bundle 内没有可执行 qingmo"; exit 1; }
[ -f "$SRCS/$APPID.desktop" ] || { echo "❌ 缺少 desktop 蓝本 $SRCS/$APPID.desktop"; exit 1; }
[ -f "$SRCS/$APPID.mime.xml" ] || { echo "❌ 缺少 MIME 定义 $SRCS/$APPID.mime.xml"; exit 1; }
[ -f "$SRCS/$APPID.png" ] || { echo "❌ 缺少图标 $SRCS/$APPID.png"; exit 1; }

mkdir -p "$LIBDIR" "$DOCDIR" \
         "$STAGE/usr/bin" \
         "$STAGE/usr/share/applications" \
         "$STAGE/usr/share/mime/packages" \
         "$STAGE/usr/share/icons/hicolor/256x256/apps" \
         "$STAGE/DEBIAN"

# 自包含运行目录：保持便携包内的相对布局（RPATH=$ORIGIN/lib、qt.conf Prefix=.），
# 通过 /usr/bin/qingmo 软链接启动时 Qt 以真实可执行路径定位 lib/ 与 plugins/。
cp -a "$BUNDLE/qingmo" "$LIBDIR/qingmo"
chmod 755 "$LIBDIR/qingmo"
for dir in lib plugins translations examples qingmo-plugins; do
    if [ -d "$BUNDLE/$dir" ]; then
        cp -a "$BUNDLE/$dir" "$LIBDIR/$dir"
    fi
done
if [ -f "$BUNDLE/qt.conf" ]; then
    cp -a "$BUNDLE/qt.conf" "$LIBDIR/qt.conf"
fi
find "$LIBDIR" -name "*.so*" -type f -exec chmod 755 {} +

# 文档放入标准 doc 目录
for doc in README.md LICENSE THIRD_PARTY_NOTICES.md; do
    if [ -f "$BUNDLE/$doc" ]; then
        cp -f "$BUNDLE/$doc" "$DOCDIR/$doc"
    fi
done

# 可执行入口：相对软链接，便于在打包暂存目录或临时根目录直接校验
ln -s ../lib/qingmo/qingmo "$STAGE/usr/bin/qingmo"

# 桌面入口：统一使用 /usr/bin/qingmo
awk '/^Exec=/{ print "Exec=/usr/bin/qingmo %F"; next } { print }' \
    "$SRCS/$APPID.desktop" > "$STAGE/usr/share/applications/$APPID.desktop"
chmod 644 "$STAGE/usr/share/applications/$APPID.desktop"
cp "$SRCS/$APPID.mime.xml" "$STAGE/usr/share/mime/packages/$APPID.xml"
chmod 644 "$STAGE/usr/share/mime/packages/$APPID.xml"
cp "$SRCS/$APPID.png" "$STAGE/usr/share/icons/hicolor/256x256/apps/$APPID.png"
chmod 644 "$STAGE/usr/share/icons/hicolor/256x256/apps/$APPID.png"

cat > "$STAGE/DEBIAN/control" <<EOF
Package: $APPID
Version: $DEB_VERSION
Section: editors
Priority: optional
Architecture: $DEB_ARCH
Depends: libc6 (>= 2.28), libstdc++6, libgcc1 | libgcc-s1, libx11-6, libxext6, libxrandr2, libxi6, libxcursor1, libx11-xcb1, libxkbcommon0, libxkbcommon-x11-0, libxcb1, libxcb-icccm4, libxcb-image0, libxcb-keysyms1, libxcb-render-util0, libxcb-shape0, libxcb-shm0, libxcb-util1 | libxcb-util0, libxcb-render0, libxcb-xfixes0, libxcb-randr0, libxcb-sync1, libxcb-xkb1, libxcb-xinerama0, libice6, libsm6, libfontconfig1, libfreetype6, libglib2.0-0, libdbus-1-3, libgl1, libegl1, libcups2
Recommends: xdg-utils, shared-mime-info
Installed-Size: $(du -sk "$STAGE/usr" | cut -f1)
Maintainer: QingMo Developers <qingmo@localhost>
Description: QingMo - lightweight cross-platform Markdown editor
 QingMo (青墨) is a lightweight Markdown editor written in C++17 with
 Qt 5.15 Widgets and md4c. It provides live preview, GFM tables and
 task lists, outline, file tree, find and light/dark themes.
EOF

cat > "$STAGE/DEBIAN/postinst" <<'POST_EOF'
#!/bin/bash
APPID=__APPID__
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -f -t /usr/share/icons/hicolor 2>/dev/null || true
fi
if command -v update-mime-database >/dev/null 2>&1; then
  update-mime-database /usr/share/mime 2>/dev/null || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database /usr/share/applications 2>/dev/null || true
fi
U="${SUDO_USER:-}"
if [ -n "$U" ] && [ -d "/home/$U" ] && command -v xdg-mime >/dev/null 2>&1; then
  su - "$U" -c "xdg-mime default $APPID.desktop text/markdown text/x-markdown application/x-markdown" 2>/dev/null || true
fi
exit 0
POST_EOF

cat > "$STAGE/DEBIAN/postrm" <<'POSTRM_EOF'
#!/bin/bash
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -f -t /usr/share/icons/hicolor 2>/dev/null || true
fi
if command -v update-mime-database >/dev/null 2>&1; then
  update-mime-database /usr/share/mime 2>/dev/null || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
  update-desktop-database /usr/share/applications 2>/dev/null || true
fi
exit 0
POSTRM_EOF

chmod 755 "$STAGE" "$STAGE/DEBIAN/postinst" "$STAGE/DEBIAN/postrm"
sed -i "s/__APPID__/$APPID/g" "$STAGE/DEBIAN/postinst"
(cd "$STAGE" && find usr -type f -print0 | sort -z | xargs -0 md5sum > DEBIAN/md5sums)
dpkg-deb -b --root-owner-group "$STAGE" "$OUT" > /dev/null
echo "✅ deb 生成: $OUT ($(du -h "$OUT" | cut -f1))"
