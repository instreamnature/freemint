/*
 * sv3fs_link.h
 *
 * 68060 side of the sv3fs transport: requests and replies through mailbox
 * channel 2 and 30 slots of 68 KB in the shared DDR area. See PROTOCOL.md,
 * sections 2, 3, 4, 9 and 10.
 *
 * This code is shared by the TOS test program, the later FreeMiNT XFS and
 * the later MetaDOS driver. It is plain C without library calls, so it can
 * be used in a TSR and in the kernel.
 *
 * The link layer only moves requests and replies. It knows nothing about
 * files. A caller uses it like this:
 *
 *     slot = sv3fs_slot_alloc(l);                 get a free slot
 *     s = sv3fs_slot_ptr(l, slot);                fill in the request:
 *     s->req.opcode = SV3FS_OP_PING; ...          header, names, data
 *     sv3fs_send(l, slot);                        give it to Linux
 *     ...                                         do other things
 *     sv3fs_poll(l);                              (or sv3fs_wait)
 *     if (sv3fs_done(l, slot))                    reply has arrived:
 *         result = s->rsp.result; ...             read the reply
 *     sv3fs_slot_free(l, slot);                   slot back to the pool
 *
 * Several slots may be in flight at the same time.
 *
 * The functions are not reentrant. The caller must make sure that they are
 * never called at the same time, e.g. from a timer and from a program
 * (raise the IPL around the calls in that case, or let only one of them
 * call). All functions must be called in supervisor mode (mailbox registers
 * and _hz_200).
 */

#ifndef SV3FS_LINK_H
#define SV3FS_LINK_H


/* ------------------------------------------------------------------ */
/* Fixed-size types. TOS programs get them from <stdint.h> (mintlib). */
/* The FreeMiNT kernel has no stdint.h: mint/ktypes.h defines int32_t */
/* and friends, but the unsigned ones only as u_int32_t etc. So in    */
/* the kernel, include mint/ktypes.h (or any kernel header) BEFORE    */
/* this file. Same trick as sockets/xif/sv3eth/sv_regs.h.             */
/* ------------------------------------------------------------------ */

#ifdef _mint_ktypes_h
typedef u_int8_t	uint8_t;
typedef u_int16_t	uint16_t;
typedef u_int32_t	uint32_t;
typedef u_int64_t	uint64_t;
#else
#include <stdint.h>
#endif


/* ------------------------------------------------------------------ */
/* Mailbox channel 2 registers (68060 side), see ct60_mailboxes.vhd     */
/* ------------------------------------------------------------------ */

#define SV3FS_MBOX_BASE			0x80013080UL	/* Channel 2 */

typedef struct
{
	volatile uint32_t	stat_ctrl;		/* Status, bit 4 = IE (never touched here) */
	volatile uint32_t	unused1[3];
	volatile uint32_t	data_fifo;		/* Not used by sv3fs */
	volatile uint32_t	unused2[3];
	volatile uint32_t	len_fifo;		/* Mailbox words */
	volatile uint32_t	unused3[3];
} SV3FS_MBOX;

#define SV3FS_RX_LFIFO_EMPTY	0x0004UL	/* Nothing to read; a read gives a stale value */
#define SV3FS_TX_LFIFO_FULL		0x0008UL	/* No room; a write is lost */


/* ------------------------------------------------------------------ */
/* Shared DDR region (PROTOCOL.md section 2)                          */
/* ------------------------------------------------------------------ */

#define SV3FS_MEM_BASE			0x9F200000UL	/* ARM 0x37200000, 2 MB */
#define SV3FS_PROTO_VERSION		1
#define SV3FS_NSLOTS			30
#define SV3FS_SLOT_OFFSET		0x1000UL
#define SV3FS_SLOT_SIZE			0x11000UL
#define SV3FS_VAR_SIZE			0x0F00UL
#define SV3FS_DATA_SIZE			0x10000UL	/* Max data per request */

#define SV3FS_MAGIC				0x53563346UL	/* "SV3F", request header */
#define SV3FS_CTRL_MAGIC		0x53563343UL	/* "SV3C", control page */


/* ------------------------------------------------------------------ */
/* Mailbox words (PROTOCOL.md section 3)                              */
/*   [31..28 type][27..16 slot][15..0 seq]                            */
/* ------------------------------------------------------------------ */

#define SV3FS_T_REQ				0x1
#define SV3FS_T_RSP				0x2
#define SV3FS_T_RESYNC			0xE
#define SV3FS_T_RESYNC_ACK		0xF

#define SV3FS_WORD(t, slot, seq) \
	(((uint32_t)(t) << 28) | (((uint32_t)(slot) & 0xFFFUL) << 16) | ((uint32_t)(seq) & 0xFFFFUL))
#define SV3FS_W_TYPE(w)			((uint16_t)((w) >> 28))
#define SV3FS_W_SLOT(w)			((uint16_t)(((w) >> 16) & 0xFFF))
#define SV3FS_W_SEQ(w)			((uint16_t)((w) & 0xFFFF))


