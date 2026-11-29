# sv3fs – file system channel between the 68060 and PetaLinux on SuperVidel 3

Status: draft, protocol version 1. Nothing implemented yet. Implementation
is staged, see section 15.

sv3fs lets FreeMiNT (and later TOS) mount a directory tree that lives in the
PetaLinux system on the SuperVidel 3 as a drive, e.g. `u:\l`. No network, no IP
stack, and no Ethernet traffic is involved. Requests and replies go through
**mailbox channel 2** and **large buffer slots in the shared DDR3 area**.

| Side | Part | Notes |
|---|---|---|
| Linux (ARM) | `sv3fs.ko` | transport only: mailbox, slots, cache maintenance, `/dev/sv3fs` |
| Linux (ARM) | `sv3fsd` | user space server daemon, does the actual file system work |
| FreeMiNT | `sv3fs.xfs` | file system driver, this directory |
| TOS | later | MetaDOS driver, same protocol (see section 12) |


## 1. Goals

- **Throughput: several MB/s, target 10 MB/s** for large sequential reads and
  writes. NFS over `sv3eth` gives about 50 KB/s today. The SD card in the SV3
  reads at about 25 MB/s.
- Low cost per small operation (lookup, stat, readdir), since MiNT walks paths
  one component at a time.
- Survive a Falcon reset or crash without restarting anything on Linux.
- Keep the server in user space, so that it is easy to debug and cannot crash
  the Linux kernel.

How the throughput target is reached:

1. **Large slots.** Up to 64 KB of payload per request, so 10 MB/s is only
   about 160 requests per second.
2. **No extra copies.** The daemon `pread()`s / `pwrite()`s directly into /
   out of the slot (mmap of the shared area). The 68060 copies directly
   between the slot and the caller's buffer, with `MOVE16` when aligned.
3. **Several requests in flight.** The 68060 driver does read-ahead and
   write-behind on sequential access, so the SD card, the ARM and the 68060
   work at the same time instead of taking turns (section 9).
4. **Stat data in every reply that names a file** (lookup, create, readdir),
   so that most `getxattr` calls need no round trip.


## 2. Hardware

### Mailbox channel 2

See `sys/xdd/sv3tty/PROTOCOL.md`, section 1, for the register block. Channel 2
is free today.

| | Length FIFO | Data FIFO | Notes |
|---|---|---|---|
| ARM | `C21` | `C20` | C21 has an interrupt, device tree node `compatible = "vendor,sv3fs"` |
| 68060 | `0x800130A0` (`len_fifo`) | `0x80013090` (`data_fifo`) | base `0x80013080`, no interrupt |

sv3fs uses **only the length FIFO** (depth 256). Every message is one 32-bit
word that points to a slot. The data FIFO is not used. `RX_LFIFO_IE` for
channel 2 stays 0 as long as channel 2 has no interrupt on the 68060 side.

### Shared DDR3 area

The 16 MB area (ARM `0x37000000` – `0x37FFFFFF`, 68060 `0x9F000000` –
`0x9FFFFFFF`) is split into several reserved regions in the device tree
(`no-map`), each claimed by one driver. Every region starts on a multiple of
its own size.

| Size | ARM | 68060 | Used by |
|---|---|---|---|
| 1 MB | `0x37000000` | `0x9F000000` | `sv3mboxdriver` (sv3eth, uses the first 256 KB) |
| 1 MB | `0x37100000` | `0x9F100000` | free, reserved (default test area of `sv3bench`) |
| 2 MB | `0x37200000` | `0x9F200000` | **sv3fs** |
| 12 MB | `0x37400000` | `0x9F400000` | free, reserved |

The free regions stay reserved, so that Linux never uses them as normal RAM.
`sv3mboxdriver` takes the size of its region from the device tree and locks
it with `request_mem_region()`, so it must not cover the sv3fs region.

In the rest of this document, offsets in the DDR area are relative to the
start of the sv3fs region (68060 `0x9F200000`, ARM `0x37200000`).

On the 68060, the area is in the CT60 range `0x80000000`–`0xBFFFFFFF`
(no cache, no burst for normal accesses). `MOVE16` still gives four-word
bursts, which the FPGA bus interface supports.

