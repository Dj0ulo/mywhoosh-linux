#!/bin/sh
# Install into a Wine/Proton prefix: ./install.sh ~/Games/mywhoosh
set -eu
cd "$(dirname "$0")"
GAMEDIR=${1:?usage: install.sh GAMEDIR}
PFX=$GAMEDIR; [ -d "$GAMEDIR/pfx/drive_c" ] && PFX=$GAMEDIR/pfx
cp windows.services.store.dll "$PFX/drive_c/windows/system32/"
WINEPREFIX=$GAMEDIR GAMEID=umu-default UMU_RUNTIME_UPDATE=0 umu-run reg add \
  'HKLM\Software\Microsoft\WindowsRuntime\ActivatableClassId\Windows.Services.Store.StoreContext' \
  /v DllPath /t REG_SZ /d 'C:\windows\system32\windows.services.store.dll' /f
