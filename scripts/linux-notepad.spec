%global appname linux-notepad
%global privatedir /opt/%{appname}
Name:           %{appname}
Version:        0.1.0
Release:        1%{?dist}
Summary:        Notepad++-like text editor & log filter for Linux
License:        GPLv3+
URL:            https://github.com/openye/linux-notepad
Source0:        %{appname}-%{version}-bundle.tar.gz
BuildArch:      x86_64
# Bundles Qt5/ICU under the private dir; skip auto dependency probing
AutoReqProv:    no
BuildRequires:  patchelf
Requires:       glibc, glib2, libxcb, libX11, mesa-libGL, fontconfig, freetype

%description
A Notepad++-like editor and log filter for Linux, built with Qt 5.
Accumulating search sessions (results never overwritten), per-capture-group
colors, custom-color word highlights that survive edits, editable filter
views, and an mmap-based big-file viewer (200 MB log at ~120 MB RSS).
This package bundles its Qt runtime under %{privatedir}.

%prep
%setup -q -n %{appname}-%{version}-bundle

%install
install -d %{buildroot}%{privatedir} %{buildroot}%{_bindir} \
         %{buildroot}%{_datadir}/applications \
         %{buildroot}%{_datadir}/icons/hicolor/256x256/apps \
         %{buildroot}%{_docdir}/%{appname}
cp -a bin lib plugins run.sh %{buildroot}%{privatedir}/
# Strip build-machine RPATHs (rpmbuild check-rpaths QA) and set relocatable one
find %{buildroot}%{privatedir}/lib -name '*.so*' -exec patchelf --remove-rpath {} \;
patchelf --set-rpath '$ORIGIN/../lib' %{buildroot}%{privatedir}/bin/%{appname}
ln -sf %{privatedir}/run.sh %{buildroot}%{_bindir}/%{appname}
cp desktop/%{appname}.desktop %{buildroot}%{_datadir}/applications/
cp icon/%{appname}.png %{buildroot}%{_datadir}/icons/hicolor/256x256/apps/
cp README.md CHANGELOG.md LICENSE %{buildroot}%{_docdir}/%{appname}/

%post
touch --no-create %{_datadir}/icons/hicolor &>/dev/null ||
gtk-update-icon-cache -q -f %{_datadir}/icons/hicolor &>/dev/null || :

%files
%defattr(-,root,root,-)
%{privatedir}
%{_bindir}/%{appname}
%{_datadir}/applications/%{appname}.desktop
%{_datadir}/icons/hicolor/256x256/apps/%{appname}.png
%doc %{_docdir}/%{appname}

%changelog
* Wed Dec 30 2026 kaifang.ye - 0.1.0-1
- First packaged release: sessions tree, group colors, filter views,
  big-file LogView, word highlights, search history.
