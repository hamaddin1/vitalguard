# VitalGuard — build with the QNX SDP 8.0 toolchain.
#
#   source ~/qnx800/qnxsdp-env.sh   (or your SDP location)
#   make                            # x86_64 binaries in ./bin
#
# Target: QNX 8.0, x86_64 (QEMU). For aarch64le use QCC_TARGET=gcc_ntoaarch64le.

QCC_TARGET ?= gcc_ntox86_64
CC      = qcc -V$(QCC_TARGET)
CFLAGS  = -Wall -Wextra -O2

BINS = bin/supervisor bin/sensor_sim bin/alarm_mgr bin/load_gen bin/vgctl

all: $(BINS)

bin/%: src/%.c src/vg_common.h
	@mkdir -p bin
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(BINS)

.PHONY: all clean
