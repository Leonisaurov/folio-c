#!/usr/bin/env bash
# Installs the example plugins (C and Lua) built in build/plugins into a vault.
# Usage: scripts/install-example-plugins.sh <vault>
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VAULT="${1:?falta la bóveda}"
BUILD="$ROOT/build/plugins"

install_c() {
  local name="$1" id="$2"
  mkdir -p "$VAULT/plugins/$id"
  cp "$BUILD/$name.so" "$VAULT/plugins/$id/"
  cp "$BUILD/$name-manifest.toml" "$VAULT/plugins/$id/manifest.toml"
}

install_c counter org.folio.counter
install_c progress org.folio.progress
install_c clock org.folio.clock

mkdir -p "$VAULT/plugins/org.folio.lua-greeting"
cp "$BUILD/lua-hello-manifest.toml" "$VAULT/plugins/org.folio.lua-greeting/manifest.toml"
cp "$BUILD/lua-hello-plugin.lua" "$VAULT/plugins/org.folio.lua-greeting/plugin.lua"

echo "plugins de ejemplo instalados en $VAULT/plugins"
