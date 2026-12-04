/*
 * sv3fs_link.c
 *
 * 68060 side of the sv3fs transport. See sv3fs_link.h for how it is used
 * and PROTOCOL.md for the protocol.
 *
 * SKELETON: the function bodies are to be written. Each function says what
 * it must do, step by step. The placeholders (return values marked TODO)
 * only make the file compile.
 *
 * Things to remember on the 68060 side (from sv3eth and sv3tty):
 *  - Check SV3FS_RX_LFIFO_EMPTY before every read of len_fifo. A read of an
 *    empty FIFO returns a stale value and must not be used.
 *  - Check SV3FS_TX_LFIFO_FULL before every write of len_fifo. A write to a
 *    full FIFO is lost without any error.
 *  - Never touch stat_ctrl (the IE bit). Channel 2 has no interrupt on the
 *    68060 side, and changing IE with interrupts on can give a bus error
 *    (the IACK problem in sv3eth).
 *  - The DDR area is not cached on the 68060 (CT60 maps 0x80000000-
 *    0xBFFFFFFF as no cache), so no cache flushing is needed here. Writes
 *    may still sit in the 68060 store buffer for a short while, which is
 *    why the seq field is written last and checked by Linux.
 */

#include "sv3fs_link.h"


/* 200 Hz system timer, readable in supervisor mode */
#define HZ_200					(*(volatile uint32_t *)0x4BAUL)

/* How many times sv3fs_poll re-reads a reply header whose seq does not
 * match the RSP word yet (PROTOCOL.md section 3: about 1 ms). One read of
 * the uncached DDR area takes roughly 0.1-0.2 us, so a few thousand reads
 * is in the right range. Tune it when the timing is measured. */
#define SV3FS_SEQ_TRIES			5000


/* ------------------------------------------------------------------ */
/* Internal helpers                                                   */
/* ------------------------------------------------------------------ */

/*
 * Send one word to Linux.
 *
 * Returns 0 if the word was written, SV3FS_EAGAIN if the send FIFO is full.
 *
 * (The FIFO has 256 entries and we never have more than 30 requests plus
 * one RESYNC outstanding, so it should only be full if Linux has stopped.)
 */
static int32_t send_word(struct sv3fs_link *l, uint32_t word)
{
	// Check that the FIFO is not full
	if (l->mb->stat_ctrl & SV3FS_TX_LFIFO_FULL)
	{
		//Full
		return SV3FS_EAGAIN;
	}

	//Write the data word to LEN-FIFO
	l->mb->len_fifo = word;

	return 0;
}


/*
 * Read one word from Linux, if there is one.
 *
 * Returns 1 and stores the word in *word, or 0 if the FIFO is empty.
 */
static int read_word(struct sv3fs_link *l, uint32_t *word)
{
	if ( l->mb->stat_ctrl & SV3FS_RX_LFIFO_EMPTY )
	{
		//Empty FIFO
		return 0;
	}

	//Read one word from LEN-FIFO
	*word = l->mb->len_fifo;
	return 1;
}


/*
 * Handle one RSP word from Linux.
 *
 * To do:
 *  1. Take slot and seq from the word (SV3FS_W_SLOT, SV3FS_W_SEQ).
 *  2. If the slot number is >= SV3FS_NSLOTS, or the slot is not in state
 *     SV3FS_SLOT_SENT, or l->slot_seq[slot] differs from the seq in the word:
 *     count l->bad_words and return 0. (A late reply from before a resync
 *     ends up here.)
 *  3. Wait until the reply header in DDR has caught up: re-read
 *     slot->rsp.seq until it equals the seq in the word, at most
 *     SV3FS_SEQ_TRIES times. The mailbox word and the DDR data take
 *     different paths through the FPGA, so the word can arrive first.
 *     If it never matches: count l->seq_timeouts, treat the link as broken
 *     (l->link_up = 0, the caller will resync) and return 0.
 *  4. Set the slot state to SV3FS_SLOT_DONE, count l->replies, return 1.
 */
