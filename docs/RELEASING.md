# Publicar una versión

## Flujo normal (etiqueta → Release automática)

1. Desarrolla en `master`, con las suites en verde
   (`meson test -C build` y ASan).
2. Sube la versión en los cuatro sitios:
   - `meson.build` (`version:`)
   - `src/main.c` (`FOLIO_VERSION`)
   - `src/ui/window.c` (diálogo Acerca de)
   - `packaging/arch/PKGBUILD` (`pkgver`) y `packaging/fedora/folio.spec` (`Version:`)
   Ajusta también `docs/CHANGELOG.md`.
3. Commit y push a `master`.
4. Etiqueta anotada y push (la publicación es solo por etiqueta):

   ```sh
   git tag -a vX.Y.Z -m "Folio C X.Y.Z — <resumen>"
   git push origin master vX.Y.Z
   ```

5. `release.yml` construye todos los paquetes (`packages.yml`:
   .deb x86_64, Arch, Fedora y .deb ARM64 si hay runner), genera
   `SHA256SUMS` + `MANIFEST.txt` (commit, fecha, compilador) y crea la
   GitHub Release. Si la release ya existe, el flujo **falla** en vez de
   sustituir artefactos: nunca reutilices una etiqueta publicada.
6. Comprueba la corrida en la pestaña Actions y los assets de la Release.

Permisos: `release.yml` usa `contents: write` solo en el job de release;
el resto de workflows son `contents: read`. Sin tokens adicionales: el
`GITHUB_TOKEN` efímero basta. Concurrencia: CI cancela corridas obsoletas
por rama; release no se cancela nunca en curso.

## Fallback manual (sin CI disponible)

```sh
tools/package.sh                      # artifacts/packages/*.deb
sha256sum artifacts/packages/folio_* artifacts/packages/folio-c-* > SHA256SUMS
gh release create vX.Y.Z --verify-tag --title "Folio C X.Y.Z" \
  --notes-file notas.md artifacts/packages/folio_*.deb \
  artifacts/packages/folio-c-*.pkg.tar.zst SHA256SUMS
```

## Qué produce cada job de paquetes

| Job | Runner/contenedor | Artefacto | Verificación en el job |
|---|---|---|---|
| deb | ubuntu-24.04 | `folio_<v>_amd64.deb` | `dpkg-deb` contenido + `desktop-file-validate` + `dpkg -i` + `folio --version` |
| deb-arm64 | ubuntu-24.04-arm (oportunista, `continue-on-error`) | `folio_<v>_arm64.deb` | tests nativos acotados + instalación + smoke |
| arch | `archlinux:base` | `folio-c-<v>-1-x86_64.pkg.tar.zst` | makepkg (usuario builder) + `pacman -U` + smoke |
| fedora | `fedora:41` | `folio-<v>-1.*.rpm` | rpmbuild + `dnf install` + smoke |

Mínimos soportados declarados: Debian 12 / Ubuntu 22.04 (el .deb se
genera en Ubuntu 24.04; no se garantiza en Debian antiguo sin probar),
Fedora 41, Arch actual. ARM64 solo se publica si su job termina en verde
(nativo, con tests); una compilación cruzada sin ejecución no cuenta.

## AppImage / Flatpak

No publicados a propósito: empaquetar GTK4+WebKitGTK en AppImage exige
bundling casi completo del runtime y convive mal con el sandbox de
WebKit y el host de plugins por rutas del sistema; Flatpak añade
restricciones (permisos del portal, acceso a bóvedas fuera del sandbox)
incompatibles con el modelo actual de bóvedas arbitrarias. Se
reconsiderará solo con una prueba real de apertura/dibujo/web/plugins
dentro del sandbox.

## CI local

Igual que GitHub: `meson setup build && ninja -C build && meson test -C build`
(las suites gráficas levantan su propio Xvfb). Fuzz largo:
`scripts/fuzz.sh 300000 <semilla> build-asan` con
`ASAN_OPTIONS=detect_leaks=0` (ver `security.yml`, semanal).

## Junie

La revisión visual/adversarial con Junie es una herramienta local e
independiente: no corre en CI ni es requisito para compilar (ver
`docs/VISUAL_REVIEW.md`). Nunca se commitean sus credenciales
(`~/.junie` vive fuera del repo).
