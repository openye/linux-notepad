#!/usr/bin/env bash
# 打包 DEB（自含 Qt5 库，安装到 /opt/linux-notepad，任意 x86_64 Debian 系可装可跑）
# 用法: ./scripts/make-deb.sh   产物: dist/linux-notepad_<ver>_amd64.deb
set -euo pipefail
cd "$(dirname "$0")/.."

QTDIR="${QTDIR:-$HOME/Qt/5.15.2/gcc_64}"
VER="$(grep -m1 'project(linux-notepad VERSION' CMakeLists.txt | sed 's/.*VERSION \([0-9.]*\).*/\1/')"
APP=linux-notepad
PKG="dist/debpkg"
DEB="dist/${APP}_${VER}_amd64.deb"

[ -x build/$APP ] || { echo "先运行 ./build.sh"; exit 1; }
command -v dpkg-deb >/dev/null || { echo "需要 dpkg-deb"; exit 1; }

rm -rf "$PKG" "$DEB"
mkdir -p "$PKG/DEBIAN" \
         "$PKG/opt/$APP/bin" "$PKG/opt/$APP/lib" "$PKG/opt/$APP/plugins" \
         "$PKG/usr/bin" "$PKG/usr/share/applications" \
         "$PKG/usr/share/icons/hicolor/256x256/apps" \
         "$PKG/usr/share/doc/$APP"

cp build/$APP "$PKG/opt/$APP/bin/"

# Qt 运行库（排除 .debug）+ ICU56（Qt 官方构建自带，系统版本不兼容）
for lib in libQt5Widgets libQt5Gui libQt5Core libQt5DBus libQt5XcbQpa \
           libQt5ServiceSupport libicui18n libicuuc libicudata; do
  for f in "$QTDIR/lib/${lib}.so.5"*; do
    [ -e "$f" ] || [ -L "$f" ] || continue
    case "$f" in *.debug) continue;; esac
    cp -a "$f" "$PKG/opt/$APP/lib/"
  done
done
mkdir -p "$PKG/opt/$APP/plugins/platforms"
for pf in libqxcb libqoffscreen libqminimal; do
  cp -a "$QTDIR/plugins/platforms/${pf}.so" "$PKG/opt/$APP/plugins/platforms/" 2>/dev/null || true
done
cp -a "$QTDIR/plugins/styles" "$PKG/opt/$APP/plugins/" 2>/dev/null || true
cp -a "$QTDIR/plugins/imageformats" "$PKG/opt/$APP/plugins/" 2>/dev/null || true

# 启动器
cat > "$PKG/opt/$APP/run.sh" <<'EOF'
#!/usr/bin/env bash
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
export LD_LIBRARY_PATH="$HERE/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$HERE/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
exec "$HERE/bin/linux-notepad" "$@"
EOF
chmod +x "$PKG/opt/$APP/run.sh"
ln -s "/opt/$APP/run.sh" "$PKG/usr/bin/$APP"   # 必须绝对路径：相对 ../opt 从 /usr/bin 解析会指向 /usr/opt

# desktop + icon + docs
cat > "$PKG/usr/share/applications/$APP.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Linux Notepad
Comment=Notepad++-like text editor & log filter
Exec=$APP %F
Icon=$APP
Terminal=false
Categories=TextEditor;Development;
EOF
cp docs/icon.png "$PKG/usr/share/icons/hicolor/256x256/apps/$APP.png"
cp README.md CHANGELOG.md "$PKG/usr/share/doc/$APP/"
cp LICENSE "$PKG/usr/share/doc/$APP/copyright"
gzip -9n "$PKG/usr/share/doc/$APP/README.md" \
         "$PKG/usr/share/doc/$APP/CHANGELOG.md" 2>/dev/null || true

cat > "$PKG/DEBIAN/control" <<EOF
Package: $APP
Version: $VER
Section: editors
Priority: optional
Architecture: amd64
Depends: libxcb1, libx11-6, libgl1 | libgl1-mesa-glx, libfontconfig1, libfreetype6, libglib2.0-0t64 | libglib2.0-0
Maintainer: kaifang.ye <openye@users.noreply.github.com>
Homepage: https://github.com/openye/linux-notepad
Description: Notepad++-like text editor & log filter for Linux
 Accumulating search sessions (results never overwritten), per-capture-group
 colors, custom-color word highlights, editable filter views, mmap big-file
 viewer (200MB log at ~120MB RSS), search history. Qt5 bundled (self-contained).
EOF

dpkg-deb --build --root-owner-group "$PKG" "$DEB"
dpkg-deb --info "$DEB" | head -8
ls -la "$DEB"
