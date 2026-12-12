# GridGuard for QNX 8.0
#
#   source ~/qnx800/qnxsdp-env.sh
#   make                    # x86_64 (QNX VM on VirtualBox/VMware/QEMU)
#   make ARCH=aarch64le     # Raspberry Pi 5 / aarch64 QEMU
#   make test               # host unit tests of the AI model (any OS, cc)
#
# Outputs go to build/$(ARCH)/

ARCH    ?= x86_64
CC      := qcc -Vgcc_nto$(ARCH)
CFLAGS  ?= -O2 -g
CFLAGS  += -Wall -Wextra -std=gnu11 -D_QNX_SOURCE -Iinclude
OUT     := build/$(ARCH)

DAEMON_SRC := src/gridguardd.c src/sampler.c src/sources.c src/tripout.c

all: $(OUT)/gridguardd $(OUT)/ggmon $(OUT)/ggload $(OUT)/ggai $(OUT)/ggpanel $(OUT)/ggweb

$(OUT):
	mkdir -p $@

$(OUT)/gridguardd: $(DAEMON_SRC) src/gg_internal.h include/gridguard.h | $(OUT)
	$(CC) $(CFLAGS) -o $@ $(DAEMON_SRC) -lslog2 -lsocket -lm

$(OUT)/ggmon: tools/ggmon.c include/gridguard.h | $(OUT)
	$(CC) $(CFLAGS) -o $@ tools/ggmon.c

$(OUT)/ggload: tools/ggload.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ tools/ggload.c

$(OUT)/ggai: tools/ggai.c tools/ggai_model.c tools/ggai_model.h tools/ggai_profile.h include/gridguard.h | $(OUT)
	$(CC) $(CFLAGS) -o $@ tools/ggai.c tools/ggai_model.c -lm

$(OUT)/ggpanel: tools/ggpanel.c include/gridguard.h | $(OUT)
	$(CC) $(CFLAGS) -o $@ tools/ggpanel.c

$(OUT)/ggweb: tools/ggweb.c tools/ggweb_page.h include/gridguard.h | $(OUT)
	$(CC) $(CFLAGS) -o $@ tools/ggweb.c -lsocket

# Host unit tests for the AI model (no QNX needed).
HOSTCC ?= cc
test:
	mkdir -p build/host
	$(HOSTCC) -std=c11 -Wall -Wextra -O2 -o build/host/test_ggai_model \
	    tests/test_ggai_model.c tools/ggai_model.c -lm
	./build/host/test_ggai_model
	$(HOSTCC) -std=c11 -Wall -Wextra -O2 -o build/host/test_ggai_profile \
	    tests/test_ggai_profile.c tools/ggai_model.c -lm
	./build/host/test_ggai_profile

# Copy binaries to a running QNX target:  make deploy TARGET=root@192.168.x.x
TARGET ?= qnxuser@localhost
deploy: all
	scp $(OUT)/gridguardd $(OUT)/ggmon $(OUT)/ggload $(OUT)/ggai $(OUT)/ggpanel $(OUT)/ggweb \
	    scripts/demo.sh scripts/test_ai_guard.sh scripts/compare_priority.sh $(TARGET):

clean:
	rm -rf build

.PHONY: all deploy clean test
