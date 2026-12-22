ifeq ($(OS),Windows_NT)
$(error Build inside Linux (WSL2 or Docker). The MIPS toolchain is a Linux x86_64 binary. See ../scripts/WSL_SETUP.md)
endif

# fiio-disc-podcasts: podcast client for Fiio Snowsky Disc (360x360 round screen).
# Build from this directory:  make package
# The SDK (toolchain, LVGL, FreeType, tinyalsa, libdisc_hw) is expected at ../sdk.

SDK_ROOT ?= ../sdk
THIRD_PARTY := $(SDK_ROOT)/third_party

TOOLCHAIN := $(SDK_ROOT)/toolchain/bin/mips-linux-gnu-
ifeq ($(wildcard $(TOOLCHAIN)gcc),)
CROSS_COMPILE ?= mips-linux-gnu-
else
CROSS_COMPILE ?= $(TOOLCHAIN)
endif
CC := $(CROSS_COMPILE)gcc

LVGL ?= $(THIRD_PARTY)/lvgl
FREETYPE ?= $(THIRD_PARTY)/freetype
LV_DRIVERS ?= $(THIRD_PARTY)/lv_drivers
DISC_HW ?= $(SDK_ROOT)

BACKEND ?= backend_net
ifeq ($(origin CXX),default)
CXX := $(CROSS_COMPILE)g++
endif
ifeq ($(BACKEND),backend_net)
# Supply target libraries from the MIPS sysroot or a dependency prefix.
NET_CPPFLAGS ?= $(if $(NET_PREFIX),-I$(NET_PREFIX)/include -I$(NET_PREFIX)/include/jsoncpp)
NET_LDLIBS ?= $(if $(NET_PREFIX),-L$(NET_PREFIX)/lib) -lcurl -lexpat -ljsoncpp
NET_CA_BUNDLE ?=
NET_RUNTIME_LIBS ?=
TAGLIB_CPPFLAGS ?= -I$(if $(NET_PREFIX),$(NET_PREFIX),/usr)/include/taglib
TAGLIB_LDLIBS ?= -ltag
TAGLIB_LICENSE_DIR ?=
ARTWORK_OBJECTS := build/media_cover.o build/cover_shrink.o
CPPFLAGS += $(TAGLIB_CPPFLAGS)
CPPFLAGS += $(NET_CPPFLAGS)
LDLIBS += $(TAGLIB_LDLIBS) $(NET_LDLIBS)
LINK := $(CXX)
else
CPPFLAGS += -DFIO_DISC_PODCASTS_DEMO
LINK := $(CC)
endif

CPPFLAGS += -I$(LVGL)/include -I$(LVGL)/include/lvgl/src
CPPFLAGS += -I$(FREETYPE)/include/freetype2
CPPFLAGS += -I$(LV_DRIVERS) -I$(LV_DRIVERS)/display -I$(LV_DRIVERS)/indev
CPPFLAGS += -I$(DISC_HW)/include
CPPFLAGS += -D_GNU_SOURCE -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE
CPPFLAGS += -DMAKE_SCREEN_RESOLUTION=2 -DMAKE_FBIO_WAITFORVSYNC -DLV_MAKE_BY_MIPS
CFLAGS += -O2 -Wall -Wextra -Werror -pthread -MMD -MP
LDLIBS += -pthread -lm -ldl

# The firmware loader is /lib/ld-linux-mipsn8.so.1 (glibc 2.28, FPXX/nan2008).
# PIE is not supported by that loader, keep -no-pie.
DYNAMIC_LINKER ?= /lib/ld-linux-mipsn8.so.1
LDFLAGS += -no-pie -Wl,--dynamic-linker=$(DYNAMIC_LINKER)

APP := fiio-disc-podcasts
TARGET := build/$(APP)-$(BACKEND)
PACKAGE_DIR := build/tfcard/apps/$(APP)
OBJECTS := build/main.o build/app.o build/ui.o build/thumbnail.o build/jpeg_stb.o \
           build/key_input.o build/screen_control.o \
           build/status_bar.o build/radio_ui.o build/text_keyboard.o build/localization.o \
           build/$(BACKEND).o $(ARTWORK_OBJECTS) build/fbdev.o build/evdev.o