/* ------------------------------------------------------------------ */
/* Opcodes (PROTOCOL.md section 6). Stage 1 and the test opcodes.      */
/* ------------------------------------------------------------------ */

#define SV3FS_OP_HELLO			0x00
#define SV3FS_OP_PING			0x01
#define SV3FS_OP_STATFS			0x02
#define SV3FS_OP_ROOT			0x10
#define SV3FS_OP_LOOKUP			0x11
#define SV3FS_OP_GETATTR		0x12
#define SV3FS_OP_READDIR		0x20
#define SV3FS_OP_OPEN			0x30
#define SV3FS_OP_CLOSE			0x31
#define SV3FS_OP_READ			0x32

/* PING flags in arg0 */
#define SV3FS_PING_SUM			0x01	/* Server sums the request data into result */
#define SV3FS_PING_PATTERN		0x02	/* Server fills the reply data with a pattern */

/* Reply flags */
#define SV3FS_RF_ATTR			0x0001	/* attr is valid */


/* ------------------------------------------------------------------ */
/* Slot layout. The 68060 is big-endian like the wire format, so the  */
/* structures can be used directly in the DDR area. All fields are at */
/* their natural offsets without padding (checked below).             */
/* ------------------------------------------------------------------ */

typedef struct						/* PROTOCOL.md section 5, 72 bytes */
{
	uint32_t			mode;
	uint32_t			nlink;
	uint32_t			uid;
	uint32_t			gid;
	uint64_t			size;
	uint64_t			blocks;
	uint32_t			blksize;
	uint32_t			attrib;
	uint64_t			ino;
	uint32_t			atime, atime_ns;
	uint32_t			mtime, mtime_ns;
	uint32_t			ctime, ctime_ns;
} SV3FS_ATTR;

typedef struct						/* Offset 0x00, 0x40 bytes */
{
	uint32_t			magic;
	uint16_t			opcode;
	uint16_t			seq;		/* Written last, see sv3fs_send */
	uint16_t			flags;
	uint16_t			export;
	uint32_t			h1;
	uint32_t			h2;
	uint32_t			fid;
	uint64_t			offset;
	uint32_t			count;
	uint32_t			arg0;
	uint32_t			arg1;
	uint32_t			arg2;
	uint16_t			name1_len;
	uint16_t			name2_len;
	uint32_t			data_len;
	uint32_t			reserved[2];
} SV3FS_REQ;

typedef struct						/* Offset 0x40, 0xC0 bytes */
{
	volatile uint16_t	seq;		/* Copy of the request seq */
	uint16_t			flags;
	int32_t				result;		/* >= 0 result, < 0 MiNT error code */
	uint32_t			handle;
	uint32_t			fid;
	uint32_t			data_len;
	uint32_t			var_len;
	uint64_t			next;
	SV3FS_ATTR			attr;
	uint8_t				reserved[0x58];
} SV3FS_RSP;

typedef struct						/* 0x11000 bytes */
{
	SV3FS_REQ			req;		/* 0x0000 */
	SV3FS_RSP			rsp;		/* 0x0040 */
	uint8_t				var[SV3FS_VAR_SIZE];	/* 0x0100: names, small records */
	uint8_t				data[SV3FS_DATA_SIZE];	/* 0x1000: 4 KB aligned */
} SV3FS_SLOT;

typedef struct						/* Control page at offset 0, written by Linux */
{
	uint32_t			magic;
	uint16_t			version;
	uint16_t			nslots;
	uint32_t			slot_offset;
	uint32_t			slot_size;
	uint32_t			max_data;
} SV3FS_CTRL;

/* The whole region: control page at 0, the slots from SV3FS_SLOT_OFFSET.
 * The number of slots is fixed at compile time. sv3fs_link_resync checks
 * that the control page written by Linux says the same, so Linux cannot
 * change it without a new protocol version. */
typedef struct						/* 0x1FF000 bytes, fits in the 2 MB region */
{
	SV3FS_CTRL			ctrl;		/* 0x0000 */
	uint8_t				pad[SV3FS_SLOT_OFFSET - sizeof(SV3FS_CTRL)];
	SV3FS_SLOT			slot[SV3FS_NSLOTS];		/* 0x1000 */
} SV3FS_REGION;

/* Compile-time checks of the layout (an array with negative size fails) */
typedef char sv3fs_check_attr[(sizeof(SV3FS_ATTR) == 72) ? 1 : -1];
typedef char sv3fs_check_req [(sizeof(SV3FS_REQ)  == 0x40) ? 1 : -1];
typedef char sv3fs_check_rsp [(sizeof(SV3FS_RSP)  == 0xC0) ? 1 : -1];
typedef char sv3fs_check_slot[(sizeof(SV3FS_SLOT) == SV3FS_SLOT_SIZE) ? 1 : -1];
typedef char sv3fs_check_reg [(sizeof(SV3FS_REGION) ==
	SV3FS_SLOT_OFFSET + SV3FS_NSLOTS * SV3FS_SLOT_SIZE) ? 1 : -1];
