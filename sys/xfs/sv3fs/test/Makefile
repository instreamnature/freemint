#
# Makefile for sv3bench.tos, a TOS speed test of the SuperVidel 3 DDR area.
# Standalone, not part of the FreeMiNT build system.
#

CC      = m68k-atari-mint-gcc
CFLAGS  = -m68060 -O2 -Wall -fomit-frame-pointer
LDFLAGS = -s

TARGET  = sv3bench.tos
SRCS    = sv3bench.c bench_copy.S

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(SRCS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
