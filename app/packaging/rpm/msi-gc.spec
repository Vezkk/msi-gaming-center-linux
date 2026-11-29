Name:           msi-gc
Version:        0.1.0
Release:        1%{?dist}
Summary:        Native Linux control panel for MSI gaming PCs
License:        MIT
URL:            https://github.com/Vezkk/msi-gaming-center-linux
Source0:        %{name}-%{version}-x86_64.tar.gz
Requires:       polkit qt6-qtbase systemd

%description
Native Linux control panel for MSI gaming PCs — LEDs, HDD activity LED,
and fan curves over Super-IO with zero-prompt Polkit desktop authorization.

%prep
%autosetup -n %{name}-%{version}-x86_64

%install
mkdir -p %{buildroot}%{_bindir}
mkdir -p %{buildroot}%{_datadir}/applications
mkdir -p %{buildroot}%{_sysconfdir}/xdg/autostart
mkdir -p %{buildroot}%{_datadir}/msi-gaming-center/fixtures
mkdir -p %{buildroot}%{_prefix}/lib/udev/rules.d
mkdir -p %{buildroot}%{_datadir}/polkit-1/actions
mkdir -p %{buildroot}%{_datadir}/polkit-1/rules.d
mkdir -p %{buildroot}%{_prefix}/lib/systemd/system
mkdir -p %{buildroot}%{_prefix}/lib/modules-load.d
mkdir -p %{buildroot}%{_datadir}/doc/msi-gc

install -m 0755 usr/bin/msi-gc %{buildroot}%{_bindir}/msi-gc
install -m 0755 usr/bin/msi-gc-gui %{buildroot}%{_bindir}/msi-gc-gui
install -m 0644 usr/share/applications/msi-gc.desktop %{buildroot}%{_datadir}/applications/
install -m 0644 etc/xdg/autostart/msi-gc.desktop %{buildroot}%{_sysconfdir}/xdg/autostart/msi-gc.desktop
install -m 0644 usr/share/msi-gaming-center/fixtures/*.xml %{buildroot}%{_datadir}/msi-gaming-center/fixtures/
install -m 0644 usr/lib/udev/rules.d/90-msi-gc.rules %{buildroot}%{_prefix}/lib/udev/rules.d/
install -m 0644 usr/share/polkit-1/actions/org.msi_gc.control-hardware.policy %{buildroot}%{_datadir}/polkit-1/actions/
install -m 0644 usr/share/polkit-1/rules.d/50-msi-gc.rules %{buildroot}%{_datadir}/polkit-1/rules.d/
# systemd service restored at boot
install -m 0644 usr/lib/systemd/system/msi-gc-restore.service %{buildroot}%{_prefix}/lib/systemd/system/
install -m 0644 usr/lib/modules-load.d/msi-gc.conf %{buildroot}%{_prefix}/lib/modules-load.d/
install -m 0644 usr/share/doc/msi-gc/HARDWARE_RUNBOOK.md %{buildroot}%{_datadir}/doc/msi-gc/
install -m 0644 usr/share/doc/msi-gc/NOTICE %{buildroot}%{_datadir}/doc/msi-gc/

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
%{_datadir}/msi-gaming-center/fixtures/
%{_prefix}/lib/udev/rules.d/90-msi-gc.rules
%{_datadir}/polkit-1/actions/org.msi_gc.control-hardware.policy
%{_datadir}/polkit-1/rules.d/50-msi-gc.rules
%{_prefix}/lib/systemd/system/msi-gc-restore.service
%{_prefix}/lib/modules-load.d/msi-gc.conf
%{_datadir}/doc/msi-gc/

%changelog
* Sun Nov 29 2026 Vezk - 0.1.0-1
- Ship prebuilt x86_64 binaries; no local compilation.
