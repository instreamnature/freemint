/*
 * sv3bench.c
 *
 * Speed test for the shared DDR3 area of the SuperVidel 3, as seen from the
 * 68060. It measures the transfers that sv3fs will do: copying 64 KB blocks
 * between FastRAM and the DDR area, in both directions, with
 *
 *   move.l     one move.l per loop iteration (like a plain C loop),
 *   move.l x16 unrolled, 16 move.l per iteration,
 *   movem.l    8 registers at a time,
 *   MOVE16     16-byte bursts,
 *
 * plus pure writes (fill) and pure reads of the DDR area, and FastRAM to
 * FastRAM as a reference. At the end it writes patterns to the DDR area and
 * reads them back to check that the data arrives correctly.
 *
 * The default test area is 0x9F100000..0x9F2FFFFF (2 MB), which is the part
 * of the 16 MB area that sv3fs plans to use. It does not overlap the slots of
 * sv3eth (0x9F000000..0x9F03FFFF), so the network keeps working. The 64 KB
 * blocks are taken in turn from the whole area, so that the read cache of the
 * FPGA bridge does not serve the same data again and again. With a small
 * area (-w 64) the effect of the read cache can be seen.
 *
 * Time is measured with the 200 Hz timer (_hz_200). Each test runs for
 * about two seconds (option -t), so the resolution of 5 ms does not matter.
 * Interrupts stay on, so the numbers include the normal interrupt load.
 * MB/s means 1 000 000 bytes per second.
 *
 * The timed loops run through Supexec, the rest of the program in user mode.
 * Runs under plain TOS and under FreeMiNT. Under TOS, do not run it with
 * NVDI loaded (no text output reaches the screen on SuperVidel 3 modes).
 *
 * Usage: SV3BENCH.TOS [-t seconds] [-w window_kb] [-a hexaddr] [-v] [-n]
 *   -t  seconds per test (default 2)
 *   -w  size of the DDR test area in KB, multiple of 64 (default 2048)
 *   -a  start of the DDR test area (default 9F100000). Must be 16-byte
 *       aligned. Careful: everything in the area is overwritten.
 *   -v  verification only, no speed tests
 *   -n  no pauses for key presses
 *
 * The verification writes the area in one way and reads it back in another
 * (six combinations with random data, then two with 00000000/FFFFFFFF
 * alternating between the words of a line, the worst case for a burst).
 * For a pass with errors it shows the errors per longword in the 16-byte
 * line, how many bad values are the data of the previous pass or of another
 * word in the same line, and how many are still bad when read again with
 * move.l and with the same method. Per bad bit it tells 0->1 from 1->0 and
 * whether the bad bit equals the bit of the next or the previous word in the
 * line. Per data bit it shows how often a bit that is 0 in a word and 1 in
 * the next word of the burst was read wrong (and the same for 1 then 0).
 * At the end a summary shows one line per pass and the bit tables summed
 * over all passes that read random data with MOVE16.
 *
 * Requires a 68040 or 68060 (MOVE16) and a SuperVidel 3. Without a
 * SuperVidel 3 the DDR access gives a bus error.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <osbind.h>

#define BLOCK		65536UL			/* bytes per copy call */
#define DEF_BASE	0x9F100000UL
#define DEF_WINDOW	(2048UL * 1024UL)
#define DDR_START	0x9F000000UL		/* whole shared area */
#define DDR_END		0xA0000000UL
#define SV3ETH_END	0x9F040000UL		/* end of the sv3eth slots */

#define HZ200		(*(volatile unsigned long *)0x4BAUL)
#define COOKIE_JAR	(*(unsigned long **)0x5A0UL)

/* bench_copy.S */
void bc_copy_long(const void *src, void *dst, unsigned long bytes);
void bc_copy_long16(const void *src, void *dst, unsigned long bytes);
void bc_copy_movem(const void *src, void *dst, unsigned long bytes);
void bc_copy_move16(const void *src, void *dst, unsigned long bytes);
void bc_fill_long16(void *dst, unsigned long bytes);
unsigned long bc_read_long16(const void *src, unsigned long bytes);

typedef void (*copy_fn)(const void *, void *, unsigned long);

enum kind { TO_DDR, FROM_DDR, FILL_DDR, READ_DDR, FAST_FAST };

