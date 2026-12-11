Name:           folio
Version:        1.0.2
Release:        1%{?dist}
Summary:        Free notes on an infinite canvas (native C/GTK4)

License:        GPL-3.0-or-later
URL:            https://github.com/Leonisaurov/folio-c
Source0:        folio-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  meson
BuildRequires:  ninja-build
BuildRequires:  pkgconf-pkg-config
BuildRequires:  gtk4-devel
BuildRequires:  libadwaita-devel
BuildRequires:  webkitgtk6.0-devel
BuildRequires:  json-c-devel
BuildRequires:  sqlite-devel
BuildRequires:  libsodium-devel
BuildRequires:  libargon2-devel
BuildRequires:  lua-devel
BuildRequires:  desktop-file-utils

Requires:       gtk4
Requires:       libadwaita
Requires:       webkitgtk6.0
Requires:       json-c
Requires:       sqlite-libs
Requires:       libsodium
Requires:       libargon2
Requires:       lua

%description
Folio is a native Linux notes application: free-form canvases with flow
and free placements, daily books, encrypted vaults, backups, and
isolated C/Lua/WASM plugins. Vaults are plain JSON files compatible in
both directions with the original Rust implementation.

%prep
%setup -q

%build
# Portable meson invocations (the Fedora-specific meson RPM macros are
# avoided on purpose; these work identically on Fedora and in local
# rpmbuild checks).
meson setup build --prefix=%{_prefix} --buildtype=release
meson compile -C build

%install
DESTDIR=%{buildroot} meson install -C build

%check
# desktop-file-validate is part of desktop-file-utils (BuildRequires).
desktop-file-validate %{buildroot}%{_datadir}/applications/io.github.leonisauro.FolioC.desktop

%files
%license LICENSE
%doc README.md
%{_bindir}/folio
%{_bindir}/folio-plugin-host
%{_datadir}/applications/io.github.leonisauro.FolioC.desktop
%{_datadir}/icons/hicolor/scalable/apps/io.github.leonisauro.FolioC.svg
%{_mandir}/man1/folio.1*

%changelog
* Fri Dec 11 2026 Folio C contributors <noreply@github.com> - 1.0.2-1
- Maintenance release: CI-verified package builds (deb x86_64/ARM64, Arch, Fedora).
* Fri Dec 11 2026 Folio C contributors <noreply@github.com> - 1.0.1-1
- Initial Fedora package (verified in CI: build, install, smoke test).
