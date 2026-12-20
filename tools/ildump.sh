#!/usr/bin/env bash
# Run ILDump.exe under wine-mono inside the MyWhoosh prefix.
#
# Host Mono lacks System.ServiceProcess, which WindowsConnectivity references;
# resolving a method's local-variable signature then fails before any IL is read.
# wine-mono ships the full 4.5 BCL, so we disassemble there instead.
#
#   ./ildump.sh <Type.Name> [MethodName]
set -e
cd "$(dirname "$0")"

GAME_LIBS="${GAME_LIBS:-$HOME/Games/mywhoosh/drive_c/MyWhoosh/MyWhoosh/Binaries/Win64}"
export WINEPREFIX="${WINEPREFIX:-$HOME/Games/mywhoosh}"
# Lutris' own Wine, since that is what created the prefix; any Wine that runs
# the game will do.
WINE="${WINE:-$(find -L "$HOME/.local/share/lutris/runners/wine" -mindepth 3 -maxdepth 3 -path '*/bin/wine' 2>/dev/null | sort | tail -1)}"
[ -x "$WINE" ] || WINE=wine

[ -f ILDump.exe ] || mcs -warnaserror -out:ILDump.exe ILDump.cs
cp -f "$GAME_LIBS/WindowsConnectivity.dll" .
# With our Windows assembly beside it, the methods that touch WinRT types (the
# async state machines in BluetoothSensor) resolve instead of failing to load.
cp -f ../bleshim/build/Windows.dll ../bleshim/build/System.Runtime.WindowsRuntime.dll . 2>/dev/null || true

WINEDEBUG=-all "$WINE" ILDump.exe WindowsConnectivity.dll "$@" 2>/dev/null