struct test {
	const char *name;
	enum kind kind;
	copy_fn fn;
};

static const struct test tests[] = {
	{ "FastRAM -> DDR   move.l    ", TO_DDR,    bc_copy_long },
	{ "FastRAM -> DDR   move.l x16", TO_DDR,    bc_copy_long16 },
	{ "FastRAM -> DDR   movem.l   ", TO_DDR,    bc_copy_movem },
	{ "FastRAM -> DDR   MOVE16    ", TO_DDR,    bc_copy_move16 },
	{ "DDR write only   move.l x16", FILL_DDR,  NULL },
	{ "DDR -> FastRAM   move.l    ", FROM_DDR,  bc_copy_long },
	{ "DDR -> FastRAM   move.l x16", FROM_DDR,  bc_copy_long16 },
	{ "DDR -> FastRAM   movem.l   ", FROM_DDR,  bc_copy_movem },
	{ "DDR -> FastRAM   MOVE16    ", FROM_DDR,  bc_copy_move16 },
	{ "DDR read only    move.l x16", READ_DDR,  NULL },
	{ "FastRAM -> Fast  move.l x16", FAST_FAST, bc_copy_long16 },
	{ "FastRAM -> Fast  MOVE16    ", FAST_FAST, bc_copy_move16 },
};
#define NTESTS	(sizeof(tests) / sizeof(tests[0]))

/* Parameters and results for the Supexec routines */
static unsigned long ddr_base = DEF_BASE;
static unsigned long ddr_window = DEF_WINDOW;
static unsigned long run_ticks = 400;
static unsigned char *fast1, *fast2;		/* 64 KB each, 16-byte aligned */

static const struct test *cur_test;
static unsigned long res_bytes, res_ticks, res_dummy;

/* Data patterns of the verification passes */
enum vpat {
	PAT_HASH,	/* hash of address and pass, all 32 bits vary */
	PAT_0F0F,	/* 00000000 FFFFFFFF 00000000 FFFFFFFF per 16-byte line */
	PAT_F0F0	/* FFFFFFFF 00000000 FFFFFFFF 00000000 per 16-byte line */
};

/* Verification passes: how the DDR area is written and read back */
struct vpass {
	const char *name;
	copy_fn wr, rd;
	const char *rd_name;
	enum vpat pat;
};

static const struct vpass vpasses[] = {
	{ "wr MOVE16     rd move.l    ", bc_copy_move16, bc_copy_long,   "move.l",     PAT_HASH },
	{ "wr move.l     rd MOVE16    ", bc_copy_long,   bc_copy_move16, "MOVE16",     PAT_HASH },
	{ "wr move.l x16 rd move.l x16", bc_copy_long16, bc_copy_long16, "move.l x16", PAT_HASH },
	{ "wr MOVE16     rd MOVE16    ", bc_copy_move16, bc_copy_move16, "MOVE16",     PAT_HASH },
	{ "wr movem.l    rd MOVE16    ", bc_copy_movem,  bc_copy_move16, "MOVE16",     PAT_HASH },
	{ "wr move.l x16 rd MOVE16    ", bc_copy_long16, bc_copy_move16, "MOVE16",     PAT_HASH },
	/* worst case for the data lines: every bit toggles between the beats
	 * of a burst (written with move.l x16) */
	{ "wr 0/F/0/F    rd MOVE16    ", bc_copy_long16, bc_copy_move16, "MOVE16",     PAT_0F0F },
	{ "wr F/0/F/0    rd MOVE16    ", bc_copy_long16, bc_copy_move16, "MOVE16",     PAT_F0F0 },
};
#define NVPASSES	(sizeof(vpasses) / sizeof(vpasses[0]))

#define MAX_FIRST	4

