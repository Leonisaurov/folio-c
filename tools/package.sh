#!/usr/bin/env bash
# Empaquetado reproducible de Folio para distribuciones Debian/Ubuntu (.deb)
# y Arch (PKGBUILD en packaging/arch/).
#
#   tools/package.sh [build-dir] [salida]
#
# El .deb se construye desde una instalación Meson limpia en un staging
# (DESTDIR) y empaqueta binario, folio-plugin-host, .desktop, icono y man.
# Las dependencias runtime son las bibliotecas del sistema que ya enlaza el
# binario; se listan de forma conservadora para Debian bookworm+.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${1:-$ROOT/build}"
OUT="${2:-$ROOT/artifacts/packages}"
VERSION="$(sed -n "s/.*version: '\([^']*\)'.*/\1/p" "$ROOT/meson.build" | head -1)"
ARCH="$(uname -m)"
case "$ARCH" in
  x86_64) DEB_ARCH=amd64 ;;
  aarch64) DEB_ARCH=arm64 ;;
  *) DEB_ARCH="$ARCH" ;;
esac

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$OUT" "$STAGE/root"

# Instalación limpia en el staging, con prefijo /usr (política de distro).
meson setup "$BUILD" --prefix=/usr --wipe >/dev/null 2>&1 || \
  meson setup "$BUILD" --prefix=/usr >/dev/null
ninja -C "$BUILD" >/dev/null
DESTDIR="$STAGE/root" meson install -C "$BUILD" >/dev/null

# Árbol de control del paquete.
mkdir -p "$STAGE/root/DEBIAN"
cat > "$STAGE/root/DEBIAN/control" <<EOF
Package: folio
Version: $VERSION
Section: utils
Priority: optional
Architecture: $DEB_ARCH
Maintainer: Folio C contributors
Depends: libgtk-4-1, libadwaita-1-0, libwebkitgtk-6.0-4, libjson-c5, libsqlite3-0, libsodium23, libargon2-1, libcairo2, libpango-1.0-0, libgmodule-2.0-0
Description: Folio — notas libres sobre un lienzo para Linux X11
 Aplicación nativa de notas y libros diarios sobre un lienzo libre,
 escrita en C con GTK4. Incluye folio-plugin-host para ejecutar plugins
 nativos aislados.
Homepage: https://github.com/leonisauro/folio-c
EOF

PKG="$OUT/folio_${VERSION}_${DEB_ARCH}.deb"
mkdir -p "$(dirname "$PKG")"
PKG="$(cd "$(dirname "$PKG")" && pwd)/$(basename "$PKG")"
if command -v dpkg-deb >/dev/null 2>&1; then
  dpkg-deb --build --root-owner-group "$STAGE/root" "$PKG" >/dev/null
else
  # Ensamblado manual del formato .deb (ar + tar deterministas) para entornos
  # sin dpkg-deb.
  mkdir -p "$STAGE/pkg"
  (cd "$STAGE/root/DEBIAN" && \
    tar --sort=name --mtime='2000-01-01' --owner=0 --group=0 --numeric-owner \
        -czf "$STAGE/pkg/control.tar.gz" .)
  (cd "$STAGE/root" && rm -rf DEBIAN && \
    tar --sort=name --mtime='2000-01-01' --owner=0 --group=0 --numeric-owner \
        -czf "$STAGE/pkg/data.tar.gz" .)
  printf '2.0\n' > "$STAGE/pkg/debian-binary"
  (cd "$STAGE/pkg" && ar -qDU "$PKG" debian-binary control.tar.gz data.tar.gz)
fi
echo "paquete: $PKG"
ar t "$PKG"
