| bench_copy.S
|
| Copy, fill and read loops for sv3bench. All routines use the C calling
| convention (arguments on the stack, d0-d1/a0-a1 scratch) and save every
| other register they use.
|
| Requirements for all routines:
|   - src and dst aligned to 16 bytes (MOVE16 needs it, the others do not
|     care but get the same conditions),
|   - bytes a multiple of 64 and > 0.
|
| void bc_copy_long   (const void *src, void *dst, unsigned long bytes);
| void bc_copy_long16 (const void *src, void *dst, unsigned long bytes);
| void bc_copy_movem  (const void *src, void *dst, unsigned long bytes);
| void bc_copy_move16 (const void *src, void *dst, unsigned long bytes);
| void bc_fill_long16 (void *dst, unsigned long bytes);
| unsigned long bc_read_long16 (const void *src, unsigned long bytes);

	.text
	.arch	68060

| ---------------------------------------------------------------------------
| One move.l per loop iteration, like a plain C loop.

	.globl	_bc_copy_long
_bc_copy_long:
	move.l	4(%sp),%a0
	move.l	8(%sp),%a1
	move.l	12(%sp),%d0
	lsr.l	#2,%d0
1:	move.l	(%a0)+,(%a1)+
	subq.l	#1,%d0
	bne.s	1b
	rts

| ---------------------------------------------------------------------------
| 16 move.l per iteration (64 bytes).

	.globl	_bc_copy_long16
_bc_copy_long16:
	move.l	4(%sp),%a0
	move.l	8(%sp),%a1
	move.l	12(%sp),%d0
	lsr.l	#6,%d0
1:	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	move.l	(%a0)+,(%a1)+
	subq.l	#1,%d0
	bne.s	1b
	rts

| ---------------------------------------------------------------------------
| movem.l with 8 registers, two per iteration (64 bytes).

	.globl	_bc_copy_movem
_bc_copy_movem:
	movem.l	%d2-%d5/%a2-%a5,-(%sp)
	move.l	36(%sp),%a0
	move.l	40(%sp),%a1
	move.l	44(%sp),%d0
	lsr.l	#6,%d0
1:	movem.l	(%a0)+,%d1-%d5/%a2-%a4
	movem.l	%d1-%d5/%a2-%a4,(%a1)
	movem.l	(%a0)+,%d1-%d5/%a2-%a4
	movem.l	%d1-%d5/%a2-%a4,32(%a1)
	lea	64(%a1),%a1
	subq.l	#1,%d0
	bne.s	1b
	movem.l	(%sp)+,%d2-%d5/%a2-%a5
	rts

| ---------------------------------------------------------------------------
| Four MOVE16 per iteration (64 bytes). Each MOVE16 moves one 16-byte line
| with a burst read and a burst write.

	.globl	_bc_copy_move16
_bc_copy_move16:
	move.l	4(%sp),%a0
	move.l	8(%sp),%a1
	move.l	12(%sp),%d0
	lsr.l	#6,%d0
1:	move16	(%a0)+,(%a1)+
	move16	(%a0)+,(%a1)+
	move16	(%a0)+,(%a1)+
	move16	(%a0)+,(%a1)+
	subq.l	#1,%d0
	bne.s	1b
	rts

| ---------------------------------------------------------------------------
| Writes only: 16 move.l of a register per iteration (64 bytes).

	.globl	_bc_fill_long16
_bc_fill_long16:
	move.l	4(%sp),%a1
	move.l	8(%sp),%d0
	lsr.l	#6,%d0
	move.l	#0x5AA5C33C,%d1
1:	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	move.l	%d1,(%a1)+
	subq.l	#1,%d0
	bne.s	1b
	rts

| ---------------------------------------------------------------------------
| Reads only: 16 move.l into registers per iteration (64 bytes). Returns the
| sum of the last values, so that nothing can be optimised away.

	.globl	_bc_read_long16
_bc_read_long16:
	move.l	%d2,-(%sp)
	move.l	8(%sp),%a0
	move.l	12(%sp),%d0
	lsr.l	#6,%d0
	moveq	#0,%d1
1:	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	move.l	(%a0)+,%d2
	add.l	%d2,%d1
	subq.l	#1,%d0
	bne.s	1b
	move.l	%d1,%d0
	move.l	(%sp)+,%d2
	rts