/* Results of one verification pass */
struct vstat {
	unsigned long errors;		/* bad words on the first read */
	unsigned long up, down;		/* bad bits 0->1 and 1->0, all words */
	unsigned long like_next;	/* bad bits equal to the bit of the next
					 * word in the line (words +0..+8) */
	unsigned long like_prev;	/* bad bits equal to the bit of the
					 * previous word in the line (+4..+C) */
	/* Per data bit, words +0..+8 only (they have a next word in the burst):
	 * chances = this word has 0 (1) and the next word 1 (0),
	 * hits = such a bit was read wrong. */
	unsigned long chance01[32], hit01[32];
	unsigned long chance10[32], hit10[32];
	unsigned long pos[4];		/* errors per longword in the 16-byte line */
	unsigned long stale;		/* got == what the previous pass wrote */
	unsigned long other_word;	/* got == wanted value of another word
					 * in the same 16-byte line */
	unsigned long reread_long;	/* still bad when read again with move.l */
	unsigned long reread_same;	/* still bad when read again with the
					 * same method as the first read */
	unsigned long nfirst;
	unsigned long first_addr[MAX_FIRST];
	unsigned long first_want[MAX_FIRST];
	unsigned long first_got[MAX_FIRST];
};

static struct vstat vs;
static int ver_pass;

/* Kept from every pass for the summary at the end */
struct vsum {
	unsigned long errors, like_next, like_prev, up, down;
};
static struct vsum vsums[NVPASSES];

/* Per data bit, summed over the passes that read random data with MOVE16 */
static unsigned long sum_chance01[32], sum_hit01[32];
static unsigned long sum_chance10[32], sum_hit10[32];
static unsigned long sum_down;

static unsigned long cpu_cookie;

/* ------------------------------------------------------------------------ */

static long read_cpu_cookie(void)
{
	unsigned long *jar = COOKIE_JAR;

	cpu_cookie = 0;
	if (jar) {
		for (; jar[0]; jar += 2) {
			if (jar[0] == 0x5F435055UL) {	/* '_CPU' */
				cpu_cookie = jar[1];
				break;
			}
		}
	}
	return 0;
}

/* One test: repeat 64 KB blocks until run_ticks have passed. */
static long run_test(void)
{
	const struct test *t = cur_test;
	unsigned long nblocks = ddr_window / BLOCK;
	unsigned long blk = 0, bytes = 0, start, now, sum = 0;
	unsigned char *ddr;

	/* start on a tick edge */
	start = HZ200;
	while (HZ200 == start)
		;
	start = HZ200;

	do {
		ddr = (unsigned char *)(ddr_base + blk * BLOCK);
		if (++blk >= nblocks)
			blk = 0;

		switch (t->kind) {
		case TO_DDR:	t->fn(fast1, ddr, BLOCK); break;
		case FROM_DDR:	t->fn(ddr, fast1, BLOCK); break;
		case FILL_DDR:	bc_fill_long16(ddr, BLOCK); break;
		case READ_DDR:	sum += bc_read_long16(ddr, BLOCK); break;
		case FAST_FAST:	t->fn(fast1, fast2, BLOCK); break;
		}
		bytes += BLOCK;
		now = HZ200;
	} while (now - start < run_ticks);

	res_bytes = bytes;
	res_ticks = now - start;
	res_dummy = sum;
	return 0;
}

/* ------------------------------------------------------------------------ */
/* Verification */

/*
 * Value written to the longword at addr in a pass. With PAT_HASH it is a
 * hash of address and pass, so every bit is 0 or 1 at random, independent of
 * the position in the line, and a stale value from the previous pass, or a
 * value from another word, can be recognised.
 */
static unsigned long pattern(unsigned long addr, int pass)
{
	unsigned long x;

	if (pass < 0)
		return 0;
	switch (vpasses[pass].pat) {
	case PAT_0F0F:
		return (addr & 4) ? 0xFFFFFFFFUL : 0;
	case PAT_F0F0:
		return (addr & 4) ? 0 : 0xFFFFFFFFUL;
	default:
		break;
	}
	/* lowbias32 hash by Chris Wellons */
	x = addr ^ ((unsigned long)pass * 0x9E3779B9UL);
	x ^= x >> 16;
	x *= 0x7FEB352DUL;
	x ^= x >> 15;
	x *= 0x846CA68BUL;
	x ^= x >> 16;
	return x;
}

/* Add one to cnt[bit] for every bit set in mask. */
static void count_bits(unsigned long *cnt, unsigned long mask)
{
	int bit;

	for (bit = 0; mask; bit++, mask >>= 1)
		if (mask & 1)
			cnt[bit]++;
}

/* Count the set bits in mask. */
static unsigned long popcount(unsigned long mask)
{
	unsigned long n = 0;

	for (; mask; mask &= mask - 1)
		n++;
	return n;
}

