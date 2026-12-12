/*
 * ikbdpaus.tos - test of the IKBD direction Falcon -> keyboard on SV3.
 *
 * Sends PAUSE OUTPUT (0x13) to the IKBD with Ikbdws(), waits a number of
 * seconds, and then sends RESUME (0x11). While the IKBD is paused, the
 * keyboard and the mouse should be dead. Keys pressed during the pause
 * are buffered in the IKBD and arrive after the resume.
 *
 * On SV3 both bytes should also show up in the IKBD sniff FIFO
 * (PS register 0x44A30048).
 *
 * Usage: ikbdpaus [seconds]     (default 5, 1..60)
 *
 * Runs under plain TOS and under FreeMiNT. Standalone, not part of the
 * FreeMiNT build system.
 */

#include <stdlib.h>
#include <osbind.h>

#define IKBD_PAUSE   0x13
#define IKBD_RESUME  0x11

#define HZ_200       ((volatile unsigned long *) 0x4BAL)

static void
say (const char *s)
{
	(void) Cconws (s);
}

static long
read_hz200 (void)
{
	return (long) *HZ_200;
}

static unsigned long
ticks (void)
{
	return (unsigned long) Supexec (read_hz200);
}

/* Busy wait, in 1/200 s ticks */
static void
wait_ticks (unsigned long n)
{
	unsigned long start = ticks ();

	while (ticks () - start < n)
		;
}

static void
print_num (int n)
{
	char buf[4];
	int i = 0;

	if (n >= 10)
		buf[i++] = '0' + n / 10;
	buf[i++] = '0' + n % 10;
	buf[i] = '\0';
	say (buf);
}

static void
send_byte (unsigned char b)
{
	/* Ikbdws() sends count + 1 bytes */
	(void) Ikbdws (0, &b);
}

int
main (int argc, char **argv)
{
	int secs = 5;
	int s;

	if (argc > 1)
	{
		secs = atoi (argv[1]);
		if (secs < 1)
			secs = 1;
		if (secs > 60)
			secs = 60;
	}

	say ("IKBD pause test: 0x13, wait, 0x11.\r\n");
	say ("Release all keys. Pausing in 2 s...\r\n");
	wait_ticks (2 * 200);

	send_byte (IKBD_PAUSE);
	say ("Sent 0x13 (pause). Keyboard and mouse should be dead for ");
	print_num (secs);
	say (" s.\r\n");

	for (s = secs; s > 0; s--)
	{
		print_num (s);
		say (" ");
		wait_ticks (200);
	}

	send_byte (IKBD_RESUME);
	say ("\r\nSent 0x11 (resume). Keyboard and mouse should work again.\r\n");

	return 0;
}
