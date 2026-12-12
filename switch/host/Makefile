# PC test build of the Switch app (no devkitPro needed). Runs the same code against a folder
# that mimics an SD card. Needs gcc or clang and make.
#   make -C switch/host
#   ./switch/host/lumi-switch2-fix-host /path/to/sd-card-copy
CC     ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Wno-format-truncation

SRC := ../source/app.c ../source/patcher.c ../source/sha256.c ../lz4/lz4.c ../lz4/lz4hc.c host_main.c

lumi-switch2-fix-host: $(SRC) $(wildcard ../source/*.h)
	$(CC) $(CFLAGS) -I../source -I../lz4 -o $@ $(SRC)

clean:
	rm -f lumi-switch2-fix-host

.PHONY: clean
