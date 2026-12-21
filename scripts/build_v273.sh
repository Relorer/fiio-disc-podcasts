#!/bin/sh
# Build using the prepared NaN2008 compiler, archives and V2.73 sysroot.
set -eu

workspace=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
deps=${FIO_DISC_PODCASTS_DEPS:-"$HOME/fiio-disc-podcasts-deps"}
sdk=${FIO_DISC_PODCASTS_SDK:-"$HOME/fiio-disc-podcasts/sdk"}
fw=$deps/v273
n8=$deps/n8
app=${FIO_DISC_PODCASTS_BUILD_DIR:-"$HOME/fiio-disc-podcasts-v273-app"}
mkdir -p "$app/src" "$app/build"
for src in "$workspace"/app/src/*; do
    dst="$app/src/${src##*/}"
    cmp -s "$src" "$dst" || cp "$src" "$dst"
done
for file in Makefile icon.png app.json; do
    cmp -s "$workspace/app/$file" "$app/$file" || cp "$workspace/app/$file" "$app/$file"
done
taglib="$deps/taglib-mips"
sh "$workspace/scripts/build_taglib.sh" "$taglib" "$n8/bin/cc" "$n8/bin/cxx"
cd "$app"
sh -n src/disc-demo.sh
"$n8/bin/cc" -c "$workspace/app/compat/v273/entry.S" -o build/disc-entry.o
"$n8/bin/cc" -Wall -Wextra -Werror -O2 -c "$workspace/app/compat/v273/init.c" -o build/disc-init.o
make -j "${BUILD_JOBS:-4}" package SDK_ROOT="$sdk" CC="$n8/bin/cc" CXX="$n8/bin/cxx" \
    LVGL_LIB="$n8/lvgl/liblvgl.a" FREETYPE_LIB="$n8/freetype/.libs/libfreetype.a" \
    STARTUP_OBJECTS="build/disc-entry.o build/disc-init.o $n8/jsoncpp.o" \
    LDFLAGS="-nostdlib -rdynamic -no-pie -Wl,-e,disc_entry,--dynamic-linker=/lib/ld-linux-mipsn8.so.1,--disable-new-dtags" \
    NET_CPPFLAGS="-I$deps/target/usr/include/mipsel-linux-gnu -I$deps/target/usr/include -I$deps/jsoncpp-1.9.6/dist" \
    NET_LDLIBS="-Wl,-rpath-link,$fw/lib -Wl,-rpath-link,$fw/usr/lib $fw/usr/lib/libcurl.so.4 $fw/usr/lib/libexpat.so.1 $fw/usr/lib/libstdc++.so.6 $fw/lib/libgcc_s.so.1 $fw/lib/libc.so.6 $fw/lib/libm.so.6 $fw/lib/libpthread.so.0 $fw/lib/libdl.so.2" \
    TAGLIB_CPPFLAGS="-I$taglib/install/include/taglib" \
    TAGLIB_LDLIBS="$taglib/install/lib/libtag.a" \
    TAGLIB_LICENSE_DIR="$taglib/install/share/licenses/TagLib" \
    NET_CA_BUNDLE=/etc/ssl/certs/ca-certificates.crt
pkg="$app/build/tfcard/apps/fiio-disc-podcasts"
mkdir -p "$pkg/licenses"
install -m 0644 "$deps/jsoncpp-1.9.6/LICENSE" "$pkg/licenses/JsonCpp.txt"
install -m 0644 "$sdk/third_party/freetype/FTL.TXT" "$pkg/licenses/FreeType.txt"
install -m 0644 "$sdk/third_party/lvgl/LICENSE" "$pkg/licenses/LVGL.txt"
install -m 0644 "$sdk/third_party/lv_drivers/LICENSE" "$pkg/licenses/LVGL-drivers.txt"