static int handle_rsp(struct sv3fs_link *l, uint32_t word)
{
	int 	 	slot;
	uint16_t 	seq;
	SV3FS_SLOT *ddr_slot_ptr;
	int			i;

	//1. Extract slot and seq values from uint32 word
	slot = SV3FS_W_SLOT(word);
	seq  = SV3FS_W_SEQ (word);

	//2. Check slot index is valid and the slot state is SV3FS_SLOT_SENT
	if (slot >= SV3FS_NSLOTS)
	{
		//Illegal slot index
		l->bad_words++;
		return 0;
	}
	if (( l->slot_state[slot] != SV3FS_SLOT_SENT ) ||
		( l->slot_seq[slot]   != seq )
	   )
	{
		// The slot is not in state SV3FS_SLOT_SENT
		// or l->slot_seq[slot] differs from the seq in the word
		l->bad_words++;
		return 0;
	}

	// Wait until the reply header in DDR has caught up: re-read
 	// slot->rsp.seq until it equals the seq in the word, at most
	// SV3FS_SEQ_TRIES times.
	ddr_slot_ptr = sv3fs_slot_ptr(l, slot);
	i = 0;
	while(1)
	{
		if ( ddr_slot_ptr->rsp.seq == seq)
		{
			//Seq matches the value in the slot area of the DDR mem
			break;
		}

		//Increment retry counter and fail after SV3FS_SEQ_TRIES retries
		i++;
		if (i == SV3FS_SEQ_TRIES)
		{
			//Too many retries
			l->seq_timeouts++;
			l->link_up = 0;
			return 0;
		}
	}

	//Response accepted
	l->slot_state[slot] = SV3FS_SLOT_DONE;
	l->replies++;

	return 1;
}


/* ------------------------------------------------------------------ */
/* Public functions                                                   */
/* ------------------------------------------------------------------ */

/*
 * Init the local link struct. The DDR area or mailbox are not touched.
 *  1. Clear the whole structure (no library: a simple byte loop, or set
 *     every field).
 *  2. l->mb = (SV3FS_MBOX *)SV3FS_MBOX_BASE,
 *     l->mem = (SV3FS_REGION *)SV3FS_MEM_BASE.
 *  3. All slots SV3FS_SLOT_FREE, link_up = 0.
 */
void sv3fs_link_init(struct sv3fs_link *l)
{
	uint8_t *p = (uint8_t *)l;
	uint32_t n;

	// 1. Clear the struct
	for ( n = 0; n < sizeof(*l); n++ )
	{
		p[n] = 0;
	}

	// 2. Assign pointers to the mailbox and the DDR area
	l->mb  = (SV3FS_MBOX *)SV3FS_MBOX_BASE;
	l->mem = (SV3FS_REGION *)SV3FS_MEM_BASE;

	// 3. Set all slots to SV3FS_SLOT_FREE and link_up = 0
	for ( n = 0; n < SV3FS_NSLOTS; n++ )
	{
		l->slot_state[n] = SV3FS_SLOT_FREE;
	}
	l->link_up = 0;
}


