#!/bin/sh
# Build the pinned TagLib release with the same compiler and ABI as the app.
set -eu

root=$1
cc=$2
cxx=$3
version=1.13.1
archive="$root/taglib-$version.tar.gz"
source="$root/taglib-$version"
mkdir -p "$root"
if [ ! -f "$archive" ]; then
    curl -fsSL "https://taglib.org/releases/taglib-$version.tar.gz" -o "$archive.part"
    mv "$archive.part" "$archive"
fi
printf '%s  %s\n' c8da2b10f1bfec2cd7dbfcd33f4a2338db0765d851a50583d410bacf055cfd0b "$archive" |
    sha256sum -c -
if [ ! -d "$source" ]; then
    tar -xzf "$archive" -C "$root"
fi
cmake -S "$source" -B "$root/build" \
    -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=mipsel \
    -DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$cxx" \
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$root/install" -DCMAKE_INSTALL_LIBDIR=lib \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_BINDINGS=OFF -DBUILD_TESTING=OFF -DWITH_ZLIB=OFF
cmake --build "$root/build" --parallel "${BUILD_JOBS:-4}"
cmake --install "$root/build"
install -D -m 0644 "$source/COPYING.MPL" "$root/install/share/licenses/TagLib/MPL.txt"
printf '%s\n' "https://taglib.org/releases/taglib-$version.tar.gz" \
    > "$root/install/share/licenses/TagLib/Source.txt"
