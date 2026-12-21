#!/bin/sh
# Builds the fiio-disc-podcasts package for the Fiio Snowsky Disc.
#
# Run this INSIDE Linux (WSL2, Docker, or a plain Linux box) from a
# Linux-native copy of this workspace. The MIPS toolchain in sdk/toolchain is
# a Linux x86_64 binary and cannot run on Windows.
#
# Typical flow from Windows (PowerShell):
#
#   wsl -- bash -lc '
#     rm -rf ~/fiio-disc-podcasts
#     mkdir -p ~/fiio-disc-podcasts
#     cp -r /mnt/c/soft/custom/podcasts/sdk /mnt/c/soft/custom/podcasts/app ~/fiio-disc-podcasts/
#     bash ~/fiio-disc-podcasts/scripts/build_wsl.sh
#   '
#
# (Copying over /mnt/c is slow but safe; the copy step keeps the build on the
# Linux filesystem where the toolchain performs best.)
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
APP="$ROOT/app"
SDK="$ROOT/sdk"

case "$(uname -s)" in
Linux*) ;;
*)
    echo "ERROR: build_wsl.sh must run on Linux (WSL2/Docker), got $(uname -s)." >&2
    exit 1
    ;;
esac

if [ ! -x "$SDK/toolchain/bin/mips-linux-gnu-gcc" ]; then
    echo "ERROR: MIPS toolchain missing at sdk/toolchain/bin/mips-linux-gnu-gcc." >&2
    exit 1
fi

# A Windows checkout of the SDK stores the tinyalsa symlinks as 16-20 byte
# text files. Recreate them on Linux so the linker sees the real ELF library.
TINY="$SDK/third_party/tinyalsa/lib"
if [ -f "$TINY/libtinyalsa.so.1.1.1" ]; then
    if [ ! -L "$TINY/libtinyalsa.so.1" ] && grep -q "libtinyalsa.so.1.1.1" "$TINY/libtinyalsa.so.1" 2>/dev/null; then
        ln -sf libtinyalsa.so.1.1.1 "$TINY/libtinyalsa.so.1"
        echo "restored symlink libtinyalsa.so.1 -> libtinyalsa.so.1.1.1"
    fi
    if [ ! -L "$TINY/libtinyalsa.so" ] && grep -q "libtinyalsa.so.1" "$TINY/libtinyalsa.so" 2>/dev/null; then
        ln -sf libtinyalsa.so.1 "$TINY/libtinyalsa.so"
        echo "restored symlink libtinyalsa.so -> libtinyalsa.so.1"
    fi
fi

# The SDK was copied from Windows and may carry CRLF line endings. Only the
# files we compile or execute matter. The toolchain wrappers in toolchain/bin
# have no extension but are /bin/sh scripts — CRLF there breaks the shebang.
if command -v dos2unix >/dev/null 2>&1; then
    dos2unix -q "$APP/src/"*.c "$APP/src/"*.h "$APP/Makefile" "$APP/app.json" "$APP/src/disc-demo.sh" 2>/dev/null || true
else
    for f in "$APP/src/"*.c "$APP/src/"*.h "$APP/Makefile" "$APP/app.json" "$APP/src/disc-demo.sh"; do
        [ -f "$f" ] && sed -i 's/\r$//' "$f"
    done
fi
# Toolchain wrappers (no file extension) are /bin/sh scripts; CRLF there
# breaks the shebang and gcc reports "execv: No such file or directory".
for d in "$SDK/toolchain/bin" "$SDK/toolchain/usr/bin" "$SDK/toolchain/usr/mipsel-linux-gnu/bin"; do
    [ -d "$d" ] || continue
    for f in "$d"/*; do
        [ -f "$f" ] || continue
        head -c 2 "$f" | grep -q '#!' || continue
        sed -i 's/\r$//' "$f"
    done
done

# The bundled gcc-8 cc1 needs host libraries that newer distros dropped:
# libmpc3 (apt) and libisl.so.19 (Ubuntu 20.04 pool only). fetch_toolchain_libs.sh
# fixes both; the toolchain wrapper already prepends its lib dir to LD_LIBRARY_PATH.
if command -v ldd >/dev/null 2>&1 &&
   ldd "$SDK/toolchain/usr/lib/gcc-cross/mipsel-linux-gnu/8/cc1" 2>/dev/null | grep -q "not found"; then
    sh "$(dirname "$0")/fetch_toolchain_libs.sh" "$ROOT" ||
        echo "WARNING: could not fix toolchain libs automatically; the build may fail." >&2
fi

taglib="$APP/build/taglib-mips"
cross="$SDK/toolchain/bin/mips-linux-gnu-"
if [ ! -x "${cross}g++" ]; then
    cross=mips-linux-gnu-
fi
sh "$ROOT/scripts/build_taglib.sh" "$taglib" "${cross}gcc" "${cross}g++"
set -- "TAGLIB_CPPFLAGS=-I$taglib/install/include/taglib" \
    "TAGLIB_LDLIBS=$taglib/install/lib/libtag.a" \
    "TAGLIB_LICENSE_DIR=$taglib/install/share/licenses/TagLib"
make -C "$APP" package "$@"
echo "==> Verifying the binary (MIPS, dynamic loader, GLIBC version cap)"
make -C "$APP" verify "$@"

echo
echo "Package ready: $APP/build/tfcard/apps/fiio-disc-podcasts/"
echo "Copy that folder to the TF card under /apps/ (so the card shows"
echo "/apps/fiio-disc-podcasts/app.json), insert it, then tap app.json in the stock"
echo "File browser. See README.md for installation instructions."