/* Count the errors in one 64 KB block read back into buf from DDR at a. */
static unsigned long check_block(const unsigned long *buf, unsigned long a,
				 int detail)
{
	unsigned long i, n = 0;
	unsigned long prev = 0, want = pattern(a, ver_pass);

	for (i = 0; i < BLOCK / 4; i++) {
		unsigned long addr = a + i * 4;
		unsigned long got = buf[i];
		unsigned long next = pattern(addr + 4, ver_pass), diff;
		int k, has_next = (i & 3) != 3;

		if (detail && has_next) {
			unsigned long c01 = ~want & next;
			unsigned long c10 = want & ~next;

			count_bits(vs.chance01, c01);
			count_bits(vs.chance10, c10);
			count_bits(vs.hit01, c01 & (want ^ got));
			count_bits(vs.hit10, c10 & (want ^ got));
		}

		if (got == want)
			goto next_word;
		n++;
		if (!detail)
			goto next_word;

		diff = want ^ got;
		vs.up += popcount(diff & got);
		vs.down += popcount(diff & want);
		if (has_next)
			vs.like_next += popcount(diff & ~(got ^ next));
		if (i & 3)
			vs.like_prev += popcount(diff & ~(got ^ prev));
		vs.pos[i & 3]++;

		if (ver_pass > 0 && got == pattern(addr, ver_pass - 1))
			vs.stale++;
		for (k = 0; k < 4; k++) {
			unsigned long other = (addr & ~15UL) + k * 4;
			if (other != addr && got == pattern(other, ver_pass)) {
				vs.other_word++;
				break;
			}
		}

		if (vs.nfirst < MAX_FIRST) {
			vs.first_addr[vs.nfirst] = addr;
			vs.first_want[vs.nfirst] = want;
			vs.first_got[vs.nfirst] = got;
			vs.nfirst++;
		}
next_word:
		prev = want;
		want = next;
	}
	return n;
}

/*
 * One verification pass (vpasses[ver_pass]). Every block of the window is
 * first written, then all are read, so that the reads do not just hit data
 * the bridge still has in its buffers. A block with errors is read twice
 * more, with move.l and with the same method, to tell whether the data in
 * the DDR is wrong or only the read gave wrong data.
 */
static long verify(void)
{
	const struct vpass *p = &vpasses[ver_pass];
	unsigned long nblocks = ddr_window / BLOCK;
	unsigned long b, i, a, n;
	unsigned long *src = (unsigned long *)fast1;
	unsigned long *chk = (unsigned long *)fast2;

	memset(&vs, 0, sizeof(vs));

	for (b = 0; b < nblocks; b++) {
		a = ddr_base + b * BLOCK;
		for (i = 0; i < BLOCK / 4; i++)
			src[i] = pattern(a + i * 4, ver_pass);
		p->wr(src, (void *)a, BLOCK);
	}

	for (b = 0; b < nblocks; b++) {
		a = ddr_base + b * BLOCK;
		p->rd((void *)a, chk, BLOCK);
		n = check_block(chk, a, 1);
		vs.errors += n;
		if (n) {
			bc_copy_long((void *)a, src, BLOCK);
			vs.reread_long += check_block(src, a, 0);
			p->rd((void *)a, src, BLOCK);
			vs.reread_same += check_block(src, a, 0);
		}
	}
	return 0;
}

/*
 * Per data bit, the share of the chances that were read wrong, in percent
 * with one decimal. Bit 31 first, eight bits per row. "-" = no chance.
 */
static void print_bit_table(const char *title, const unsigned long *hit,
			    const unsigned long *chance)
{
	int row, bit;

	printf("    %s:\r\n", title);
	for (row = 0; row < 4; row++) {
		int hi = 31 - row * 8;

		printf("     %2d-%2d:", hi, hi - 7);
		for (bit = hi; bit > hi - 8; bit--) {
			unsigned long pm;

			if (chance[bit] == 0) {
				printf("     -");
				continue;
			}
			pm = (unsigned long)((unsigned long long)hit[bit] *
					     1000ULL / chance[bit]);
			printf(" %3lu.%lu", pm / 10, pm % 10);
		}
		printf("\r\n");
	}
}