DISC_HW_LIB := $(DISC_HW)/lib/libdisc_hw.so.1
LVGL_LIB ?= $(LVGL)/lib/liblvgl.a
FREETYPE_LIB ?= $(FREETYPE)/lib/libfreetype.a
# libdisc_hw uses tinyalsa internally, including in firmware builds where the
# app itself only calls the screen, key and battery interfaces.
TINYALSA_LIB ?= $(THIRD_PARTY)/tinyalsa/lib/libtinyalsa.so.1.1.1
LIBS := $(LVGL_LIB) $(FREETYPE_LIB) $(DISC_HW_LIB) $(TINYALSA_LIB)

.PHONY: all package clean verify

all: $(TARGET)

package: verify app.json icon.png src/disc-demo.sh
	mkdir -p $(PACKAGE_DIR)
	install -m 0755 $(TARGET) $(PACKAGE_DIR)/$(APP)
	install -m 0755 $(DISC_HW_LIB) $(PACKAGE_DIR)/libdisc_hw.so.1
	install -m 0755 $(TINYALSA_LIB) $(PACKAGE_DIR)/libtinyalsa.so.1
	install -m 0644 app.json $(PACKAGE_DIR)/app.json
	install -m 0644 icon.png $(PACKAGE_DIR)/icon.png
	install -m 0644 src/disc-demo.sh $(PACKAGE_DIR)/disc-demo.sh
	$(foreach lib,$(NET_RUNTIME_LIBS),install -m 0755 $(lib) $(PACKAGE_DIR)/;)
	$(if $(TAGLIB_LICENSE_DIR),install -D -m 0644 $(TAGLIB_LICENSE_DIR)/MPL.txt $(PACKAGE_DIR)/licenses/TagLib-MPL.txt)
	$(if $(TAGLIB_LICENSE_DIR),install -D -m 0644 $(TAGLIB_LICENSE_DIR)/Source.txt $(PACKAGE_DIR)/licenses/TagLib-source.txt)
	$(if $(NET_CA_BUNDLE),install -m 0644 $(NET_CA_BUNDLE) $(PACKAGE_DIR)/ca-certificates.crt)
	@echo "Package ready: $(PACKAGE_DIR)"
	@echo "Copy the $(APP) folder to the TF card: /apps/$(APP)/ then tap app.json in File browser."

verify: $(TARGET)
	@set -e; \
	for binary in $(TARGET) $(LIBS) $(NET_RUNTIME_LIBS) $(filter %.a,$(TAGLIB_LDLIBS)); do \
	    if ! LC_ALL=C $(CROSS_COMPILE)readelf -h "$$binary" | \
	        awk '/Flags:/ { found = 1; if ($$0 !~ /nan2008/) bad = 1 } END { exit !found || bad }'; then \
	        printf '%s\n' "Incompatible MIPS ABI: $$binary must be built for NaN2008." >&2; \
	        exit 1; \
	    fi; \
	done
	file $(TARGET)
	@$(CROSS_COMPILE)readelf -V $(TARGET) | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -n 3

$(TARGET): $(STARTUP_OBJECTS) $(OBJECTS) $(LIBS) Makefile
	$(LINK) $(LDFLAGS) -Wl,-rpath,'$$ORIGIN' $(STARTUP_OBJECTS) $(OBJECTS) $(LIBS) $(LDLIBS) -o $@

build/%.o: src/%.cpp | build
	$(CXX) $(CPPFLAGS) $(CFLAGS) -std=c++11 -c $< -o $@

build/%.o: src/%.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/fbdev.o: $(LV_DRIVERS)/display/fbdev.c | build
	$(CC) $(CPPFLAGS) $(filter-out -Wextra -Werror,$(CFLAGS)) -c $< -o $@

build/backend_net.o: src/audio_transfer.h

build/thumbnail.o: src/jpeg_stb.h src/stb_image.h

# Upstream stb_image is not -Werror clean; it only provides the JPEG fallback
# decoder for thumbnails and embedded covers.
build/jpeg_stb.o: src/jpeg_stb.c src/jpeg_stb.h src/stb_image.h | build
	$(CC) $(CPPFLAGS) $(filter-out -Wextra -Werror,$(CFLAGS)) -c $< -o $@

build/evdev.o: $(LV_DRIVERS)/indev/evdev.c | build
	$(CC) $(CPPFLAGS) $(filter-out -Wextra -Werror,$(CFLAGS)) -c $< -o $@

build:
	mkdir -p $@

clean:
	rm -rf build

-include $(OBJECTS:.o=.d)
