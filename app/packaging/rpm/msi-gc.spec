Name:           msi-gc
Version:        0.1.0
Release:        1%{?dist}
Summary:        Native Linux control panel for MSI gaming PCs
License:        MIT
URL:            https://github.com/Vezkk/msi-gaming-center-linux
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  cargo rust qt6-qtbase-devel qt6-qttools-devel
Requires:       polkit qt6-qtbase

%description
Native Linux control panel for MSI gaming PCs — LEDs, HDD activity LED,
and fan curves over Super-IO with zero-prompt Polkit desktop authorization.

%prep
%autosetup

%build
cd app
cargo build --release --locked
mkdir -p gui/build && cd gui/build
qmake6 ../msi-gc-gui.pro
%{__make} %{?_smp_mflags}

%install
mkdir -p %{buildroot}%{_bindir}
mkdir -p %{buildroot}%{_datadir}/applications
mkdir -p %{buildroot}%{_sysconfdir}/xdg/autostart
mkdir -p %{buildroot}%{_prefix}/lib/udev/rules.d
mkdir -p %{buildroot}%{_datadir}/polkit-1/actions
mkdir -p %{buildroot}%{_datadir}/polkit-1/rules.d
mkdir -p %{buildroot}%{_unitdir}

install -m 0755 app/target/release/msi-gc %{buildroot}%{_bindir}/msi-gc
install -m 0755 app/gui/build/msi-gc-gui %{buildroot}%{_bindir}/msi-gc-gui
install -m 0644 app/packaging/msi-gc.desktop %{buildroot}%{_datadir}/applications/
install -m 0644 app/packaging/autostart/msi-gc.desktop %{buildroot}%{_sysconfdir}/xdg/autostart/msi-gc.desktop
install -m 0644 app/udev/90-msi-gc.rules %{buildroot}%{_prefix}/lib/udev/rules.d/
install -m 0644 app/packaging/polkit/org.msi_gc.control-hardware.policy %{buildroot}%{_datadir}/polkit-1/actions/
install -m 0644 app/packaging/polkit/50-msi-gc.rules %{buildroot}%{_datadir}/polkit-1/rules.d/
install -m 0644 app/packaging/systemd/msi-gc-restore.service %{buildroot}%{_unitdir}/

%post
/usr/bin/udevadm control --reload-rules 2>/dev/null || :
/usr/bin/udevadm trigger 2>/dev/null || :
/usr/bin/systemctl daemon-reload 2>/dev/null || :

%preun
if [ $1 -eq 0 ]; then
    /usr/bin/systemctl stop msi-gc-restore.service 2>/dev/null || :
    /usr/bin/systemctl disable msi-gc-restore.service 2>/dev/null || :
fi

%files
%{_bindir}/msi-gc
%{_bindir}/msi-gc-gui
%{_datadir}/applications/msi-gc.desktop
%{_sysconfdir}/xdg/autostart/msi-gc.desktop
%{_prefix}/lib/udev/rules.d/90-msi-gc.rules
%{_datadir}/polkit-1/actions/org.msi_gc.control-hardware.policy
%{_datadir}/polkit-1/rules.d/50-msi-gc.rules
%{_unitdir}/msi-gc-restore.service

%changelog
* Fri Nov 06 2026 Vezk - 0.1.0-1
- Initial release with Polkit authorization and systemd restoration unit.