/* Print the result of one pass. All lines are shorter than 80 columns. */
static void print_vstat(void)
{
	const struct vpass *p = &vpasses[ver_pass];
	unsigned long total = ddr_window / 4;
	unsigned long permille;
	int k;

	if (vs.errors == 0) {
		printf("OK\r\n");
		return;
	}
	permille = (unsigned long)((unsigned long long)vs.errors * 1000ULL / total);
	printf("%lu errors (%lu.%lu %%)\r\n", vs.errors,
	       permille / 10, permille % 10);
	printf("    re-read: move.l %lu, %s %lu\r\n",
	       vs.reread_long, p->rd_name, vs.reread_same);
	printf("    word in line +0 +4 +8 +C: %lu %lu %lu %lu\r\n",
	       vs.pos[0], vs.pos[1], vs.pos[2], vs.pos[3]);
	printf("    = previous pass: %lu, = other word in line: %lu\r\n",
	       vs.stale, vs.other_word);
	printf("    bad bits 0->1: %lu, 1->0: %lu\r\n", vs.up, vs.down);
	printf("    bad bit = next word: %lu, = previous word: %lu\r\n",
	       vs.like_next, vs.like_prev);
	print_bit_table("0->1 % (0 here, 1 in next word)", vs.hit01, vs.chance01);
	if (vs.down)
		print_bit_table("1->0 % (1 here, 0 in next word)",
				vs.hit10, vs.chance10);
	for (k = 0; k < (int)vs.nfirst; k++)
		printf("    %08lx: want %08lx got %08lx\r\n",
		       vs.first_addr[k], vs.first_want[k], vs.first_got[k]);
}

/* Save the result of the pass just run for the summary. */
static void save_vstat(void)
{
	const struct vpass *p = &vpasses[ver_pass];
	struct vsum *s = &vsums[ver_pass];
	int bit;

	s->errors = vs.errors;
	s->like_next = vs.like_next;
	s->like_prev = vs.like_prev;
	s->up = vs.up;
	s->down = vs.down;

	if (p->rd != bc_copy_move16 || p->pat != PAT_HASH)
		return;
	for (bit = 0; bit < 32; bit++) {
		sum_chance01[bit] += vs.chance01[bit];
		sum_hit01[bit] += vs.hit01[bit];
		sum_chance10[bit] += vs.chance10[bit];
		sum_hit10[bit] += vs.hit10[bit];
	}
	sum_down += vs.down;
}

/*
 * Summary of all passes: one line per pass, then the bit tables summed over
 * the passes that read random data with MOVE16. Fits on one 80x25 screen.
 */
static void print_summary(void)
{
	int k;

	printf("\r\nSummary (words = bad longwords, the other columns count"
	       " bad bits)\r\n");
	printf("  %-27s  %7s %7s %7s %7s %7s\r\n", "pass", "words",
	       "=next", "=prev", "0->1", "1->0");
	for (k = 0; k < (int)NVPASSES; k++) {
		const struct vsum *s = &vsums[k];

		printf("  %s  %7lu %7lu %7lu %7lu %7lu\r\n", vpasses[k].name,
		       s->errors, s->like_next, s->like_prev, s->up, s->down);
	}
	printf("  Bad bits in %% of the chances, all MOVE16 reads of random"
	       " data:\r\n");
	print_bit_table("0->1 % (0 here, 1 in next word)", sum_hit01,
			sum_chance01);
	if (sum_down)
		print_bit_table("1->0 % (1 here, 0 in next word)", sum_hit10,
				sum_chance10);
}

/* ------------------------------------------------------------------------ */

static void print_rate(unsigned long bytes, unsigned long ticks)
{
	unsigned long r;

	if (ticks == 0) {
		printf("   (no time)\r\n");
		return;
	}
	/* MB/s * 100, with 1 MB = 1e6 bytes and 200 ticks per second */
	r = (unsigned long)((unsigned long long)bytes * 200ULL * 100ULL /
			    ((unsigned long long)ticks * 1000000ULL));
	printf("%4lu.%02lu MB/s  (%lu KB in %lu ticks)\r\n",
	       r / 100, r % 100, bytes / 1024, ticks);
}