On the ARM, `sv3mboxdriver` maps the area **cached (write-back)** and uses
`dma_sync_single_for_cpu()` / `..._for_device()` around every access. sv3fs
must do the same. That is the main reason why there is a small kernel module
and not only a UIO-based program: user space cannot do the cache maintenance,
and an uncached mapping would make the ARM side slow.

### Region layout

| Offset | Size | Contents |
|---|---|---|
| `0x000000` | `0x1000` | control page |
| `0x001000` | 30 × `0x11000` | slots 0..29 |
| `0x1FF000` | `0x1000` | reserved |

| | Value |
|---|---|
| Number of slots | 30 (`SV3FS_NSLOTS`) |
| Slot size | `0x11000` (68 KB) |
| Slot n at offset | `0x1000 + n * 0x11000` |

### Control page

Written only by the Linux module when it loads, read by the 68060 driver
after a resync to check that both sides agree on the layout. Big-endian.

| Offset | Type | Field | Notes |
|---|---|---|---|
| `0x00` | u32 | `magic` | `0x53563343` ("SV3C") |
| `0x04` | u16 | `version` | protocol version |
| `0x06` | u16 | `nslots` | 30 |
| `0x08` | u32 | `slot_offset` | `0x1000` |
| `0x0C` | u32 | `slot_size` | `0x11000` |
| `0x10` | u32 | `max_data` | `0x10000` |
| `0x14` | — | — | reserved, 0 |
| `0x100` | — | counters | for debugging, written by Linux (requests, replies, resyncs, link errors); layout defined by the module |

Inside a slot:

| Offset | Size | Contents |
|---|---|---|
| `0x0000` | `0x40` | request header (section 4) |
| `0x0040` | `0xC0` | reply header and fixed reply data |
| `0x0100` | `0xF00` | variable area: names, symlink targets, small records |
| `0x1000` | `0x10000` | data area: file data, directory entries (64 KB, 4 KB aligned) |

The data area is aligned to 4 KB both in DDR and relative to file offsets used
by read-ahead, which makes `MOVE16` (16-byte alignment) and the SD card
(4 KB blocks) happy.

**Slot ownership:** all slots belong to the 68060. The 68060 picks a free
slot, fills in the request, and sends a `REQ` word. From then on the slot
belongs to Linux until Linux sends the `RSP` word for it. The reply is
written into the same slot. Linux never picks a slot itself.


## 3. Mailbox words

```
 31  28 27         16 15                0
+------+-------------+------------------+
| type |    slot     |       seq        |
+------+-------------+------------------+
```

| Type | Name | Direction | Meaning |
|---|---|---|---|
| `0x1` | `REQ` | 68060 → Linux | request in slot `slot` is ready |
| `0x2` | `RSP` | Linux → 68060 | reply in slot `slot` is ready |
| `0xE` | `RESYNC` | 68060 → Linux | start resync, `seq` = session nonce, `slot` = protocol version |
| `0xF` | `RESYNC_ACK` | Linux → 68060 | resync done, same nonce and version |

All other types are reserved and ignored by the receiver.

`seq` is a 16-bit counter, incremented by the 68060 for every request. It is
also written into the slot header. The receiver of a word **compares the
`seq` in the word with the `seq` in the slot header**. If they differ, the DDR
write has not landed yet (the mailbox and DDR take different paths through the
FPGA), and the receiver re-reads the header after a short delay. After about
1 ms without a match, the message is treated as a link error (section 10).

Ordering rules for the sender:

- 68060: write the whole slot (data, variable area, header) first, header word
  `seq` last, then the mailbox word.
- Linux: write the reply data and the reply header, then
  `dma_sync_single_for_device()` over what was written, then `wmb()`, then
  the mailbox word. The slot is mapped cached on the ARM, and the sync writes
  whole cache lines, so the order of the field writes inside the slot does not
  matter there. What orders the data before the mailbox word is the sync and
  the barrier. The `seq` check is still needed, because the FPGA can deliver
  the mailbox word to the 68060 before the DDR write has landed.


## 4. Request header (offset `0x0000`)

