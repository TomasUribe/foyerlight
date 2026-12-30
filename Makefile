# Builds foyerlight.nro. Run through ./build_switch.sh (devkitPro in Docker).
ifeq ($(strip $(DEVKITPRO)),)
$(error Set DEVKITPRO, or run ./build_switch.sh)
endif
TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules
APP_TITLE   := Foyerlight
APP_AUTHOR  := Papux200
APP_VERSION := 0.3.0
# TEST=1 builds a scripted NRO for emulator runs, separate from the real one
OUT   := build/switch$(if $(TEST),-test)
NRO   := $(if $(TEST),build/foyerlight-test.nro,foyerlight.nro)
SRC   := $(wildcard src/core/*.cpp src/torrent/*.cpp src/media/*.cpp src/app/*.cpp)
OBJ   := $(SRC:%.cpp=$(OUT)/%.o)
ARCH  := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
P     := $(PORTLIBS)
CXXFLAGS := -std=gnu++17 -O2 -g -Wall -ffunction-sections -fdata-sections $(ARCH) -D__SWITCH__ -I$(LIBNX)/include -I$(P)/include -I$(P)/include/freetype2 -I$(P)/include/SDL2 -MMD -MP $(if $(TEST),-DFOYERLIGHT_TEST)
PKG   := $(P)/bin/aarch64-none-elf-pkg-config
LIBS  := $(shell $(PKG) --static --libs mpv sdl2 libarchive libcurl freetype2 libwebp libjpeg libpng) -lGLESv2 -lEGL -lglapi -ldrm_nouveau -lnx -lm
all: $(NRO)
$(NRO): $(OUT)/foyerlight.elf $(OUT)/foyerlight.nacp icon.jpg $(wildcard romfs/fonts/*)
	elf2nro $< $@ --icon=icon.jpg --nacp=$(OUT)/foyerlight.nacp --romfsdir=romfs
$(OUT)/foyerlight.nacp: Makefile
	@mkdir -p $(@D); nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@
$(OUT)/foyerlight.elf: $(OBJ)
	$(CXX) -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,--wrap=socket -Wl,-Map,$(OUT)/foyerlight.map $^ -L$(P)/lib -L$(LIBNX)/lib $(LIBS) -o $@
$(OUT)/%.o: %.cpp
	@mkdir -p $(@D); $(CXX) $(CXXFLAGS) -c $< -o $@
clean:
	rm -rf $(OUT) $(NRO)
-include $(OBJ:.o=.d)
