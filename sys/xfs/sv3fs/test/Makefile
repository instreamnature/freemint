#
# Makefile for the sv3fs test programs. Standalone, not part of the FreeMiNT
# build system.
#   sv3bench.tos  speed and data test of the SuperVidel 3 DDR area
#   sv3fping.tos  test of the sv3fs transport with PING requests
#

CC      = m68k-atari-mint-gcc
CFLAGS  = -m68060 -O2 -Wall -fomit-frame-pointer
LDFLAGS = -s

TARGETS = sv3bench.tos sv3fping.tos

all: $(TARGETS)

sv3bench.tos: sv3bench.c bench_copy.S
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

sv3fping.tos: sv3fping.c ../sv3fs_link.c bench_copy.S ../sv3fs_link.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(filter-out %.h,$^)

clean:
	rm -f $(TARGETS)

.PHONY: all clean