All fields are **big-endian**, at fixed offsets. Strings are in the Atari
character set, NUL-terminated, and padded with zeros to a multiple of 4 bytes.

| Offset | Type | Field | Notes |
|---|---|---|---|
| `0x00` | u32 | `magic` | `0x53563346` ("SV3F") |
| `0x04` | u16 | `opcode` | section 6 |
| `0x06` | u16 | `seq` | same as in the mailbox word |
| `0x08` | u16 | `flags` | per opcode |
| `0x0A` | u16 | `export` | export (drive) number, from `HELLO` |
| `0x0C` | u32 | `h1` | handle 1 (usually the directory or the file) |
| `0x10` | u32 | `h2` | handle 2 (e.g. target directory of `RENAME`) |
| `0x14` | u32 | `fid` | open file id, from `OPEN` |
| `0x18` | u64 | `offset` | file offset or directory position |
| `0x20` | u32 | `count` | bytes or entries wanted |
| `0x24` | u32 | `arg0` | per opcode (mode, attrib, whence, ...) |
| `0x28` | u32 | `arg1` | per opcode |
| `0x2C` | u32 | `arg2` | per opcode |
| `0x30` | u16 | `name1_len` | bytes without NUL, 0 = none |
| `0x32` | u16 | `name2_len` | bytes without NUL, 0 = none |
| `0x34` | u32 | `data_len` | bytes in the data area (`WRITE`) |
| `0x38` | u32 | — | reserved, 0 |
| `0x3C` | u32 | — | reserved, 0 |

`name1` starts at `0x0100`. `name2` follows `name1` (after its NUL and padding).
A name is a single path component unless the opcode says otherwise. The total
of both names may not exceed `0xF00` bytes.

### Reply header (offset `0x0040`)

| Offset | Type | Field | Notes |
|---|---|---|---|
| `0x40` | u16 | `seq` | copy of the request `seq`, written last |
| `0x42` | u16 | `flags` | `0x0001` = `attr` valid |
| `0x44` | s32 | `result` | ≥ 0: result value, < 0: MiNT error code (section 8) |
| `0x48` | u32 | `handle` | new handle (`LOOKUP`, `CREATE`, `MKDIR`, `ROOT`) |
| `0x4C` | u32 | `fid` | new file id (`OPEN`) |
| `0x50` | u32 | `data_len` | bytes in the data area |
| `0x54` | u32 | `var_len` | bytes in the variable area (`READLINK`, `GETNAME`) |
| `0x58` | u64 | `next` | next directory position (`READDIR`) |
| `0x60` | 72 | `attr` | attribute record, section 5 |
| `0xA8` | — | — | reserved up to `0xFF` |


## 5. Attribute record (72 bytes)

| Offset | Type | Field | Notes |
|---|---|---|---|
| `0x00` | u32 | `mode` | Unix mode incl. file type bits (same values as MiNT `S_IF*`) |
| `0x04` | u32 | `nlink` | |
| `0x08` | u32 | `uid` | |
| `0x0C` | u32 | `gid` | |
| `0x10` | u64 | `size` | |
| `0x18` | u64 | `blocks` | 512-byte blocks |
| `0x20` | u32 | `blksize` | |
| `0x24` | u32 | `attrib` | TOS attributes (`FA_DIR`, `FA_RDONLY`, `FA_HIDDEN`, ...), computed by the server |
| `0x28` | u64 | `ino` | Linux inode number |
| `0x30` | u32 | `atime` | seconds since 1970, UTC |
| `0x34` | u32 | `atime_ns` | |
| `0x38` | u32 | `mtime` | |
| `0x3C` | u32 | `mtime_ns` | |
| `0x40` | u32 | `ctime` | |
| `0x44` | u32 | `ctime_ns` | |

Times are UTC. The 68060 driver converts them to whatever MiNT wants (local
time, DOS format) with the kernel's own helpers, so the server does not need to
know the time zone of the Falcon.


## 6. Operations

Handles are described in section 7. "attr" in the reply column means that
`attr` is filled in and `flags` bit 0 is set.

### Session

