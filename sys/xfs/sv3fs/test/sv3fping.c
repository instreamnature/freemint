/*
 * sv3fping.c
 *
 * SV3FPING.TOS - test of the sv3fs transport (sv3fs_link.c) under TOS or
 * FreeMiNT, with PING requests. Covers measurements 2 and 3 of
 * PROTOCOL.md section 13:
 *
 *   1. Resync with the Linux module, and a check of the control page.
 *   2. Round trip time of PING without data, one request at a time.
 *   3. Throughput with PING of <size> KB, 060 -> Linux, Linux -> 060 and
 *      both, with 1, 2 and 4 requests in flight.
 *
 * Without the daemon sv3fsd, sv3fs.ko answers every request itself with
 * ENODEV and no data. Test 2 then measures the transport through the module
 * alone, and in test 3 only the direction 060 -> Linux moves data (the 060
 * still copies it into the slot; Linux does not read it).
 *
 * Time is measured with the 200 Hz timer (_hz_200), so every test runs long
 * enough (option -t) for the resolution of 5 ms not to matter. The tests
 * run through Supexec, since the mailbox and _hz_200 need supervisor mode.
 *
 * Usage: SV3FPING.TOS [-r] [-n count] [-s kb] [-d depth] [-t seconds]
 *                     [-c] [-p]
 *   -r  resync only
 *   -n  number of PINGs in test 2 (default 2000)
 *   -s  data size in KB per request in test 3, 1..64 (default 64)
 *   -d  only this depth (requests in flight) in test 3, 1..16
 *       (default: 1, 2 and 4)
 *   -t  seconds per throughput test (default 2)
 *   -c  ask the server to sum the request data (PING flag 0x01)
 *   -p  ask the server for a pattern in the reply and check it (flag 0x02)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <osbind.h>

#include "../sv3fs_link.h"

#define HZ_200				(*(volatile uint32_t *)0x4BAUL)
#define MAX_DEPTH			16

/* MOVE16 copy from bench_copy.S. src and dst 16-byte aligned, bytes a
 * multiple of 64 and > 0. */
void bc_copy_move16(const void *src, void *dst, unsigned long bytes);

enum dir { DIR_UP, DIR_DOWN, DIR_BOTH };
static const char *dir_name[] = { "060 -> Linux", "Linux -> 060", "both        " };

/* Parameters and results for the Supexec routines */
static struct sv3fs_link link;
static long res_err;
static unsigned long opt_count = 2000;
static unsigned long opt_size = 64 * 1024UL;
static unsigned long opt_ticks = 400;
static unsigned long opt_flags;
static int cur_depth;
static enum dir cur_dir;
static unsigned char *fast;					/* 64 KB, 16-byte aligned */

static unsigned long res_ticks, res_reqs, res_bytes;
static unsigned long res_ok, res_enodev, res_other, res_badpat, res_timeouts;
static long res_first;


/// @brief		Resync with the Linux side, 3 s timeout. Supexec routine.
static long super_resync(void)
{
	sv3fs_link_init(&link);
	res_err = sv3fs_link_resync(&link, 600);
	return 0;
}


/// @brief		Sort a reply result into the counters
static void count_result(long r)
{
	if (r >= 0)
		res_ok++;
	else if (r == SV3FS_ENODEV)
		res_enodev++;
	else
		res_other++;
}


/// @brief		Test 2: opt_count PINGs without data, one at a time.
///				Supexec routine.
static long super_rtt(void)
{
	unsigned long i, start;
	SV3FS_SLOT *s;
	int slot;
	long r;

	res_ok = res_enodev = res_other = res_timeouts = 0;
	res_first = 0;
	res_err = 0;

	start = HZ_200;
	for (i = 0; i < opt_count; i++)
	{
		slot = sv3fs_slot_alloc(&link);
		if (slot < 0)
		{
			res_err = SV3FS_EAGAIN;
			break;
		}
		s = sv3fs_slot_ptr(&link, slot);
		memset(&s->req, 0, sizeof(s->req));
		s->req.opcode = SV3FS_OP_PING;

		r = sv3fs_send(&link, slot);
		if (r < 0)
		{
			sv3fs_slot_free(&link, slot);
			res_err = r;
			break;
		}
		r = sv3fs_wait(&link, slot, 200);
		if (r == SV3FS_ETIMEDOUT && !sv3fs_done(&link, slot))
		{
			res_timeouts++;
			res_err = r;
			break;
		}
		if (i == 0)
			res_first = r;
		count_result(r);
		sv3fs_slot_free(&link, slot);
	}
	res_ticks = HZ_200 - start;
	res_reqs = i;
	return 0;
}


