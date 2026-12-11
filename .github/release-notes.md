## Folio C %VERSION% (%TAG%)

Notas libres sobre un lienzo infinito, nativas en C11 + GTK4 (X11), con
bóvedas JSON compatibles en ambos sentidos con el original Rust.

### Instalación

```sh
# Debian/Ubuntu
sudo dpkg -i folio_%VERSION%_amd64.deb

# Arch Linux
sudo pacman -U folio-c-%VERSION%-1-x86_64.pkg.tar.zst

# Fedora
sudo dnf install folio-%VERSION%-1.*.rpm
```

Después lanza **Folio** desde el lanzador de aplicaciones (o `folio`):
la primera vez muestra la bienvenida para crear/abrir una bóveda; las
siguientes restaura tu última bóveda y estado.

### Incluye

- Grupos de bloques persistentes compatibles con Rust.
- Barra de formato con enlaces y colores por span.
- Libros diarios (DST/backfill/patrones), cifrado, backups y recuperación.
- Plugins C/Lua/WASM aislados con tema visual (ABI 2).
- WebKit con carga diferida (no se paga su coste sin vistas web).

### Compatibilidad y limitaciones

- Linux x86_64 (ARM64 según disponibilidad del artefacto adjunto).
- Bóvedas schema 1 bidireccionales con Folio Rust.
- Ver `KNOWN_ISSUES.md` en el repositorio para las limitaciones vigentes.
- SHA-256 de cada artefacto en `SHA256SUMS`; `MANIFEST.txt` incluye el
  commit exacto y la información de compilación.