| Code | Name | Request | Reply |
|---|---|---|---|
| `0x00` | `HELLO` | `arg0` = protocol version, `arg1` = slot count, `arg2` = max data per slot | `result` = number of exports, variable area = export table |
| `0x01` | `PING` | `data_len` bytes of data, `count` = bytes wanted back, `arg0` = PING flags | `count` bytes in the data area, `result` = checksum or 0 |
| `0x02` | `STATFS` | `export` | variable area: total/free/available blocks, block size, max name length |

`PING` is for testing and for the measurements in section 13. `data_len`
(68060 → Linux) and `count` (Linux → 68060) are independent, so each
direction can be measured on its own. PING flags in `arg0`:

| Bit | Meaning |
|---|---|
| `0x01` | the server reads all `data_len` bytes and returns the sum of the data as 32-bit big-endian words (wrapping) in `result` |
| `0x02` | the server fills the `count` reply bytes with a pattern: word i (from 0) = `seq << 16 \| (i & 0xFFFF)`, XOR `0x5A5A5A5A`. Without this flag the reply data area is left as it is (the request data, if any, comes back unchanged) |

Without flag `0x01` the server does not touch the request data, which
measures the transport alone.

Export table entry: u16 drive letter (`'A'`..`'Z'`, or 0 = let the driver
choose), u16 flags (`READONLY`, `CASE_INSENSITIVE`, `TOS_NAMES`), NUL-terminated
label. The Linux paths are known only to the server (configuration file).

### Names and attributes

| Code | Name | Request | Reply |
|---|---|---|---|
| `0x10` | `ROOT` | `export` | `handle`, attr |
| `0x11` | `LOOKUP` | `h1` = dir, `name1` | `handle`, attr |
| `0x12` | `GETATTR` | `h1` | attr |
| `0x13` | `SETATTR` | `h1`, `arg0` = mask, values in the data area (attr record) | attr |
| `0x14` | `CREATE` | `h1` = dir, `name1`, `arg0` = mode, `arg1` = TOS attrib | `handle`, attr |
| `0x15` | `MKDIR` | `h1` = dir, `name1`, `arg0` = mode | `handle`, attr |
| `0x16` | `RMDIR` | `h1` = dir, `name1` | — |
| `0x17` | `REMOVE` | `h1` = dir, `name1` | — |
| `0x18` | `RENAME` | `h1` = old dir, `name1`, `h2` = new dir, `name2` | — |
| `0x19` | `SYMLINK` | `h1` = dir, `name1`, `name2` = target (a path) | — |
| `0x1A` | `READLINK` | `h1` | variable area = target |
| `0x1B` | `HARDLINK` | `h1` = old dir, `name1`, `h2` = new dir, `name2` | — |
| `0x1C` | `GETNAME` | `h1` = relative to, `h2` = dir | variable area = path from `h1` to `h2` |
| `0x1D` | `MKNOD` | reserved, returns `ENOSYS` for now | |

`SETATTR` mask bits: `0x01` mode, `0x02` uid, `0x04` gid, `0x08` size
(truncate), `0x10` atime, `0x20` mtime, `0x40` TOS attrib (read-only bit maps
to the `w` bits). It covers `chmod`, `chown`, `chattr`, `Fdatime`/`utime` and
truncation.

### Directories

| Code | Name | Request | Reply |
|---|---|---|---|
| `0x20` | `READDIR` | `h1` = dir, `offset` = position (0 = start), `count` = max entries, `flags` bit 0 = TOS mode | data area = entries, `result` = number of entries, `next` = position to continue from, 0 = end |

Directory entry in the data area, 4-byte aligned:

| Offset | Type | Field |
|---|---|---|
| `0x00` | u16 | `rec_len` (whole entry incl. padding) |
| `0x02` | u16 | `name_len` |
| `0x04` | u32 | `handle` |
| `0x08` | 72 | `attr` |
| `0x50` | — | name, NUL, padding |

A 64 KB data area holds several hundred entries, so most directories are read
with one request. The 68060 driver keeps the entries in a buffer that belongs
to the `DIR` (pointer in `DIR.fsstuff`) and serves `readdir()` from it. A
directory position is an opaque 64-bit value from the server (the
`telldir()` cookie). `rewinddir` is local: position 0.

