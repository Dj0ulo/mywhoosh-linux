#!/usr/bin/env bash
# Build libusb0.dll, the ANT+ bridge, for the Wine prefix -- and anttest.exe,
# which test.sh runs against it, and antprobe.exe, which
# ../container/test-ant.sh runs in the container image.
#
#   ./build.sh
#
# Either toolchain will do, whichever is installed (clang first):
#   clang + lld (lld-link, llvm-dlltool)   Fedora/Arch: clang lld; Debian: clang lld llvm
#   MinGW-w64 (x86_64-w64-mingw32-gcc)     Debian: gcc-mingw-w64-x86-64; Fedora: mingw64-gcc
# Neither needs a Windows SDK: both files import only kernel32 and carry no C
# runtime.  build/toolchain records which one built them, for dist.sh.
set -e
cd "$(dirname "$0")"
mkdir -p build

CFLAGS=(-O2 -Wall -Werror -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe)

if command -v clang >/dev/null && command -v lld-link >/dev/null && command -v llvm-dlltool >/dev/null; then
    # The import library is generated from the functions the sources declare.
    {
        echo "LIBRARY kernel32.dll"
        echo "EXPORTS"
        sed -n 's/^IMP [^(]*[ *]\([A-Za-z]*\)(.*/\1/p' libusb0.c test.c probe.c | sort -u
    } > build/kernel32.def
    llvm-dlltool -m i386:x86-64 -d build/kernel32.def -l build/kernel32.lib

    clang --target=x86_64-pc-windows-msvc "${CFLAGS[@]}" -c libusb0.c -o build/libusb0.obj
    lld-link /dll /nodefaultlib /entry:DllMain /out:build/libusb0.dll \
             build/libusb0.obj build/kernel32.lib
    clang --target=x86_64-pc-windows-msvc "${CFLAGS[@]}" -c test.c -o build/anttest.obj
    lld-link /subsystem:console /nodefaultlib /entry:entry /out:build/anttest.exe \
             build/anttest.obj build/kernel32.lib
    clang --target=x86_64-pc-windows-msvc "${CFLAGS[@]}" -c probe.c -o build/antprobe.obj
    lld-link /subsystem:console /nodefaultlib /entry:entry /out:build/antprobe.exe \
             build/antprobe.obj build/kernel32.lib
    clang --version | head -1 > build/toolchain
elif command -v x86_64-w64-mingw32-gcc >/dev/null; then
    x86_64-w64-mingw32-gcc "${CFLAGS[@]}" -nostdlib -shared -Wl,--entry,DllMain \
        -o build/libusb0.dll libusb0.c -lkernel32
    x86_64-w64-mingw32-gcc "${CFLAGS[@]}" -nostdlib -Wl,--entry,entry -Wl,--subsystem,console \
        -o build/anttest.exe test.c -lkernel32
    x86_64-w64-mingw32-gcc "${CFLAGS[@]}" -nostdlib -Wl,--entry,entry -Wl,--subsystem,console \
        -o build/antprobe.exe probe.c -lkernel32
    echo "x86_64-w64-mingw32-gcc $(x86_64-w64-mingw32-gcc -dumpversion)" > build/toolchain
else
    echo "antbridge needs clang + lld, or MinGW-w64 (x86_64-w64-mingw32-gcc) -- see the top of build.sh" >&2
    exit 1
fi

echo "built build/libusb0.dll with $(cat build/toolchain)"
