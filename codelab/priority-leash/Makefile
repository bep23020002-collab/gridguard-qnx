# priority-leash codelab: build pulseloop and untrusted for a QNX 8.0 target.
#
#   source ~/qnx800/qnxsdp-env.sh     (Windows: C:\qnx800\qnxsdp-env.bat)
#   make                              # x86_64 VM (VirtualBox / QEMU)
#   make ARCH=aarch64le               # Raspberry Pi 5 / aarch64 QEMU

ARCH   ?= x86_64
CC     := qcc -Vgcc_nto$(ARCH)
CFLAGS ?= -O2 -g
CFLAGS += -Wall -Wextra -std=gnu11 -D_QNX_SOURCE

all: pulseloop untrusted

pulseloop: pulseloop.c
	$(CC) $(CFLAGS) -o $@ $<

untrusted: untrusted.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f pulseloop untrusted

.PHONY: all clean