There are no `OPENDIR`/`CLOSEDIR` requests. The server keeps a small cache of
open Linux directory streams keyed by handle and position and closes them on
its own.

### Files

| Code | Name | Request | Reply |
|---|---|---|---|
| `0x30` | `OPEN` | `h1`, `arg0` = MiNT `O_*` flags | `fid`, attr |
| `0x31` | `CLOSE` | `fid` | — |
| `0x32` | `READ` | `fid`, `offset`, `count` ≤ 64 KB | data area, `result` = bytes read (0 = EOF) |
| `0x33` | `WRITE` | `fid`, `offset`, `data_len` ≤ 64 KB | `result` = bytes written, attr (new size and mtime) |
| `0x34` | `FSYNC` | `fid` | — |

`READ` and `WRITE` always carry an explicit offset (`pread`/`pwrite`), so the
file position is kept by the 68060 driver and `lseek` needs no round trip
(`SEEK_END` uses the cached size, refreshed with `GETATTR` when needed).
Explicit offsets also make it possible to have several `READ`/`WRITE` for the
same file in flight.

File locking (`F_SETLK` etc.) is done locally in the 68060 driver, like in
hostfs. `Fselect` is always ready.


## 7. Handles and file ids

A **handle** is a 32-bit number that the server gives out for a file system
object. The 68060 driver puts it into `fcookie.index`. Handle 0 is invalid.

- The server keeps a table of nodes: `{ parent handle, name, inode number }`.
  The Linux path is built by walking up to the export root. `RENAME` only
  changes `parent` and `name` of one node, so handles inside a renamed
  directory stay valid.
- A handle stays valid for the whole session, also after `REMOVE` (it then
  gives `ENOENT`). There is **no reference counting** over the link:
  `dupcookie` and `release` are local no-ops on the 68060 side. This saves a
  round trip on every path walk. The cost is a few dozen bytes of memory on the
  Linux side for every name that has been looked up, which is fine for this
  use. A `FORGET` request can be added later if needed.
- The same object reached by the same path gives the same handle (the server
  looks up `{parent, name}` first).

A **file id** (`fid`) is the server's index of an open Linux file descriptor.
It lives from `OPEN` to `CLOSE`. The 68060 driver stores it in the `FILEPTR`.

All handles and file ids belong to the session and disappear on resync.


## 8. Errors

`result` < 0 is a MiNT error code from `mint/errno.h` (for example `ENOENT`
= -33, `EACCES` = -36). The server maps `errno` to these codes with a table, so
the 68060 driver can pass `result` on directly.

Protocol errors (bad magic, unknown opcode, handle out of range, names that do
not fit) give `EINVAL` or `ENOSYS`, never a crash. The server checks every
length and handle that comes from the 68060.


## 9. Concurrency, waiting and pipelining

### Linux side

The server may process requests in any order and with several threads. It
answers each request in its own slot, so the order of `RSP` words does not
matter. Requests for the same `fid` are performed in the order they arrived.

### 68060 side

FreeMiNT does not switch processes while one is in kernel code, unless that
code sleeps. The driver therefore:

1. takes a free slot (if none is free: sleep until a reply frees one),
2. fills it in and sends `REQ`,
3. polls the length FIFO for a short time,
4. and if the reply has not come, sleeps and checks again from a kernel
   timeout (every tick, 5 ms) until it comes.

The poll time in step 3 is a tunable, set from the `PING` round trip time
(section 13). It matters most for small requests: if a `LOOKUP` takes
0.3 ms on Linux but the 68060 has gone to sleep after 0.1 ms, every path
component costs a whole tick. Read-ahead hides this for large files, but not
for path walks and `stat`. This makes an interrupt for channel 2 the likely
next FPGA change once the transport works.

Each process that waits sleeps on its own slot, so several processes can
have requests in flight at the same time. Replies are taken from the FIFO by
whoever polls next (a waiting process or the timeout) and the owner of the
slot is woken.

If channel 2 gets a 68060 interrupt later (like channel 0), step 4 is replaced
by a sleep that the interrupt ends. The protocol does not change. When
changing the interrupt enable bit, use `spl7()` instead of toggling IE with
interrupts on (see the IACK problem in sv3eth).

