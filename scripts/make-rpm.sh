#!/usr/bin/env bash
# 打包 RPM（自带 Qt5 库，经 fedora 容器 rpmbuild；宿主有 rpmbuild 则直接用）
# 用法: ./scripts/make-rpm.sh   产物: dist/linux-notepad-<ver>-1.x86_64.rpm
set -euo pipefail
cd "$(dirname "$0")/.."

QTDIR="${QTDIR:-$HOME/Qt/5.15.2/gcc_64}"
VER="$(grep -m1 'project(linux-notepad VERSION' CMakeLists.txt | sed 's/.*VERSION \([0-9.]*\).*/\1/')"
APP=linux-notepad
BUNDLE="dist/rpmbuild-tmp/${APP}-${VER}-bundle"

[ -x build/$APP ] || { echo "先运行 ./build.sh"; exit 1; }

# ---- 组装 bundle（与 deb 相同的自带库布局）----
rm -rf dist/rpmbuild-tmp
mkdir -p "$BUNDLE"/{bin,lib,plugins/platforms,desktop,icon}
cp build/$APP "$BUNDLE/bin/"
for lib in libQt5Widgets libQt5Gui libQt5Core libQt5DBus libQt5XcbQpa \
           libQt5ServiceSupport libicui18n libicuuc libicudata; do
  for f in "$QTDIR/lib/${lib}.so.5"*; do
    [ -e "$f" ] || [ -L "$f" ] || continue
    case "$f" in *.debug) continue;; esac
    cp -a "$f" "$BUNDLE/lib/"
  done
done
for pf in libqxcb libqoffscreen libqminimal; do
  cp -a "$QTDIR/plugins/platforms/${pf}.so" "$BUNDLE/plugins/platforms/" 2>/dev/null || true
done
cp -a "$QTDIR/plugins/styles" "$BUNDLE/plugins/" 2>/dev/null || true
cp -a "$QTDIR/plugins/imageformats" "$BUNDLE/plugins/" 2>/dev/null || true
cat > "$BUNDLE/run.sh" <<'EOF'
#!/usr/bin/env bash
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
export LD_LIBRARY_PATH="$HERE/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$HERE/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
exec "$HERE/bin/linux-notepad" "$@"
EOF
chmod +x "$BUNDLE/run.sh"
cat > "$BUNDLE/desktop/$APP.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Linux Notepad
Comment=Notepad++-like text editor & log filter
Exec=$APP %F
Icon=$APP
Terminal=false
Categories=TextEditor;Development;
EOF
cp docs/icon.png "$BUNDLE/icon/$APP.png"
cp README.md CHANGELOG.md LICENSE "$BUNDLE/"

tar czf "dist/rpmbuild-tmp/${APP}-${VER}-bundle.tar.gz" \
    -C dist/rpmbuild-tmp "${APP}-${VER}-bundle"
# spec 的 Version 动态注入（避免与 tarball 目录名不匹配导致 %prep 失败）
sed "s/^Version:.*/Version:        $VER/" scripts/$APP.spec > "dist/rpmbuild-tmp/$APP.spec"

# ---- rpmbuild：宿主优先，否则 fedora 容器 ----
SPEC="$(pwd)/dist/rpmbuild-tmp/$APP.spec"   # 已注入版本号的副本
TARBALL="$(pwd)/dist/rpmbuild-tmp/${APP}-${VER}-bundle.tar.gz"
OUTDIR="$(pwd)/dist"

if command -v rpmbuild >/dev/null; then
  TOP="$(mktemp -d)"; mkdir -p "$TOP"/{SOURCES,SPECS,RPMS,BUILD}
  cp "$TARBALL" "$TOP/SOURCES/"; cp "$SPEC" "$TOP/SPECS/"
  rpmbuild --define "_topdir $TOP" -bb "$TOP/SPECS/$APP.spec" >/dev/null
  find "$TOP/RPMS" -name '*.rpm' -exec cp -t "$OUTDIR" {} +
  rm -rf "$TOP"
elif command -v docker >/dev/null; then
  # 国内网络下 fedora 官方源极慢，切阿里云镜像
  REPOFILE="$(mktemp)"
  cat > "$REPOFILE" <<'EOF'
[main]
cachedir=/var/cache/dnf
keepcache=0
exactarch=1
best=True
[fedora]
name=Fedora base - Aliyun
baseurl=https://mirrors.aliyun.com/fedora/releases/40/Everything/x86_64/os/
enabled=1
gpgcheck=0
[updates]
name=Fedora updates - Aliyun
baseurl=https://mirrors.aliyun.com/fedora/updates/40/Everything/x86_64/
enabled=1
gpgcheck=0
EOF
  docker run --rm -v "$REPOFILE:/etc/dnf/dnf.conf:ro" \
    -v "$(pwd)/dist/rpmbuild-tmp:/work" fedora:40 bash -c "
      rm -f /etc/yum.repos.d/*
      dnf -qy install rpm-build patchelf >/dev/null
      mkdir -p /root/rpmbuild/{SOURCES,SPECS,BUILD,RPMS}
      cp /work/*.tar.gz /root/rpmbuild/SOURCES/
      cp /work/$APP.spec /root/rpmbuild/SPECS/
      rpmbuild -bb /root/rpmbuild/SPECS/$APP.spec > /work/rpmbuild.log 2>&1 || { tail -20 /work/rpmbuild.log; exit 1; }
      find /root/rpmbuild/RPMS -name '*.rpm' -exec cp -t /work {} +
    "
  rm -f "$REPOFILE"
  cp dist/rpmbuild-tmp/*.rpm "$OUTDIR/"
else
  echo "需要 rpmbuild 或 docker"; exit 1
fi

ls -la "$OUTDIR"/*.rpm
echo "测试: rpm -qpl $OUTDIR/*.rpm | head"