/// @brief		Fill in and send one PING for the throughput test
/// @return		0, or a negative error code from sv3fs_send
static long send_ping(int slot)
{
	SV3FS_SLOT *s = sv3fs_slot_ptr(&link, slot);

	memset(&s->req, 0, sizeof(s->req));
	s->req.opcode = SV3FS_OP_PING;
	s->req.arg0 = opt_flags;
	if (cur_dir != DIR_DOWN)
	{
		bc_copy_move16(fast, s->data, opt_size);
		s->req.data_len = opt_size;
	}
	if (cur_dir != DIR_UP)
		s->req.count = opt_size;

	return sv3fs_send(&link, slot);
}


/// @brief		Take care of the reply in a DONE slot: copy the reply data
///				to FastRAM and check the pattern if asked for.
static void take_reply(int slot)
{
	SV3FS_SLOT *s = sv3fs_slot_ptr(&link, slot);
	uint32_t len = s->rsp.data_len;
	int32_t r = s->rsp.result;

	count_result(r);
	// The request data was copied into the slot by send_ping. It counts
	// when the request comes back, so that requests still in flight at the
	// end are not counted.
	if (cur_dir != DIR_DOWN)
		res_bytes += opt_size;
	if (r < 0 || cur_dir == DIR_UP || len == 0)
		return;
	if (len > opt_size)
		len = opt_size;

	// MOVE16 needs a multiple of 64 bytes; the sizes used are whole KB
	bc_copy_move16(s->data, fast, (len + 63) & ~63UL);
	res_bytes += len;

	if (opt_flags & SV3FS_PING_PATTERN)
	{
		uint32_t *w = (uint32_t *)fast;
		uint32_t seq = s->req.seq, i;

		for (i = 0; i < len / 4; i++)
		{
			if (w[i] != (((seq << 16) | (i & 0xFFFF)) ^ 0x5A5A5A5AUL))
			{
				res_badpat++;
				break;
			}
		}
	}
}


/// @brief		Test 3: keep cur_depth PINGs of opt_size in flight for
///				opt_ticks. Supexec routine.
static long super_stream(void)
{
	int slots[MAX_DEPTH];
	unsigned long start, now;
	int i, n = cur_depth;
	long r;

	res_ok = res_enodev = res_other = res_badpat = res_timeouts = 0;
	res_bytes = res_reqs = 0;
	res_err = 0;

	start = HZ_200;

	// Fill the pipeline
	for (i = 0; i < n; i++)
	{
		slots[i] = sv3fs_slot_alloc(&link);
		if (slots[i] < 0 || (r = send_ping(slots[i])) < 0)
		{
			res_err = slots[i] < 0 ? SV3FS_EAGAIN : r;
			n = i;
			goto drain;
		}
	}

	// Each time a reply arrives, take it and send the next request in the
	// same slot, until the time is up
	for (;;)
	{
		now = HZ_200;
		if (now - start >= opt_ticks)
			break;
		sv3fs_poll(&link);
		for (i = 0; i < n; i++)
		{
			if (!sv3fs_done(&link, slots[i]))
				continue;
			take_reply(slots[i]);
			res_reqs++;
			sv3fs_slot_free(&link, slots[i]);
			slots[i] = sv3fs_slot_alloc(&link);
			r = send_ping(slots[i]);
			if (r < 0)
			{
				res_err = r;
				sv3fs_slot_free(&link, slots[i]);
				slots[i] = slots[--n];
				break;
			}
		}
		if (n == 0)
			break;
	}

drain:
	// Wait for the requests still in flight (they are not counted)
	res_ticks = HZ_200 - start;
	for (i = 0; i < n; i++)
	{
		if (sv3fs_wait(&link, slots[i], 200) == SV3FS_ETIMEDOUT && !sv3fs_done(&link, slots[i]))
			res_timeouts++;
		else
			sv3fs_slot_free(&link, slots[i]);
	}
	return 0;
}


static void print_err(const char *what, long err)
{
	printf("%s: error %ld", what, err);
	if (err == SV3FS_ETIMEDOUT)
		printf(" (timeout, is sv3fs.ko loaded?)");
	else if (err == SV3FS_EPROTO)
		printf(" (protocol version or layout mismatch)");
	else if (err == SV3FS_EIO)
		printf(" (link down)");
	else if (err == SV3FS_EAGAIN)
		printf(" (no free slot or send FIFO full)");
	printf("\r\n");
}