### Read-ahead and write-behind

This is where the throughput comes from. For a file that is read
sequentially, the driver keeps up to `SV3FS_READAHEAD` (e.g. 4) `READ`
requests of 64 KB in flight ahead of the current position. A large
`Fread()` is split into 64 KB requests that are all sent before the driver
waits for the first one. While the 68060 copies one slot, the server reads the
next ones from the SD card.

For writes, the driver copies the data into a slot, sends `WRITE` and returns
to the caller without waiting, as long as a slot is free. Errors from such a
write are returned by the next `write`, `fsync` or `close` on the same file,
like NFS clients do. `close` waits for all outstanding writes.

Budget for 10 MB/s (to be checked by measurement, see section 13):

| Step | Per 64 KB | At 10 MB/s |
|---|---|---|
| SD card read, 25 MB/s | 2.6 ms | overlapped |
| ARM cache clean of the slot | small | overlapped |
| 68060 copy DDR → FastRAM | ? | must be under about 6 ms, i.e. over 11 MB/s |
| Mailbox round trip and wake-up | < 0.1 ms polled, up to one tick when sleeping | hidden by read-ahead |

The copy speed of the 68060 from the DDR area is the unknown that decides
whether 10 MB/s is possible.


## 10. Resync

Purpose: get both sides into a known state after a Falcon reset or crash,
loading the Linux module, restarting the daemon, or a link error (bad magic,
`seq` that never matches, reply for a slot that is not in use).

The two sides have a link state, **WAIT** or **UP**. Both start in WAIT.

- **68060:** sends `RESYNC` with a new 16-bit nonce (e.g. from the timer) and
  the protocol version in the slot field, and goes to WAIT. In WAIT, every
  word except a `RESYNC_ACK` with the same nonce is discarded. If no answer
  comes within 1 s, it repeats every 2 s. When the answer comes: all slots
  free, all handles and file ids invalid, then `HELLO`, then UP.
- **Linux (module):** on `RESYNC`, it stops handing out new requests, waits
  until the daemon has answered or dropped every request that it already has,
  drops those replies, tells the daemon to reset (close all file descriptors,
  clear the node table), and sends `RESYNC_ACK` with the same nonce and
  version. If the version is not supported, it answers with its own version and
  the 68060 driver gives up with a message.
- If the daemon is not running, the module still answers `RESYNC`, and
  answers every `REQ` itself with a minimal reply header (`seq` and
  `result` = `ENODEV`). The 68060 driver then reports the drive as not ready
  instead of hanging.

What the 68060 driver does with the files that are open in MiNT after a resync
that it did not start itself (Linux side restarted): every later access gives
`EIO`, until the file is closed. Path names are looked up again from the root.
Since handles are not stable over a resync, cached cookies in the kernel (for
example the current directory of a process) are invalid. The driver keeps a
session number in `fcookie.aux` and returns `EIO` for a cookie from an older
session. (Open item: whether lookups through such a cookie can be repaired by
the driver.)


## 11. Names

- **Character set:** names on the wire are in the Atari character set. The
  server converts to and from UTF-8, using `charset.c` from sv3tty. Names that
  cannot be converted are shown with a replacement character and cannot be
  opened.
- **Case:** exports with `CASE_INSENSITIVE` ("half sensitive", like hostfs and
  FAT under MiNT) look up the exact name first and then do a case-insensitive
  match in the directory. The server caches directory listings for this.
- **TOS mode** (`READDIR` flag bit 0, from `Fsfirst`/`Fsnext`): the server
  returns only names that fit 8+3, or shortened names in the style of
  `hostfs`. Open item, see section 14.
- **Safety:** names in requests are single components. `.`, `..` and names
  containing `/` are rejected. The server never leaves the export directory
  (it works with `openat()` relative to the export root and
  `O_NOFOLLOW` where needed, and resolves symlinks only inside the export).


## 12. TOS driver (later)

ARAnyM's hostfs is built both as a MiNT XFS and as a MetaDOS driver for plain
TOS (see `ARAnyM_MetaDOS` in `sv3fs_dev.c`). The same is possible here: the
protocol, the daemon and the module stay the same. Only the glue on the 68060
side changes, and under TOS the driver simply polls while waiting.