/*
 * To do (PROTOCOL.md section 10, 68060 part):
 *  1. l->link_up = 0. Pick a new nonce that differs from the last one,
 *     e.g. from the low 16 bits of HZ_200 (add 1 if equal to l->nonce).
 *     start = HZ_200. timeout_ticks is ONE limit for the whole function
 *     (sending and waiting), counted from here.
 *  2.+3. One loop that sends and reads, until the answer or the timeout:
 *       a. If the RESYNC has not been sent yet, or 200 ticks (1 s) have
 *          passed since it was last sent: send_word() the word
 *          SV3FS_WORD(SV3FS_T_RESYNC, SV3FS_PROTO_VERSION, nonce).
 *          If it succeeds, remember the time (last_sent = HZ_200).
 *          If it gives SV3FS_EAGAIN (FIFO full), just try again in the next
 *          turn of the loop. (PROTOCOL.md says repeat every 2 s; with a
 *          timeout of a few seconds 1 s is better.)
 *       b. Read words with read_word() while there are any:
 *            - a RESYNC_ACK whose seq field (SV3FS_W_SEQ) equals the nonce
 *              is the answer: remember its slot field (SV3FS_W_SLOT, the
 *              protocol version) in l->peer_version and go to step 4;
 *            - every other word is a leftover from before (a late RSP, an
 *              old RESYNC_ACK): count l->stale_words and throw it away.
 *       c. If HZ_200 - start >= timeout_ticks, return SV3FS_ETIMEDOUT.
 *     Use send_word/read_word here, not sv3fs_send/sv3fs_poll: a RESYNC
 *     has no slot, and sv3fs_poll throws RESYNC_ACK words away.
 *  4. If l->peer_version != SV3FS_PROTO_VERSION, return SV3FS_EPROTO.
 *  5. Check the control page l->mem->ctrl (SV3FS_CTRL): magic ==
 *     SV3FS_CTRL_MAGIC, version, nslots == SV3FS_NSLOTS, slot_offset ==
 *     SV3FS_SLOT_OFFSET, slot_size == SV3FS_SLOT_SIZE, max_data ==
 *     SV3FS_DATA_SIZE. Any difference: return SV3FS_EPROTO.
 *  6. All slots SV3FS_SLOT_FREE (Linux has forgotten every request).
 *     l->link_up = 1, count l->resyncs, return 0.
 */
int32_t sv3fs_link_resync(struct sv3fs_link *l, uint32_t timeout_ticks)
{
	uint16_t new_nonce;
	int32_t  res;
	uint32_t 

	// 1. l->link_up = 0. Pick a new nonce that differs from the last one,
	//    e.g. from the low 16 bits of HZ_200 (add 1 if equal to l->nonce).
	l->link_up = 0;
	new_nonce = (uint16_t)(HZ_200 & 0xFFFFUL);
	if ( new_nonce == l->nonce )
	{
		l->nonce++;
	}

	//  2.+3. One loop that sends and reads, until the answer or the timeout:
	//       a. If the RESYNC has not been sent yet, or 200 ticks (1 s) have
	//          passed since it was last sent: send_word() the word
	//          SV3FS_WORD(SV3FS_T_RESYNC, SV3FS_PROTO_VERSION, nonce).
	//          If it succeeds, remember the time (last_sent = HZ_200).
	//          If it gives SV3FS_EAGAIN (FIFO full), just try again in the next
	//          turn of the loop. (PROTOCOL.md says repeat every 2 s; with a
	//          timeout of a few seconds 1 s is better.)
	//       b. Read words with read_word() while there are any:
	//            - a RESYNC_ACK whose seq field (SV3FS_W_SEQ) equals the nonce
	//              is the answer: remember its slot field (SV3FS_W_SLOT, the
	//              protocol version) in l->peer_version and go to step 4;
	//            - every other word is a leftover from before (a late RSP, an
	//              old RESYNC_ACK): count l->stale_words and throw it away.
	//       c. If HZ_200 - start >= timeout_ticks, return SV3FS_ETIMEDOUT.
	//     Use send_word/read_word here, not sv3fs_send/sv3fs_poll: a RESYNC
	//     has no slot, and sv3fs_poll throws RESYNC_ACK words away.
 	do
	{
		res = send_word(l, SV3FS_WORD(SV3FS_T_RESYNC, SV3FS_PROTO_VERSION, l->nonce));
	} while ( res == SV3FS_EAGAIN );


	// 4. If l->peer_version != SV3FS_PROTO_VERSION, return SV3FS_EPROTO.
	// 5. Check the control page l->mem->ctrl (SV3FS_CTRL): magic ==
	//    SV3FS_CTRL_MAGIC, version, nslots == SV3FS_NSLOTS, slot_offset ==
	//    SV3FS_SLOT_OFFSET, slot_size == SV3FS_SLOT_SIZE, max_data ==
	//    SV3FS_DATA_SIZE. Any difference: return SV3FS_EPROTO.
	// 6. All slots SV3FS_SLOT_FREE (Linux has forgotten every request).
	//    l->link_up = 1, count l->resyncs, return 0.

	return SV3FS_ETIMEDOUT;	/* TODO */
}


