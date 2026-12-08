# virtio-snd io-snd driver for QNX 8.0.
#
#   source ~/qnx800/qnxsdp-env.sh
#   make                    # x86_64 (default)
#   make ARCH=aarch64le     # aarch64 (virtio-sound-pci on an arm64 virt machine)
#
# Outputs in build/<arch>/:
#   sndrv-ctrl-virtio_snd.so   the io-snd driver DLL (goes in /lib/dll or io-snd's dll path)
#   vsnd-info                  diagnostic tool: lists streams, plays/captures without io-snd

ARCH ?= x86_64
ifeq ($(ARCH),aarch64le)
QCC_TARGET := gcc_ntoaarch64le
else
QCC_TARGET := gcc_ntox86_64
endif

CC := qcc -V$(QCC_TARGET)
OUT ?= build/$(ARCH)
CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -D_QNX_SOURCE -fPIC
LDLIBS := -lpci

CORE := virtio_pci.c vsnd.c
HDRS := virtio_pci.h vsnd.h

all: $(OUT)/sndrv-ctrl-virtio_snd.so $(OUT)/vsnd-info

$(OUT):
	mkdir -p $@

$(OUT)/sndrv-ctrl-virtio_snd.so: vsnd_io_snd.c $(CORE) $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -shared -Wl,-soname,sndrv-ctrl-virtio_snd.so -o $@ vsnd_io_snd.c $(CORE) $(LDLIBS)

$(OUT)/vsnd-info: vsnd_info.c $(CORE) $(HDRS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ vsnd_info.c $(CORE) $(LDLIBS) -lm

clean:
	rm -rf build

.PHONY: all clean
