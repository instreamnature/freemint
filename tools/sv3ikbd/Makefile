#
# Makefile for ikbdpaus.tos, a TOS test program for the IKBD
# interception on SV3 (direction Falcon -> keyboard).
# Standalone, not part of the FreeMiNT build system.
#

CC      = m68k-atari-mint-gcc
CFLAGS  = -m68020-60 -O2 -Wall -fomit-frame-pointer
LDFLAGS = -s

TARGET  = ikbdpaus.tos
SRCS    = ikbdpaus.c

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(SRCS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
