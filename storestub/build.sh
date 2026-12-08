#!/bin/sh
# Build windows.services.store.dll (needs zig; mise fetches it if missing).
set -eu
cd "$(dirname "$0")"
mise exec zig@0.15 -- zig cc -target x86_64-windows-gnu -shared -O2 -s \
  -o windows.services.store.dll store.c
