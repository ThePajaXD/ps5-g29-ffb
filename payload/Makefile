# SPDX-License-Identifier: GPL-3.0-or-later
# Build wheelpad-ffb.elf for PS5 using ps5-payload-sdk + llvm@18

ifndef PS5_PAYLOAD_SDK
$(error PS5_PAYLOAD_SDK is not set)
endif

CC     := $(PS5_PAYLOAD_SDK)/bin/prospero-clang
STRIP  ?= llvm-strip
CFLAGS := -Wall -Wextra -Werror -O2 -g
SRCS   := wheelpad.c wheelpad_ffb.c gta6_telemetry.c wheelpad_map.c wheelpad_ctl.c wheelpad_web.c probe_common.c
OUT    := wheelpad-ffb.elf

all: $(OUT)

$(OUT): $(SRCS) wheelpad_ffb.h gta6_telemetry.h gta6_vehicles.h wheelpad_map.h wheelpad_ctl.h wheelpad_web.h g29_layout.h probe_common.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) -lpthread
	$(STRIP) --strip-debug $@

.PHONY: all