## 13. Measurements to do first

Before most of the driver is written, measure the transport with `PING`:

1. 68060 copy speed DDR → FastRAM and FastRAM → DDR with `MOVE16` and with
   `move.l` loops, 64 KB at a time. Tool: `test/sv3bench` (without `-v`).
   Must be repeated with FPGA rev 306 or later, where `MOVE16` reads from
   the DDR area are correct.
2. `PING` round trip time with empty data (polled).
3. `PING` with 64 KB 68060 → Linux, 64 KB Linux → 68060 and both, with and
   without PING flag `0x01`, and 1, 2 and 4 requests in flight.
4. On Linux: `pread()` from the SD card into the slot mapping, with the cache
   maintenance.

These numbers decide the slot count, the read-ahead depth, and whether the
target of 10 MB/s is realistic.


## 14. Open items

- TOS 8+3 names in `READDIR`: filter, shorten, or leave to MiNT.
- 68060 interrupt for channel 2 (`int_interrupt6`, vector `0xCB` = 203?) in
  the FPGA.
- Configuration file of the daemon: exports, drive letters, read-only,
  case-insensitive, user and group that the daemon runs as (it should not run
  as root).
- Large files (> 2 GB): offsets are 64-bit on the wire, but MiNT's `lseek` is
  32-bit. Fine for now.
- Renaming `sv3mboxdriver` (it is the Ethernet driver) is left for later.


## 15. Implementation order

1. **Linux, PetaLinux firmware version 1.31.0:**
   - device tree: split the 16 MB area into the regions of section 2, and
     change `C21` from `generic-uio` to `compatible = "vendor,sv3fs"` with
     `memory-region` pointing to the sv3fs region (like the `C11` node of
     sv3tty);
   - `sv3fs.ko`: map the region, write the control page, take the `C21`
     interrupt, answer `RESYNC`, and answer every `REQ` with `ENODEV` while
     no daemon has `/dev/sv3fs` open.
2. **68060:** `sv3fs_link.c/.h` (slots, resync, send, poll), shared by the
   later XFS and MetaDOS drivers, and a TOS test program. It can be tested
   against the module alone (`RESYNC_ACK`, `ENODEV`).
3. **Linux:** `sv3fsd` with `HELLO` and `PING`. Then measurements 2–4 of
   section 13.
4. **Read-only file system**, eight operations: `HELLO`, `STATFS`, `ROOT`,
   `LOOKUP`, `GETATTR`, `READDIR`, `OPEN`/`READ`/`CLOSE`. Read-ahead.
5. **Writing:** `WRITE`, `CREATE`, `MKDIR`, `RMDIR`, `REMOVE`, `RENAME`,
   `SETATTR`, `FSYNC`. Write-behind.
6. The rest: links, `GETNAME`, TOS 8+3 names, MetaDOS driver.

Until step 5, the server refuses every opcode it does not implement with
`ENOSYS`.


## 16. Interface between `sv3fs.ko` and `sv3fsd`

The daemon opens `/dev/sv3fs` (only one opener at a time) and uses three
calls:

- **`mmap()`** of the whole 2 MB region, cached. The daemon reads requests
  and writes replies directly there.
- **`read()`** blocks until at least one request is waiting and returns one
  or more 32-bit words. A `REQ` word means: the slot is ready to use, the
  module has already done `dma_sync_single_for_cpu()` on the request header,
  the variable area and the first `data_len` bytes of the data area. A
  `RESYNC` word means: the 68060 has started a resync. The daemon closes all
  files, clears its node table, and answers with a `RESYNC_ACK` word.
- **`write()`** of one or more `RSP` words (or the `RESYNC_ACK`). For a `RSP`,
  the module reads `data_len` and `var_len` from the reply header, does
  `dma_sync_single_for_device()` on the reply header, the variable area and
  those data bytes, and sends the word to the 68060.

No `ioctl` is needed. While no daemon has the device open, the module answers
`REQ` words itself with `ENODEV` (section 10). When the daemon closes the
device or dies with requests outstanding, the module answers those with
`ENODEV` as well.