static void print_stats(void)
{
	/* uint32_t is unsigned int with mintlib, so %u, not %lu */
	printf("\r\nLink: requests %u, replies %u, resyncs %u, bad words %u,\r\n"
		   "      seq timeouts %u, stale words %u, unknown %u\r\n",
		   link.requests, link.replies, link.resyncs, link.bad_words,
		   link.seq_timeouts, link.stale_words, link.unknown);
}


static void usage(void)
{
	printf("Usage: SV3FPING.TOS [-r] [-n count] [-s kb] [-d depth] [-t seconds] [-c] [-p]\r\n");
	exit(1);
}


int main(int argc, char *argv[])
{
	static const int depths[] = { 1, 2, 4 };
	int only_resync = 0, only_depth = 0;
	int d, nd, i;
	unsigned char *raw;

	for (i = 1; i < argc; i++)
	{
		if (!strcmp(argv[i], "-r"))
			only_resync = 1;
		else if (!strcmp(argv[i], "-c"))
			opt_flags |= SV3FS_PING_SUM;
		else if (!strcmp(argv[i], "-p"))
			opt_flags |= SV3FS_PING_PATTERN;
		else if (!strcmp(argv[i], "-n") && i + 1 < argc)
			opt_count = strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "-s") && i + 1 < argc)
		{
			unsigned long kb = strtoul(argv[++i], NULL, 0);
			if (kb < 1 || kb > 64)
				usage();
			opt_size = kb * 1024UL;
		}
		else if (!strcmp(argv[i], "-d") && i + 1 < argc)
		{
			only_depth = atoi(argv[++i]);
			if (only_depth < 1 || only_depth > MAX_DEPTH)
				usage();
		}
		else if (!strcmp(argv[i], "-t") && i + 1 < argc)
			opt_ticks = strtoul(argv[++i], NULL, 0) * 200;
		else
			usage();
	}

	printf("sv3fping - sv3fs transport test\r\n\r\n");

	// FastRAM buffer for the copies, 16-byte aligned for MOVE16
	raw = (unsigned char *)Mxalloc(SV3FS_DATA_SIZE + 16, 1);
	if ((long)raw <= 0)
	{
		printf("No FastRAM\r\n");
		return 1;
	}
	fast = (unsigned char *)(((unsigned long)raw + 15) & ~15UL);
	memset(fast, 0xA5, SV3FS_DATA_SIZE);

	// 1. Resync
	Supexec(super_resync);
	if (res_err)
	{
		print_err("Resync", res_err);
		print_stats();
		return 1;
	}
	printf("Resync OK, Linux protocol version %u, %u slots at 0x%08lx\r\n",
		   link.peer_version, SV3FS_NSLOTS, (unsigned long)SV3FS_MEM_BASE);
	if (only_resync)
	{
		print_stats();
		return 0;
	}

	// 2. Round trip time
	Supexec(super_rtt);
	if (res_err)
		print_err("PING", res_err);
	if (res_reqs && res_ticks)
		printf("PING without data: %lu requests in %lu ms, %lu us each\r\n"
			   "  first result %ld, ok %lu, ENODEV %lu, other %lu\r\n",
			   res_reqs, res_ticks * 5, res_ticks * 5000 / res_reqs,
			   res_first, res_ok, res_enodev, res_other);
	if (res_err)
	{
		print_stats();
		return 1;
	}

	// 3. Throughput
	printf("\r\nPING with %lu KB, flags 0x%02lx, %lu s per test:\r\n",
		   opt_size / 1024, opt_flags, opt_ticks / 200);
	printf("  direction     depth    MB/s   req/s   ok  ENODEV other badpat\r\n");
	nd = only_depth ? 1 : 3;
	for (cur_dir = DIR_UP; cur_dir <= DIR_BOTH; cur_dir++)
	{
		for (d = 0; d < nd; d++)
		{
			cur_depth = only_depth ? only_depth : depths[d];
			Supexec(super_stream);
			if (res_ticks == 0)
				res_ticks = 1;
			// MB/s = bytes / (ticks * 5 ms) / 1e6, kept in integers with
			// two decimals: bytes / ticks / 50 = hundredths of MB/s
			printf("  %s  %2d  %4lu.%02lu  %6lu  %5lu %6lu %5lu %5lu\r\n",
				   dir_name[cur_dir], cur_depth,
				   res_bytes / res_ticks / 5000, (res_bytes / res_ticks / 50) % 100,
				   res_reqs * 200 / res_ticks,
				   res_ok, res_enodev, res_other, res_badpat);
			if (res_err)
				print_err("  stopped", res_err);
			if (res_timeouts)
				printf("  %lu requests did not come back\r\n", res_timeouts);
			if (res_err || res_timeouts)
				goto out;
		}
	}

out:
	print_stats();
	Mfree(raw);
	return 0;
}
