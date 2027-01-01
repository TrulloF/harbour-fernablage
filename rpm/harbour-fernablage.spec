Name:       harbour-fernablage
Summary:    Mount network and cloud storage with rclone
Version:    0.2.7
Release:    1
Group:      Qt/Qt
License:    MIT
URL:        https://github.com/TrulloF/harbour-fernablage

Requires:   sailfishsilica-qt5 >= 0.10.9
# ssh-keyscan: fetches the key of an SFTP server at the first contact
Requires:   openssh-clients
# fusermount (setuid): the app links it as fusermount3 for rclone
Requires:   fuse

BuildRequires:  pkgconfig(sailfishapp) >= 1.0.2
BuildRequires:  pkgconfig(Qt5Core)
BuildRequires:  pkgconfig(Qt5Qml)
BuildRequires:  pkgconfig(Qt5Quick)
BuildRequires:  pkgconfig(Qt5Network)
BuildRequires:  pkgconfig(Qt5DBus)
BuildRequires:  pkgconfig(sailfishsecrets)
BuildRequires:  desktop-file-utils

%description
Fernablage mounts SFTP, SMB, WebDAV/Nextcloud, FTP, OneDrive, Google Drive
and Dropbox storage as folders under ~/Remote with rclone, so every app,
including the file manager, can use them. rclone itself is downloaded from
rclone.org by the app and checked against the published checksums.

%define src_root %{_sourcedir}/..

%prep
# Nothing to unpack - we build directly from the source tree

%build
%qmake5 %{src_root}/harbour-fernablage.pro
%make_build
lrelease %{src_root}/harbour-fernablage.pro

%install
rm -rf %{buildroot}
mkdir -p %{buildroot}%{_bindir}
install -m 755 harbour-fernablage %{buildroot}%{_bindir}/

mkdir -p %{buildroot}%{_datadir}/%{name}
cp -r %{src_root}/qml %{buildroot}%{_datadir}/%{name}/
mkdir -p %{buildroot}%{_datadir}/%{name}/translations
install -m 644 -p %{src_root}/translations/%{name}-*.qm %{buildroot}%{_datadir}/%{name}/translations/

mkdir -p %{buildroot}%{_datadir}/applications
install -m 644 -p %{src_root}/%{name}.desktop %{buildroot}%{_datadir}/applications/
desktop-file-install --delete-original       \
  --dir %{buildroot}%{_datadir}/applications  \
   %{buildroot}%{_datadir}/applications/*.desktop

# systemd user unit that runs "rclone rcd" and holds the mounts
mkdir -p %{buildroot}%{_prefix}/lib/systemd/user
install -m 644 -p %{src_root}/systemd/harbour-fernablage-rclone.service %{buildroot}%{_prefix}/lib/systemd/user/
# mount at login, enabled per user by the app
install -m 644 -p %{src_root}/systemd/harbour-fernablage-automount.service %{buildroot}%{_prefix}/lib/systemd/user/

# sandboxed video players only see the usual home folders: let them open ~/Remote
mkdir -p %{buildroot}%{_sysconfdir}/sailjail/permissions
for player in jolla-gallery harbour-flimmer; do
    install -m 644 -p %{src_root}/sailjail/player.profile \
        %{buildroot}%{_sysconfdir}/sailjail/permissions/${player}.profile
done

for size in 86x86 108x108 128x128 172x172; do
    mkdir -p %{buildroot}%{_datadir}/icons/hicolor/${size}/apps
    install -m 644 -p %{src_root}/icons/${size}/%{name}.png \
        %{buildroot}%{_datadir}/icons/hicolor/${size}/apps/
done

%files
%defattr(-,root,root,-)
%{_bindir}/%{name}
%{_datadir}/%{name}
%{_datadir}/applications/%{name}.desktop
%{_prefix}/lib/systemd/user/harbour-fernablage-rclone.service
%{_prefix}/lib/systemd/user/harbour-fernablage-automount.service
%config %{_sysconfdir}/sailjail/permissions/jolla-gallery.profile
%config %{_sysconfdir}/sailjail/permissions/harbour-flimmer.profile
%{_datadir}/icons/hicolor/*/apps/%{name}.png
