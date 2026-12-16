#!/bin/sh
# Kerosene - build build-linux/Kerosene.asi on Linux with clang-cl + lld-link.
#
# This is the same Windows DLL build.bat makes (C++17, /O2, /EHsc, static CRT, /utf-8, /Brepro, no lab),
# built against the ViceHook SDK in sdk/vicehook. Microsoft's C++ runtime and Windows SDK headers/libraries
# come from an xwin splat (https://github.com/Jake-Shadle/xwin):
#   xwin --accept-license --arch x86_64 --manifest-version 16 splat --output ~/.cache/cargo-xwin/xwin
#
# Usage:
#   ./build-linux.sh            # release build -> build-linux/Kerosene.asi
#   XWIN=... ./build-linux.sh   # use a different xwin folder (crt/include + sdk/include/<ver>)
#   JOBS=8 ./build-linux.sh     # compile in parallel (default: nproc)
#   ./build-linux.sh clean      # remove build-linux/
#
# Needs: clang-cl, lld-link, llvm-lib (LLVM 17+; on Debian/Ubuntu: clang lld llvm).
set -eu

cd "$(dirname "$0")"

OUT=build-linux
ASI="$OUT/Kerosene.asi"
VICEHOOK_SDK=${VICEHOOK_SDK:-$PWD/sdk/vicehook}

if [ "${1:-}" = "clean" ]; then
    rm -rf -- "$OUT"
    exit 0
fi

find_tool() {
    for t in "$1" "$1-20" "$1-19" "$1-18" "$1-17"; do
        if command -v "$t" >/dev/null 2>&1; then
            command -v "$t"
            return 0
        fi
    done
    return 1
}

CLANG_CL=$(find_tool clang-cl) || { echo "clang-cl not found: install clang (LLVM 17 or newer)" >&2; exit 1; }
LLD_LINK=$(find_tool lld-link) || { echo "lld-link not found: install lld" >&2; exit 1; }
LLVM_LIB=$(find_tool llvm-lib) || { echo "llvm-lib not found: install llvm" >&2; exit 1; }

if [ -z "${XWIN:-}" ]; then
    for d in "$PWD/.xwin" "$HOME/.xwin" "$HOME/.cache/cargo-xwin/xwin" "$HOME/.cache/xwin/splat"; do
        if [ -d "$d/crt/include" ] && [ -d "$d/sdk/include" ]; then
            XWIN=$d
            break
        fi
    done
fi
if [ -z "${XWIN:-}" ] || [ ! -d "$XWIN/crt/include" ]; then
    echo "Microsoft's C++ runtime and Windows SDK weren't found (XWIN=${XWIN:-})." >&2
    echo "Get them with xwin (github.com/Jake-Shadle/xwin):" >&2
    echo "  xwin --accept-license --arch x86_64 --manifest-version 16 splat --output ~/.cache/cargo-xwin/xwin" >&2
    echo "or set XWIN to the xwin splat folder." >&2
    exit 1
fi

CRT_INC="$XWIN/crt/include"
CRT_LIB="$XWIN/crt/lib/x86_64"
SDK_VER=$(ls "$XWIN/sdk/include" 2>/dev/null | grep '^10\.' | sort | tail -n 1 || true)
SDK_INC="$XWIN/sdk/include${SDK_VER:+/$SDK_VER}"
SDK_LIBV="$XWIN/sdk/lib${SDK_VER:+/$SDK_VER}"
UCRT_LIB="$SDK_LIBV/ucrt/x86_64"
UM_LIB="$SDK_LIBV/um/x86_64"

if [ ! -f "$VICEHOOK_SDK/inc/natives.h" ]; then
    echo "The ViceHook SDK isn't at $VICEHOOK_SDK (no inc/natives.h). Set VICEHOOK_SDK." >&2
    exit 1
fi

mkdir -p "$OUT/obj" "$OUT/res"

if [ -f "$VICEHOOK_SDK/ViceHook.lib" ]; then
    VHLIB="$VICEHOOK_SDK/ViceHook.lib"
elif [ -f "$VICEHOOK_SDK/lib/ViceHook.lib" ]; then
    VHLIB="$VICEHOOK_SDK/lib/ViceHook.lib"
else
    VHLIB="$OUT/ViceHook.lib"
    if [ ! -f "$VHLIB" ] || [ "$VICEHOOK_SDK/ViceHook.def" -nt "$VHLIB" ]; then
        "$LLVM_LIB" /nologo /machine:x64 /def:"$VICEHOOK_SDK/ViceHook.def" /out:"$VHLIB"
    fi
fi

