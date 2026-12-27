VERSION := 0.2

CC      ?= aarch64-linux-gnu-gcc
ifeq ($(origin CC),default)
CC      := aarch64-linux-gnu-gcc
endif
CFLAGS  ?= -O2
CFLAGS  += -Wall -I. -Ilvgl -Isrc -DLV_CONF_INCLUDE_SIMPLE -pthread
CPPFLAGS ?=
LDFLAGS ?=
XCC     ?= xtensa-esp32s3-elf-gcc
LDLIBS  += -lSDL2 -lcurl -lpthread -lm

MACHINE := $(shell $(CC) -dumpmachine)
BUILD   := build/$(MACHINE)
TARGET  := $(BUILD)/mesh-deck

LVGL_SRCS := $(shell find lvgl/src -name '*.c')
APP_SRCS  := $(wildcard src/*.c)
ED_SRCS   := $(wildcard ed25519/*.c)
OBJS      := $(patsubst %.c,$(BUILD)/%.o,$(LVGL_SRCS) $(APP_SRCS) $(ED_SRCS))

all: $(TARGET)

$(TARGET): $(OBJS)
	@echo "  LD  $@"
	@$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/lvgl/%.o: lvgl/%.c lv_conf.h
	@mkdir -p $(dir $@)
	@$(CC) $(CPPFLAGS) $(filter-out -Wall,$(CFLAGS)) -w -c $< -o $@

$(BUILD)/ed25519/%.o: ed25519/%.c $(wildcard ed25519/*.h)
	@mkdir -p $(dir $@)
	@$(CC) $(CPPFLAGS) $(filter-out -Wall,$(CFLAGS)) -w -c $< -o $@

$(BUILD)/src/main.o: src/main.c lv_conf.h $(wildcard src/*.h) Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -DVERSION='"$(VERSION)"' -c $< -o $@

$(BUILD)/%.o: %.c lv_conf.h $(wildcard src/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

test:
	@mkdir -p build
	gcc -O2 -g -Wall -Wextra -fsanitize=address,undefined -Isrc src/aes.c src/mesh.c src/hwnames.c src/regions.c src/store.c src/boards.c src/lora.c src/core.c src/sha256.c src/me.c src/relay.c src/roles.c src/battery.c src/core_me.c src/core_serve.c src/x25519.c src/gps.c $(wildcard ed25519/*.c) tests/mesh_test.c -lm -o build/mesh_test
	build/mesh_test

bridge:
	@mkdir -p build
	$(XCC) -Os -Wall -Wextra -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -mlongcalls -mtext-section-literals -nostdlib -Wl,-Ttext=0x40378000 -Wl,-Tbss=0x3fca0000 -Wl,-e,bridge -o build/bridge.elf bridge/esp32s3.c
	$(XCC:gcc=objcopy) -O binary -j .text build/bridge.elf build/bridge.bin
	@{ echo "#pragma once"; echo; echo "#include <stdint.h>"; echo; echo "#define BRIDGE_ADDRESS 0x40378000"; \
	printf '#define BRIDGE_ENTRY 0x%s\n\n' "$$($(XCC:gcc=nm) build/bridge.elf | awk '$$3 == "bridge" {print $$1}')"; \
	echo "static const uint8_t BRIDGE_CODE[] = {"; od -An -v -tx1 build/bridge.bin | sed -e 's/ \(..\)/0x\1, /g' -e 's/^/\t/' -e 's/ $$//'; echo "};"; } > src/bridge_code.h

clean:
	rm -rf build

.PHONY: all clean test bridge
