# GridGuard for QNX 8.0
#
#   source ~/qnx800/qnxsdp-env.sh
#   make                    # x86_64 (QNX VM on VirtualBox/VMware/QEMU)
#   make ARCH=aarch64le     # Raspberry Pi 5 / aarch64 QEMU
#
# Outputs go to build/$(ARCH)/

ARCH    ?= x86_64
CC      := qcc -Vgcc_nto$(ARCH)
CFLAGS  ?= -O2 -g
CFLAGS  += -Wall -Wextra -std=gnu11 -D_QNX_SOURCE -Iinclude
OUT     := build/$(ARCH)

DAEMON_SRC := src/gridguardd.c src/sampler.c src/sources.c

all: $(OUT)/gridguardd $(OUT)/ggmon $(OUT)/ggload

$(OUT):
	mkdir -p $@

$(OUT)/gridguardd: $(DAEMON_SRC) src/gg_internal.h include/gridguard.h | $(OUT)
	$(CC) $(CFLAGS) -o $@ $(DAEMON_SRC) -lslog2 -lsocket -lm

$(OUT)/ggmon: tools/ggmon.c include/gridguard.h | $(OUT)
	$(CC) $(CFLAGS) -o $@ tools/ggmon.c

$(OUT)/ggload: tools/ggload.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ tools/ggload.c

# Copy binaries to a running QNX target:  make deploy TARGET=root@192.168.x.x
TARGET ?= qnxuser@localhost
deploy: all
	scp $(OUT)/gridguardd $(OUT)/ggmon $(OUT)/ggload scripts/demo.sh $(TARGET):

clean:
	rm -rf build

.PHONY: all deploy clean