# Same switches as build.bat (and the 0.12.1 Linux Makefile).
CXXFLAGS="/nologo /std:c++17 /O2 /EHsc /MT /LD /utf-8 /W3 /Brepro /D_CRT_SECURE_NO_WARNINGS \
--target=x86_64-pc-windows-msvc -fms-compatibility-version=19.40 \
-imsvc $CRT_INC -imsvc $SDK_INC/ucrt -imsvc $SDK_INC/um -imsvc $SDK_INC/shared \
/I$VICEHOOK_SDK/inc /Isrc \
-Wno-microsoft-include -Wno-pragma-pack -Wno-nonportable-include-path -Wno-unknown-pragmas"
LDFLAGS="/nologo /dll /machine:x64 /Brepro \
/libpath:$CRT_LIB /libpath:$UCRT_LIB /libpath:$UM_LIB /libpath:$VICEHOOK_SDK /libpath:$OUT"
LDFLAGS="$LDFLAGS $VHLIB user32.lib gdi32.lib"

if [ ! -f "$OUT/.flags-release" ]; then
    rm -f "$OUT"/obj/*.obj "$OUT/.flags-"*
    touch "$OUT/.flags-release"
fi

export CLANG_CL CXXFLAGS OUT
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}
printf '%s\n' src/*.cpp | xargs -P "$JOBS" -n 1 sh -c 'src=$1; obj="$OUT/obj/${src#src/}"; obj="${obj%.cpp}.obj"; printf "  %s\n" "$src"; "$CLANG_CL" $CXXFLAGS /c "$src" /Fo"$obj"' sh

# The current xwin UCRT (VS 2022 14.44 / SDK 10.0.26100) references ANSI console/argv helpers that
# PengVIn's win32 slice doesn't implement (FindFirstFileExA, FindNextFileA, GetConsoleCP) and ANSI
# GetModuleFileNameA that the stock Windows build doesn't import. They are only used by CRT startup, never by
# this DLL; provide tiny local definitions (GetModuleFileNameA forwarding to the W call) so the built
# DLL imports only functions PengVIn already covers and none beyond the stock Windows build's import surface.
cat > "$OUT/compat.c" <<'EOF'
/* Local definitions for CRT startup helpers missing from PengVIn's win32 slice. */
typedef void* HANDLE;
typedef unsigned int DWORD;
typedef int BOOL;
typedef const char* LPCSTR;
typedef char* LPSTR;
typedef void* LPWIN32_FIND_DATAA;
extern void* compat_FindFirstFileExA(LPCSTR, int, LPWIN32_FIND_DATAA, int, void*, DWORD);
extern BOOL compat_FindNextFileA(HANDLE, LPWIN32_FIND_DATAA);
extern DWORD compat_GetConsoleCP(void);
extern DWORD compat_GetModuleFileNameA(HANDLE, LPSTR, DWORD);
__declspec(dllimport) unsigned int __stdcall GetModuleFileNameW(void*, unsigned short*, unsigned int);
void* compat_FindFirstFileExA(LPCSTR a, int b, LPWIN32_FIND_DATAA c, int d, void* e, DWORD f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return (HANDLE)(long long)-1;  /* INVALID_HANDLE_VALUE: no matches */
}
BOOL compat_FindNextFileA(HANDLE h, LPWIN32_FIND_DATAA d) { (void)h; (void)d; return 0; }
DWORD compat_GetConsoleCP(void) { return 65001; /* UTF-8; no console is attached to the GUI plugin */ }
DWORD compat_GetModuleFileNameA(HANDLE h, LPSTR out, DWORD n) {
    if (!out || n == 0) return 0;
    unsigned short tmp[520] = {0};
    const unsigned int got = GetModuleFileNameW(h, tmp, 520);
    if (!got) return 0;
    DWORD i = 0;
    for (; i < got && i + 1 < n; ++i) out[i] = (char)(tmp[i] & 0x7F);
    out[i] = 0;
    return i;
}
void* __imp_FindFirstFileExA = (void*)&compat_FindFirstFileExA;
void* __imp_FindNextFileA = (void*)&compat_FindNextFileA;
void* __imp_GetConsoleCP = (void*)&compat_GetConsoleCP;
void* __imp_GetModuleFileNameA = (void*)&compat_GetModuleFileNameA;
EOF
"$CLANG_CL" /nologo /std:c++17 /O2 /MT --target=x86_64-pc-windows-msvc -fms-compatibility-version=19.40 \
    -imsvc "$CRT_INC" -imsvc "$SDK_INC/ucrt" -imsvc "$SDK_INC/um" -imsvc "$SDK_INC/shared" \
    /c "$OUT/compat.c" /Fo"$OUT/obj/compat.obj"

OBJS=$(ls "$OUT"/obj/*.obj)
"$LLD_LINK" $LDFLAGS /out:"$ASI" $OBJS
rm -f "$OUT/Kerosene.lib" "$OUT/Kerosene.exp"

echo
echo "Built $ASI"
echo "To play it: copy $ASI and the contents of data/ as a folder named Kerosene into your mods folder next to ViceHook.dll."