static unsigned char *alloc_fast(void)
{
	unsigned long p;

	p = (unsigned long)Mxalloc(BLOCK + 16, 1);	/* TT/Fast RAM only */
	if ((long)p <= 0)
		return NULL;
	return (unsigned char *)((p + 15) & ~15UL);
}

static void usage(void)
{
	printf("Usage: sv3bench [-t seconds] [-w window_kb] [-a hexaddr] "
	       "[-v] [-n]\r\n");
}

int main(int argc, char **argv)
{
	int i, wait_key = 1, do_speed = 1;
	unsigned int t;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-t") && i + 1 < argc) {
			run_ticks = strtoul(argv[++i], NULL, 10) * 200UL;
		} else if (!strcmp(argv[i], "-w") && i + 1 < argc) {
			ddr_window = strtoul(argv[++i], NULL, 10) * 1024UL;
		} else if (!strcmp(argv[i], "-a") && i + 1 < argc) {
			ddr_base = strtoul(argv[++i], NULL, 16);
		} else if (!strcmp(argv[i], "-v")) {
			do_speed = 0;
		} else if (!strcmp(argv[i], "-n")) {
			wait_key = 0;
		} else {
			usage();
			return 1;
		}
	}

	printf("sv3bench - SuperVidel 3 DDR area speed test\r\n\r\n");

	if (run_ticks == 0 || ddr_window < BLOCK || ddr_window % BLOCK ||
	    ddr_base & 15) {
		printf("Bad arguments: window must be a multiple of 64 KB, "
		       "address 16-byte aligned, time > 0.\r\n");
		return 1;
	}
	if (ddr_base >= DDR_START && ddr_base < DDR_END &&
	    (ddr_base < SV3ETH_END || ddr_base + ddr_window > DDR_END)) {
		printf("The area 0x%08lx..0x%08lx overlaps the sv3eth slots or "
		       "ends outside the 16 MB area.\r\n",
		       ddr_base, ddr_base + ddr_window - 1);
		return 1;
	}

	Supexec(read_cpu_cookie);
	if (cpu_cookie < 40) {
		printf("This program needs a 68040 or 68060 (_CPU = %lu).\r\n",
		       cpu_cookie);
		return 1;
	}

	fast1 = alloc_fast();
	fast2 = alloc_fast();
	if (!fast1 || !fast2) {
		printf("Could not allocate 2 x 64 KB of FastRAM.\r\n");
		return 1;
	}

	printf("DDR area : 0x%08lx..0x%08lx (%lu KB)\r\n",
	       ddr_base, ddr_base + ddr_window - 1, ddr_window / 1024);
	printf("FastRAM  : 0x%08lx, 0x%08lx\r\n",
	       (unsigned long)fast1, (unsigned long)fast2);
	printf("Block    : %lu KB, %lu s per test, CPU 680%lu\r\n\r\n",
	       BLOCK / 1024, run_ticks / 200, cpu_cookie);

	memset(fast1, 0x3C, BLOCK);
	memset(fast2, 0, BLOCK);

	for (t = 0; do_speed && t < NTESTS; t++) {
		cur_test = &tests[t];
		printf("%s  ", cur_test->name);
		fflush(stdout);
		Supexec(run_test);
		print_rate(res_bytes, res_ticks);
	}

	if (do_speed && wait_key) {
		printf("\r\nPress a key to start the verification.\r\n");
		Cnecin();
		printf("\033E");		/* clear screen (VT52) */
	}

	printf("\r\nVerifying 0x%08lx..0x%08lx:\r\n",
	       ddr_base, ddr_base + ddr_window - 1);
	for (ver_pass = 0; ver_pass < (int)NVPASSES; ver_pass++) {
		printf("  %s  ", vpasses[ver_pass].name);
		fflush(stdout);
		Supexec(verify);
		save_vstat();
		print_vstat();
		if (vs.errors && wait_key && ver_pass + 1 < (int)NVPASSES) {
			printf("  Press a key for the next pass.\r\n");
			Cnecin();
		}
	}

	if (wait_key) {
		printf("\r\nPress a key for the summary.\r\n");
		Cnecin();
		printf("\033E");		/* clear screen (VT52) */
	}
	print_summary();

	if (wait_key) {
		printf("\r\nPress a key.\r\n");
		Cnecin();
	}
	return 0;
}
