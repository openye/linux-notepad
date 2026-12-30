#!/usr/bin/env bash
# 打包 AppImage（自含 Qt5 + ICU56 + xcb 平台插件）
# 用法: ./scripts/make-appimage.sh   产物: dist/linux-notepad-<ver>-x86_64.AppImage
set -euo pipefail
cd "$(dirname "$0")/.."

QTDIR="${QTDIR:-$HOME/Qt/5.15.2/gcc_64}"
VER="$(grep -m1 'project(linux-notepad VERSION' CMakeLists.txt | sed 's/.*VERSION \([0-9.]*\).*/\1/')"
APP=linux-notepad
APPDIR=dist/AppDir
NAME="${APP}-${VER}-x86_64.AppImage"

[ -x build/$APP ] || { echo "先运行 ./build.sh"; exit 1; }
rm -rf "$APPDIR" "dist/$NAME"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/lib" "$APPDIR/usr/plugins/platforms" \
         "$APPDIR/usr/plugins/styles" "$APPDIR/usr/plugins/imageformats" \
         "$APPDIR/usr/share/applications"

cp build/$APP "$APPDIR/usr/bin/"

# 核心 Qt 库 + ICU（Qt 官方构建自带 icu56，系统版本不兼容必须带上）
for lib in libQt5Widgets libQt5Gui libQt5Core libQt5DBus libQt5XcbQpa \
           libQt5ServiceSupport libQt5EglFSDeviceIntegration \
           libicui18n libicuuc libicudata; do
  for f in "$QTDIR/lib/${lib}.so.5"*; do
    [ -e "$f" ] || [ -L "$f" ] || continue
    case "$f" in *.debug) continue;; esac
    cp -a "$f" "$APPDIR/usr/lib/"
  done
done
# xcb 依赖的第三方库（Qt 自带版本）
for lib in libxkbcommon-x11 libxkbcommon; do
  cp -a "$QTDIR/lib/${lib}.so"* "$APPDIR/usr/lib/" 2>/dev/null || true
done

for pf in libqxcb libqoffscreen libqminimal; do
  cp -a "$QTDIR/plugins/platforms/${pf}.so" "$APPDIR/usr/plugins/platforms/" 2>/dev/null || true
done
for p in "$QTDIR"/plugins/styles/* "$QTDIR"/plugins/imageformats/*; do
  cp -a "$p" "$APPDIR/usr/plugins/$(basename "$(dirname "$p")")/" 2>/dev/null || true
done

# AppRun
cat > "$APPDIR/AppRun" <<'EOF'
#!/usr/bin/env bash
HERE="$(dirname "$(readlink -f "$0")")"
export LD_LIBRARY_PATH="$HERE/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$HERE/usr/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
exec "$HERE/usr/bin/linux-notepad" "$@"
EOF
chmod +x "$APPDIR/AppRun"

# desktop + icon
cat > "$APPDIR/usr/share/applications/${APP}.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Linux Notepad
Comment=Notepad++-like text editor & log filter for Linux
Exec=linux-notepad %F
Icon=${APP}
Terminal=false
Categories=TextEditor;Development;
EOF
cp "$APPDIR/usr/share/applications/${APP}.desktop" "$APPDIR/${APP}.desktop"
if [ -f docs/icon.png ]; then
  cp docs/icon.png "$APPDIR/${APP}.png"
else
  convert -size 256x256 xc:none -fill '#f5f2e8' -stroke '#c8a038' -strokewidth 8 \
    -draw 'roundrectangle 32,32 224,224 24,24' \
    -stroke none -fill '#4878c8' \
    -draw 'rectangle 64,80 192,96' -draw 'rectangle 64,120 192,136' \
    -draw 'rectangle 64,160 152,176' "$APPDIR/${APP}.png"
fi

# 冒烟测试：清空环境跑 offscreen
env -u LD_LIBRARY_PATH -u QT_PLUGIN_PATH QT_QPA_PLATFORM=offscreen \
    "$APPDIR/AppRun" --help >/dev/null

appimagetool --version >/dev/null 2>&1 || { echo "需要 appimagetool（apt install appimagetool 或下载）"; exit 1; }
ARCH=x86_64 appimagetool "$APPDIR" "dist/$NAME" 2>&1 | tail -2
ls -la "dist/$NAME"
echo "测试: ./dist/$NAME --appimage-extract-and-run --help"
