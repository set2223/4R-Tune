ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is required)
endif

include $(DEVKITPRO)/libnx/switch_rules

OUT ?= $(CURDIR)/build
IPC := $(CURDIR)/../ipc
TARGET := $(OUT)/sys-tune-overlay
ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
VERSION := 2.4.5-4R

FLAGS := $(ARCH) -Os -g -Wall -Wextra -ffunction-sections -fdata-sections
CPPFLAGS += -isystem $(LIBNX)/include -I$(IPC) -Isource
CPPFLAGS += -isystem $(CURDIR)/../overlay/lib/include -DOVERLAY_VERSION=\"$(VERSION)\"
CPPFLAGS += -I$(CURDIR)/../common/minIni
PORTLIBS := $(DEVKITPRO)/portlibs/switch
CPPFLAGS += -isystem $(PORTLIBS)/include
CXXFLAGS += $(FLAGS) -std=c++23 -fno-exceptions -fno-rtti -fstack-usage
CFLAGS += $(FLAGS) -std=gnu17
comma := ,
TRACE_SYMBOLS := diagAbortWithResult nvGpuInit nvFenceInit nvMapInit nvAddressSpaceCreate
TRACE_SYMBOLS += nwindowSetDimensions nwindowConfigureBuffer nwindowSetTransform
TRACE_SYMBOLS += nwindowSetSwapInterval nwindowDequeueBuffer nwindowQueueBuffer
TRACE_SYMBOLS += ini_read
TRACE_SYMBOLS += jpeg_get_small jpeg_get_large jpeg_free_small jpeg_free_large
LDFLAGS += $(ARCH) -specs=$(LIBNX)/switch.specs -Wl,-Map,$(TARGET).map
LDFLAGS += $(addprefix -Wl$(comma)--wrap=,$(TRACE_SYMBOLS))
OBJECTS := $(OUT)/main.o $(OUT)/platform.o $(OUT)/renderer.o $(OUT)/startup_log.o $(OUT)/tune.o $(OUT)/shaders.o $(OUT)/font.o $(OUT)/frame_test.o
OBJECTS += $(OUT)/tune_client.o $(OUT)/game_name.o $(OUT)/tune_bridge.o $(OUT)/minIni.o $(OUT)/minGlue.o
OBJECTS += $(OUT)/media_tags.o $(OUT)/cover_decode.o $(OUT)/media_worker.o
OBJECTS += $(OUT)/overlay_ui.o $(OUT)/ui_view.o $(OUT)/touch_ui.o
OBJECTS += $(OUT)/tune_playlist.o $(OUT)/playlist_ui.o
OBJECTS += $(OUT)/appearance.o $(OUT)/i18n.o

$(OUT)/i18n.o: CPPFLAGS += -DSTAGE1_SYSTEM_LANGUAGE
# Keep the translated diagnostics within the loader's mapped text budget.
$(OUT)/frame_test.o $(OUT)/ui_view.o: CXXFLAGS += -Oz

.PHONY: all test
all: $(TARGET).ovl

test:
	$(CXX) $(CPPFLAGS) $(filter-out -fstack-usage,$(CXXFLAGS)) -fsyntax-only tests/*.cpp

$(TARGET).ovl: $(TARGET).elf $(TARGET).nacp
	elf2nro $< $@ --nacp=$(TARGET).nacp

$(TARGET).nacp: Makefile | $(OUT)
	nacptool --create "4R-Tune" "sys-tune" "$(VERSION)" $@

$(TARGET).elf: $(OBJECTS) Makefile
	$(CXX) $(LDFLAGS) $(OBJECTS) -L$(LIBNX)/lib -L$(PORTLIBS)/lib -ldeko3d -ljpeg -lpng -lz -lnx -o $@

# Retain unwind information for these files in the debug ELF only.
# This keeps the UI and workers within the loader's mapped NRO budget.
DEBUG_UNWIND := media_worker ui_view overlay_ui tune_client platform renderer font
$(addprefix $(OUT)/,$(addsuffix .o,$(DEBUG_UNWIND))): CXXFLAGS += -fno-unwind-tables -fno-asynchronous-unwind-tables

$(OUT)/%.o: source/%.cpp Makefile | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(OUT)/%.o: source/%.c Makefile | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/%.o: ../common/minIni/%.c Makefile | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/tune.o: $(IPC)/tune.c Makefile | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/panel.vert.dksh: shaders/panel.vert | $(OUT)
	uam -s vert -o $@ $<

$(OUT)/panel.frag.dksh: shaders/panel.frag shaders/latitude_pixel.glsl Makefile | $(OUT)
	sed -e '/#include "latitude_pixel.glsl"/r shaders/latitude_pixel.glsl' \
	    -e '/#include "latitude_pixel.glsl"/d' $< > $(OUT)/panel.expanded.frag
	uam -s frag -o $@ $(OUT)/panel.expanded.frag

$(OUT)/shaders.o: source/shaders.S $(OUT)/panel.vert.dksh $(OUT)/panel.frag.dksh Makefile
	$(CC) $(ARCH) -I$(OUT) -c $< -o $@

$(OUT):
	mkdir -p $@

-include $(OBJECTS:.o=.d)