typedef char sv3fs_check_2mb [(sizeof(SV3FS_REGION) <= 0x200000UL) ? 1 : -1];


/* ------------------------------------------------------------------ */
/* Errors returned by the link functions (MiNT error codes, so the    */
/* XFS can pass them on). Values from sys/mint/errno.h.               */
/* ------------------------------------------------------------------ */

#define SV3FS_EIO				(-90)	/* Link error, no reply */
#define SV3FS_ENODEV			(-15)	/* Linux side not ready */
#define SV3FS_ETIMEDOUT			(-320)	/* No answer in time */
#define SV3FS_EAGAIN			(-326)	/* No free slot, or send FIFO full */
#define SV3FS_EPROTO			(-123)	/* Version or layout mismatch */


/* ------------------------------------------------------------------ */
/* Link state                                                         */
/* ------------------------------------------------------------------ */

/* State of one slot as seen from the 68060 */
#define SV3FS_SLOT_FREE			0	/* In the pool */
#define SV3FS_SLOT_OWNED		1	/* Taken by sv3fs_slot_alloc, being filled in */
#define SV3FS_SLOT_SENT			2	/* REQ sent, belongs to Linux */
#define SV3FS_SLOT_DONE			3	/* RSP received, reply can be read */

struct sv3fs_link
{
	SV3FS_MBOX		*mb;			/* Mailbox channel 2 registers */
	SV3FS_REGION	*mem;			/* The sv3fs DDR region: mem->ctrl, mem->slot[n] */
	uint8_t			link_up;		/* UP after a resync, WAIT otherwise */
	uint16_t		nonce;			/* Nonce of our last RESYNC */
	uint16_t		next_seq;		/* seq of the next request */
	uint8_t			slot_state[SV3FS_NSLOTS];	/* SV3FS_SLOT_xxx */
	uint16_t		slot_seq[SV3FS_NSLOTS];	/* seq of the request in a SENT/DONE slot */
	uint16_t		peer_version;	/* Version in the last RESYNC_ACK */

	/* Statistics */
	uint32_t		requests;		/* REQ words sent */
	uint32_t		replies;		/* RSP words accepted */
	uint32_t		resyncs;		/* Times the link came UP */
	uint32_t		bad_words;		/* RSP for a slot that is not SENT, or wrong seq */
	uint32_t		seq_timeouts;	/* Reply header never matched the word */
	uint32_t		stale_words;	/* Words thrown away while waiting for RESYNC_ACK */
	uint32_t		unknown;		/* Unknown word types */
};


/* ------------------------------------------------------------------ */
/* Functions                                                          */
/* ------------------------------------------------------------------ */

/* Set up the state: register and memory addresses, all slots free, link
 * down. Does not touch the hardware. */
void sv3fs_link_init(struct sv3fs_link *l);

/* Bring the link up: send RESYNC with a new nonce, throw away every other
 * word until the matching RESYNC_ACK arrives, then check the control page.
 * All slots become free. Waits at most timeout_ticks (200 Hz).
 * Returns 0, SV3FS_ETIMEDOUT (no answer), or SV3FS_EPROTO (other protocol
 * version or a control page that does not match this header). */
int32_t sv3fs_link_resync(struct sv3fs_link *l, uint32_t timeout_ticks);

/* Take a free slot. Returns the slot number, or -1 if none is free. */
int sv3fs_slot_alloc(struct sv3fs_link *l);

/* Address of a slot in the DDR area */
SV3FS_SLOT *sv3fs_slot_ptr(struct sv3fs_link *l, int slot);

/* Give a slot back. Allowed in the states OWNED and DONE, not SENT (the
 * slot belongs to Linux then). */
void sv3fs_slot_free(struct sv3fs_link *l, int slot);

/* Send the request in an OWNED slot. The caller has filled in everything
 * in the request except magic and seq, which are set here. Returns 0,
 * SV3FS_EIO (link down), or SV3FS_EAGAIN (send FIFO full; the slot stays
 * OWNED and the call can be repeated). */
int32_t sv3fs_send(struct sv3fs_link *l, int slot);

/* Read every word that Linux has sent and mark the slots whose reply has
 * arrived as DONE. Never waits for long. Returns the number of replies
 * accepted in this call. */
int sv3fs_poll(struct sv3fs_link *l);

/* 1 if the reply in a slot has arrived (state DONE), 0 otherwise */
int sv3fs_done(struct sv3fs_link *l, int slot);

/* Poll until the reply in a slot has arrived or timeout_ticks (200 Hz) have
 * passed. For TOS programs and tests; the XFS will sleep instead.
 * Returns the result field of the reply, or SV3FS_ETIMEDOUT. */
int32_t sv3fs_wait(struct sv3fs_link *l, int slot, uint32_t timeout_ticks);

#endif /* SV3FS_LINK_H */
