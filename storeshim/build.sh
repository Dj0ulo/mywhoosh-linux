#!/usr/bin/env bash
# Build MyWhooshStore.dll, the StoreContext stub, for the Wine prefix -- and
# storetest.exe, which test.sh runs against it.
#
#   ./build.sh
#
# Either toolchain will do, whichever is installed (clang first), as for
# ../antbridge:
#   clang + lld (lld-link, llvm-dlltool)   Fedora/Arch: clang lld; Debian: clang lld llvm
#   MinGW-w64 (x86_64-w64-mingw32-gcc)     Debian: gcc-mingw-w64-x86-64; Fedora: mingw64-gcc
# Neither needs a Windows SDK: the DLL imports only kernel32 and combase,
# declares what it uses itself, and carries no C runtime.  The import
# libraries are generated from those declarations (the KERNEL32 and COMBASE
# lines of storecontext.c).  build/toolchain records which one built it, for
# dist.sh.
set -e
cd "$(dirname "$0")"
mkdir -p build

CFLAGS=(-O2 -Wall -Werror -Wno-unused-parameter -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe)

defs() {   # write build/<dll>.def for every imported DLL
    for dll in kernel32 combase; do
        macro=$(echo "$dll" | tr '[:lower:]' '[:upper:]')
        {
            echo "LIBRARY $dll.dll"
            echo "EXPORTS"
            sed -n "s/^$macro [^(]*[ *]\([A-Za-z]*\)(.*/\1/p" storecontext.c test.c | sort -u
        } > "build/$dll.def"
    done
}

if command -v clang >/dev/null && command -v lld-link >/dev/null && command -v llvm-dlltool >/dev/null; then
    defs
    for dll in kernel32 combase; do
        llvm-dlltool -m i386:x86-64 -d "build/$dll.def" -l "build/$dll.lib"
    done
    clang --target=x86_64-pc-windows-msvc "${CFLAGS[@]}" -c storecontext.c -o build/storecontext.obj
    lld-link /dll /nodefaultlib /entry:DllMain /out:build/MyWhooshStore.dll \
             build/storecontext.obj build/kernel32.lib build/combase.lib
    clang --target=x86_64-pc-windows-msvc "${CFLAGS[@]}" -c test.c -o build/test.obj
    lld-link /subsystem:console /nodefaultlib /entry:entry /out:build/storetest.exe \
             build/test.obj build/kernel32.lib build/combase.lib
    clang --version | head -1 > build/toolchain
elif command -v x86_64-w64-mingw32-gcc >/dev/null && command -v x86_64-w64-mingw32-dlltool >/dev/null; then
    defs
    for dll in kernel32 combase; do
        x86_64-w64-mingw32-dlltool -d "build/$dll.def" -l "build/lib$dll.a"
    done
    x86_64-w64-mingw32-gcc "${CFLAGS[@]}" -nostdlib -shared -s -Wl,--entry,DllMain \
        -o build/MyWhooshStore.dll storecontext.c build/libkernel32.a build/libcombase.a
    x86_64-w64-mingw32-gcc "${CFLAGS[@]}" -nostdlib -Wl,--entry,entry -Wl,--subsystem,console \
        -o build/storetest.exe test.c build/libkernel32.a build/libcombase.a
    echo "x86_64-w64-mingw32-gcc $(x86_64-w64-mingw32-gcc -dumpversion)" > build/toolchain
else
    echo "storeshim needs clang + lld, or MinGW-w64 (x86_64-w64-mingw32-gcc) -- see the top of build.sh" >&2
    exit 1
fi

echo "built build/MyWhooshStore.dll with $(cat build/toolchain)"