/*
 * To do:
 *  1. Find a slot in state SV3FS_SLOT_FREE (a simple loop over all slots
 *     is fine; starting after the last one taken spreads the use).
 *  2. Set it to SV3FS_SLOT_OWNED and return its number.
 *  3. Return -1 if every slot is in use.
 */
int sv3fs_slot_alloc(struct sv3fs_link *l)
{
	(void)l;
	return -1;				/* TODO */
}


/*
 * To do: return the address of the slot, &l->mem->slot[slot].
 * (Inside this file l->mem->slot[n] can be used directly as well; this
 * function is for the callers.)
 */
SV3FS_SLOT *sv3fs_slot_ptr(struct sv3fs_link *l, int slot)
{
	return &l->mem->slot[slot];
}


/*
 * To do:
 *  1. Only for a slot in state SV3FS_SLOT_OWNED or SV3FS_SLOT_DONE: set it
 *     to SV3FS_SLOT_FREE.
 *  2. A SENT slot belongs to Linux and must not be freed; leave it (the
 *     next resync frees it).
 */
void sv3fs_slot_free(struct sv3fs_link *l, int slot)
{
	(void)l; (void)slot;	/* TODO */
}


/*
 * To do (PROTOCOL.md section 3, "Ordering rules for the sender"):
 *  1. If the link is not up, return SV3FS_EIO.
 *  2. The slot must be in state SV3FS_SLOT_OWNED.
 *  3. If the send FIFO is full, return SV3FS_EAGAIN now, before anything
 *     is written, so that the slot stays as it was.
 *  4. Take seq = l->next_seq++ .
 *  5. Write rsp.seq = seq ^ 0x8000. The reply header from an earlier
 *     request in this slot is still in DDR, and after the 16-bit seq has
 *     wrapped around its seq could happen to equal the new one. Then
 *     handle_rsp would accept the old reply. With this write it cannot.
 *  6. Write req.magic = SV3FS_MAGIC. Then write req.seq = seq as the very
 *     LAST write to the slot (everything else is already filled in by the
 *     caller).
 *  7. Send SV3FS_WORD(SV3FS_T_REQ, slot, seq). (Step 3 made sure there is
 *     room; we are the only writer.)
 *  8. l->slot_seq[slot] = seq, l->slot_state[slot] = SV3FS_SLOT_SENT, count l->requests,
 *     return 0.
 */
int32_t sv3fs_send(struct sv3fs_link *l, int slot)
{
	(void)l; (void)slot;
	return SV3FS_EIO;		/* TODO */
}


/*
 * To do:
 *  1. Read words with read_word until the FIFO is empty.
 *  2. For each word, by type:
 *       SV3FS_T_RSP         handle_rsp, add its return value to the count
 *       SV3FS_T_RESYNC_ACK  not expected while UP (an old answer): count
 *                           l->stale_words and ignore it
 *       anything else       count l->unknown and ignore it
 *  3. Return the number of replies accepted.
 *
 * To keep the time short when called from a timer, a limit on the number of
 * words per call can be added later (like rx_budget in sv3tty).
 */
int sv3fs_poll(struct sv3fs_link *l)
{
	(void)l;
	return 0;				/* TODO */
}


/*
 * To do: return 1 if the slot is in state SV3FS_SLOT_DONE, else 0.
 * (Check the slot number too.)
 */
int sv3fs_done(struct sv3fs_link *l, int slot)
{
	(void)l; (void)slot;
	return 0;				/* TODO */
}


/*
 * To do:
 *  1. start = HZ_200.
 *  2. Loop: sv3fs_poll(l); if sv3fs_done(l, slot), return
 *     sv3fs_slot_ptr(l, slot)->rsp.result.
 *  3. If HZ_200 - start >= timeout_ticks, return SV3FS_ETIMEDOUT. The slot
 *     stays SENT (it still belongs to Linux); the caller should resync.
 */
int32_t sv3fs_wait(struct sv3fs_link *l, int slot, uint32_t timeout_ticks)
{
	(void)l; (void)slot; (void)timeout_ticks;
	return SV3FS_ETIMEDOUT;	/* TODO */
}
