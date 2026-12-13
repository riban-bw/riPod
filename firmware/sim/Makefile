# Desktop simulator build: `make` -> build/ipodsim (headless, scripted).
# `make gui` / `make fatgui` add the interactive SDL2 window (needs libsdl2-dev).
# `make web WEB_CARD=<card_dir>` builds the browser version (needs emcc).
CC      ?= cc
TREMOR  := ../third_party/tremor
DECODERS := -I../third_party/minimp3 -I../third_party/dr_libs
CORE    := ../src/core
BUILD   := build

TREMOR_SRC := bitwise.c codebook.c dsp.c floor0.c floor1.c floor_lookup.c \
              framing.c info.c mapping0.c mdct.c misc.c res012.c vorbisfile.c
CORE_SRC   := $(wildcard $(CORE)/*.c)
SIM_SRC    := sim_main.c sim_hal.c

CFLAGS  += $(EXTRA) -O2 -g -Wall -Wextra -Wno-unused-parameter \
           -I$(CORE) -I$(TREMOR) $(DECODERS) -DHAVE_ALLOCA_H -fsanitize=address,undefined
TFLAGS  := -O2 -g -w -I$(TREMOR) -DHAVE_ALLOCA_H -fsanitize=address

OBJS := $(addprefix $(BUILD)/core_,$(notdir $(CORE_SRC:.c=.o))) \
        $(addprefix $(BUILD)/tremor_,$(TREMOR_SRC:.c=.o)) \
        $(addprefix $(BUILD)/,$(SIM_SRC:.c=.o))

$(BUILD)/ipodsim: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ -lm

$(BUILD)/core_%.o: $(CORE)/%.c $(wildcard $(CORE)/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<
# The third-party decoders (minimp3, dr_flac): AddressSanitizer, but not
# UBSan, whose reports there are about the libraries' deliberate tricks.
$(BUILD)/core_codec_impl.o: $(CORE)/codec_impl.c | $(BUILD)
	$(CC) $(CFLAGS) -fno-sanitize=undefined -w -c -o $@ $<
$(BUILD)/tremor_%.o: $(TREMOR)/%.c | $(BUILD)
	$(CC) $(TFLAGS) -c -o $@ $<
$(BUILD)/%.o: %.c sim.h $(wildcard $(CORE)/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<
$(BUILD):
	mkdir -p $@

# Decoder checks (run_tests.sh): the core and the simulator HAL.
$(BUILD)/test_codec: $(filter-out $(BUILD)/sim_main.o,$(OBJS)) $(BUILD)/test_codec.o
	$(CC) $(CFLAGS) -o $@ $^ -lm

# ---- FatFs-backed variants: same core, but files live in an exFAT image ----
FATFS_SRC := ../third_party/fatfs/source
FBUILD    := $(BUILD)-fatfs
FFLAGS    := -O2 -g -w -I$(FBUILD)/fatfs -I$(CORE) -DFATFS_HOST_TEST -fsanitize=address

$(FBUILD)/fatfs/ff.h: $(FATFS_SRC)/ff.h
	mkdir -p $(FBUILD)/fatfs
	cp $(FATFS_SRC)/ff.c $(FATFS_SRC)/ff.h $(FATFS_SRC)/ffunicode.c $(FATFS_SRC)/diskio.h $(FATFS_SRC)/ffconf.h $(FBUILD)/fatfs/
	sed -i 's/^#define FF_USE_MKFS\t\t0/#define FF_USE_MKFS\t\t1/' $(FBUILD)/fatfs/ffconf.h

FAT_OBJS := $(FBUILD)/ff.o $(FBUILD)/ffunicode.o $(FBUILD)/ffsystem.o $(FBUILD)/diskio_image.o

$(FBUILD)/ff.o: $(FBUILD)/fatfs/ff.h
	$(CC) $(FFLAGS) -c -o $@ $(FBUILD)/fatfs/ff.c
$(FBUILD)/ffunicode.o: $(FBUILD)/fatfs/ff.h
	$(CC) $(FFLAGS) -c -o $@ $(FBUILD)/fatfs/ffunicode.c
$(FBUILD)/ffsystem.o: ../src/target/ffsystem.c $(FBUILD)/fatfs/ff.h
	$(CC) $(FFLAGS) -c -o $@ $<
$(FBUILD)/diskio_image.o: diskio_image.c $(FBUILD)/fatfs/ff.h
	$(CC) $(FFLAGS) -c -o $@ $<
$(FBUILD)/vfs_fatfs.o: ../src/target/vfs_fatfs.c $(FBUILD)/fatfs/ff.h
	$(CC) $(FFLAGS) -Wall -Wextra -c -o $@ $<
$(FBUILD)/sim_hal.o: sim_hal.c sim.h $(wildcard $(CORE)/*.h)
	$(CC) $(CFLAGS) -DSIM_FATFS -c -o $@ $<
$(FBUILD)/sim_main.o: sim_main.c sim.h $(wildcard $(CORE)/*.h)
	$(CC) $(CFLAGS) -DSIM_FATFS -c -o $@ $<

$(FBUILD)/mkimage: mkimage.c $(FAT_OBJS)
	$(CC) $(FFLAGS) -o $@ $^
$(FBUILD)/ipodsim: $(filter-out $(BUILD)/sim_hal.o $(BUILD)/sim_main.o,$(OBJS)) \
                   $(FBUILD)/sim_hal.o $(FBUILD)/sim_main.o $(FBUILD)/vfs_fatfs.o $(FAT_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ -lm

fatsim: $(FBUILD)/ipodsim $(FBUILD)/mkimage
.PHONY: fatsim

# ---- Interactive SDL2 frontend ----
SDL_CFLAGS = $(shell pkg-config --cflags sdl2 2>/dev/null || sdl2-config --cflags)
SDL_LIBS   = $(shell pkg-config --libs sdl2 2>/dev/null || sdl2-config --libs)

$(BUILD)/sim_gui.o: sim_gui.c sim.h $(wildcard $(CORE)/*.h) | $(BUILD)
	$(CC) $(CFLAGS) $(SDL_CFLAGS) -c -o $@ $<
$(BUILD)/ipodsim-gui: $(filter-out $(BUILD)/sim_main.o,$(OBJS)) $(BUILD)/sim_gui.o
	$(CC) $(CFLAGS) -o $@ $^ $(SDL_LIBS) -lm
$(FBUILD)/sim_gui.o: sim_gui.c sim.h $(wildcard $(CORE)/*.h)
	$(CC) $(CFLAGS) $(SDL_CFLAGS) -DSIM_FATFS -c -o $@ $<
$(FBUILD)/ipodsim-gui: $(filter-out $(BUILD)/sim_hal.o $(BUILD)/sim_main.o,$(OBJS)) \
                       $(FBUILD)/sim_hal.o $(FBUILD)/sim_gui.o $(FBUILD)/vfs_fatfs.o $(FAT_OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(SDL_LIBS) -lm

gui: $(BUILD)/ipodsim-gui
fatgui: $(FBUILD)/ipodsim-gui $(FBUILD)/mkimage
.PHONY: gui fatgui

# ---- Browser build (Emscripten + its SDL2 port) ----
# The card folder is packed into the page's virtual filesystem at /card.
EMCC     ?= emcc
WEB      := $(BUILD)-web
WEB_CARD ?= /tmp/card
WEB_SRC  := $(CORE_SRC) $(addprefix $(TREMOR)/,$(TREMOR_SRC)) sim_hal.c sim_gui.c

$(WEB)/index.html: $(WEB_SRC) web_shell.html sim.h $(wildcard $(CORE)/*.h)
	mkdir -p $(WEB)
	$(EMCC) -O2 -w -I$(CORE) -I$(TREMOR) $(DECODERS) -DHAVE_ALLOCA_H \
	    -sUSE_SDL=2 -sASYNCIFY -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=2MB \
	    --preload-file $(WEB_CARD)@/card --shell-file web_shell.html \
	    -o $@ $(WEB_SRC) -lm

web: $(WEB)/index.html
.PHONY: web

clean:
	rm -rf build build-fatfs build-web
.PHONY: clean
