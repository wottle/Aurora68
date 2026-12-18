# Serial B and a Software FujiNet for the Lisa: Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Lisa programs that speak FujiBus on Serial B (Lisa Store, LisaFuji) work on the Aurora68 Lisa with no extra hardware, including HTTPS and `M:` disk mounts into the emulated Sony drive.

**Architecture:** The FujiBus responder, an HTTP(S) client (Riptide TCP + BearSSL) and a small glue layer go into Riptide's card program (`lisa-net.a68`), which already runs on the kernel's own card (LisaTCP T1, `ltcp_main`, a turn every 10 ms). Serial B bytes and `M:` image chunks travel through a new `struct lisacard_serial` placed in the unused tail of the version-3 extension. The board code (`lisa_board.c`, shared by the Pi kernel and `lisarun`) connects the SCC's channel B to that struct, paces bytes into the Lisa at 9600 baud, and inserts mounted images into the Sony drive.

**Tech Stack:** C (gnu99/gnu11), Riptide TCP/IP, BearSSL 0.6, Musashi-based Lisa board, `lisarun` host build, Docker `ubuntu:24.04` for builds and tests.

**Spec:** `docs/superpowers/specs/2026-12-15-lisa-serial-b-fujinet-design.md` (in this repo)

## Repositories and how to run things

- **A** = `~/Documents/aurora68-work/Aurora68`, branch `lisa-serial-b-fujinet` (kernel, board, `lisarun`; MPL-2.0).
- **R** = `~/Documents/aurora68-work/riptide`, branch `lisa-fujinet` (card program; GPL-2.0-only).
- Responder source to import: `~/Documents/Development/lisaem-fujimedia/src/lisa/io_board/fujibus.c`, `fujibus.h`,
  and its tests `tests/fujibus_test.c`, `tests/fujibus_media_test.c` beside them.
- Every build and test runs in the container `a68b` (`docker run -d --name a68b -v ~/Documents/aurora68-work:/work
  ubuntu:24.04 sleep infinity`, then `apt-get install -y build-essential python3 python3-pil cmake device-tree-compiler
  gcc-aarch64-linux-gnu`-equivalent via `A/dev/setup-linux.sh`). Paths below are inside it: `/work/Aurora68`,
  `/work/riptide`.
- Kernel build: `cmake -S /work/Aurora68/emu68 -B /build/psmac -DCMAKE_TOOLCHAIN_FILE=/work/Aurora68/emu68/toolchains/aarch64-linux-gnu-13.cmake -DTARGET=raspi64 -DVARIANT=psmac -DCMAKE_BUILD_TYPE=Release && cmake --build /build/psmac -j4`.
- `lisarun`: `/work/Aurora68/tools/lisa/build.sh` (output `build/lisa/lisarun`).
- Card: `make -f Makefile.lisa host check` (process `build/lisa/riptide-lisacard`) and
  `make -f Makefile.lisa arm AURORA68=/work/Aurora68` (`build/lisa/lisa-net.a68`).

## Global Constraints

- Kernel and board code stay MPL-2.0; nothing GPL (Riptide, the responder, BearSSL glue) is compiled into the kernel.
- The responder arrives in R as Mike's contribution under GPL-2.0-only: replace its header with `SPDX-License-Identifier: GPL-2.0-only` and a line "Contributed by its author, Mike Wottle, from the LisaEm fuji-media fork".
- `emu68/src/lisa/lisacard.h` exists in both repos and the two copies stay byte-identical.
- No change to `LISACARD_BYTES` (7264), `LISACARD_EXT_BYTES` (8220), `LISACARD_FILES_BYTES` (15,484) or `LISACARD_SERVICE_BYTES` (16384): the new struct lives inside `struct lisacard_ltcp`'s `pad`.
- Serial B pace: 9600 baud (one byte per 1.0417 ms of Lisa time); never more than the SCC's three-byte receive FIFO holds.
- `M:` images: at most `FUJI_MEDIA_MAX` (1 MB) and held in host memory only; nothing written to the SD card.
- `cmdline.txt`: `lisa.serialb=fujinet|off`; FujiNet is the default when `lisa-net.a68` is on the card.
- When Serial B is quiet, no card turns beyond today's (`LISA_LTCP_EVERY_MS` = 10 ms, and only while the host's card runs).
- Code and comments follow the files around them (upstream writes dated, plain-English comments and records); each repo's own coding style holds.
- Commits end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

1. **A Lisa program writes to Serial B while the card is not running, or after Lagoon took the card**: bytes are dropped, the Lisa program times out as with no FujiNet attached, the Lisa never hangs. Test in Task 4 (`serialtest`: card absent).
2. **A mount that fails part way** (connection dropped, length short, SHA-256 mismatch, not Disk Copy 4.2): the collected bytes are discarded, the drive is untouched, `M:` STATUS reports the error. Tests in Task 1 (hash, format, error after some data) and Task 4 (bad image at END).
3. **MOUNT while a diskette is in the drive**: answered `FUJI_MOUNT_DISK_PRESENT`, no download. Test in Task 1.
4. **HTTPS realities**: chunked bodies, a redirect to another https URL, a certificate that does not verify, a clock not yet set from the network. Tests in Task 2.
5. **Large replies toward the Lisa** (an N: read of several KB): bytes queue in the card and the host, flow at 9600 baud, none lost when the FIFO is full. Test in Task 4 (`serialtest`: 4 KB reply).

---

### Task 1: The FujiBus responder in Riptide, with a streaming `M:`

**Files (R):**
- Create: `src/lisa/fujibus.c`, `src/lisa/fujibus.h` (imported, then changed as below)
- Create: `tests/lisa/t_fujibus.c`, `tests/lisa/t_fujibus_media.c` (ported from LisaEm's tests)
- Modify: `Makefile.lisa` (`check:` builds and runs both tests; `CARD_SRC` gains `src/lisa/fujibus.c`)

**Interfaces:**
- Produces (in `fujibus.h`), replacing `media_insert`:
  - `int (*media_begin)(void *ctx, const char *name, uint32_t total);` 0 = accepted (total ≤ `FUJI_MEDIA_MAX`)
  - `int (*media_data)(void *ctx, const uint8_t *p, size_t n);` 0 = taken; nonzero aborts the mount
  - `int (*media_end)(void *ctx, int ok);` called once; with `ok` 1 returns 0 if inserted, else `FUJI_MERR_*`; with `ok` 0 the host discards
- Produces, for streamed bodies: `void fujibus_http_body(fujibus_t *fb, const uint8_t *p, size_t n);` (body bytes as they arrive) followed by the existing `fujibus_http_done(fb, status, NULL, 0)`. N: requests keep buffering inside the responder (as today); `M:` downloads are passed straight to `media_data` with an incremental SHA-256.
- Keeps: `fujibus_init`, `fujibus_free`, `fujibus_rx_byte`, `fujibus_tx_pop`, `fujibus_host_is_local`, all `FUJI_*` constants.

- [ ] **Step 1: Import the files unchanged except for the header (GPL-2.0-only, contribution line); port the two tests to build in R (`-Isrc/lisa`), with their existing assertions.**
- [ ] **Step 2: Run them:** `make -f Makefile.lisa check` → both pass against the imported (unchanged) responder.
- [ ] **Step 3: Change `t_fujibus_media.c` to the streaming host:** a fake host recording `media_begin/data/end` calls. Assertions: a good 819,284-byte DC42 fed in 1,000-byte `fujibus_http_body` pieces gives one `media_begin(name, 819284)`, data totalling 819,284 bytes, `media_end(ok=1)`, then STATUS state "mounted"; a wrong SHA-256 gives `media_end(ok=0)` and STATUS error `FUJI_MERR_SHA256`; a body whose first 84 bytes are not a DC42 header gives `media_end(ok=0)` and `FUJI_MERR_FORMAT` (or the existing format code); MOUNT with `media_disk_present` returning 1 answers `FUJI_MOUNT_DISK_PRESENT` and calls no `http_start`; a `fujibus_http_done` with an error status after some data gives `media_end(ok=0)`.
- [ ] **Step 4: Run:** fails (no streaming API).
- [ ] **Step 5: Implement the streaming API in `fujibus.c`.** The SHA-256 runs incrementally over `media_data` bytes (keep the responder's own SHA-256 code, made incremental, so the unit tests need no BearSSL). The DC42 header check uses the first 84 bytes as they arrive; the full-image format check is the host's (Task 4).
- [ ] **Step 6: Run:** `make -f Makefile.lisa check` → all pass, including Riptide's existing `t_slip`, `run.sh`, `ltcp_run.sh`.
- [ ] **Step 7: Commit (R):** `git commit -m "Lisa card: the FujiBus responder (from LisaEm fuji-media, its author's contribution), with a streaming M:"`

### Task 2: An HTTP(S) client on Riptide with BearSSL

**Files (R):**
- Create: `src/lisa/fuji_http.c`, `src/lisa/fuji_http.h`
- Create: `tools/lisa/get-bearssl.sh` (fetches BearSSL 0.6 into `deps/bearssl-0.6`, checks its SHA-256, as Aurora68's `mac/browser/Makefile` gets it) and `tools/lisa/mkta.py` (copied from `A/mac/browser/tools/mkta.py`, which is GPL-2.0-only like R) producing `build/lisa/fuji_ta.c` from a CA bundle (`/etc/ssl/certs/ca-certificates.crt` in the container)
- Create: `tests/lisa/fuji_http_run.sh`, `tests/lisa/t_fuji_http.c`, `tests/lisa/https_peer.py` (a local HTTP/HTTPS server with a test CA)
- Modify: `Makefile.lisa` (BearSSL sources in host and ARM builds, `BEARSSL ?= deps/bearssl-0.6`, the anchors file; `check:` runs `fuji_http_run.sh`)

**Interfaces:**
- Produces:
  - `int fuji_http_start(struct fuji_http *h, const char *method, const char *url, const uint8_t *body, size_t len, void (*on_body)(void *ctx, const uint8_t *p, size_t n), void (*on_done)(void *ctx, int status), void *ctx);` 0 started
  - `void fuji_http_poll(struct fuji_http *h);` does what it can without waiting (called every card turn)
  - `int fuji_http_busy(const struct fuji_http *h);`
  - `void fuji_http_set_time(uint32_t unix_seconds);` the time X.509 checks use when Riptide's own clock is not set
  - status values passed to `on_done` are the responder's `FUJI_ST_*` (OK 1, NOTFOUND 170, NOCONN 207)
- Consumes: Riptide's DNS and TCP calls exactly as `src/lisa/ltcp_prov.c` uses them (non-blocking, polled).

- [ ] **Step 1: Write `t_fuji_http.c`** driving `riptide`'s host build against `https_peer.py` over the same test network `tests/lisa/run.sh` uses (`tap.py`/`testpeer.py`). Assertions: `GET http://peer/hello` → body "hello\n", status OK; `GET https://peer/big` (100,000 bytes, chunked) → exact bytes; `https://peer/redirect` (302 to `https://peer/hello`) → "hello\n"; `https://peer/hello` with a server certificate not signed by the test anchors → status NOCONN and no body; time unset and `fuji_http_set_time(1_765_000_000)` given → handshake succeeds; `POST https://peer/echo` with 300 bytes → same 300 bytes back; `GET https://peer/missing` (404) → NOTFOUND.
- [ ] **Step 2: Run** `sh tests/lisa/fuji_http_run.sh` → fails (no client).
- [ ] **Step 3: Implement** a state machine (resolve, connect, BearSSL handshake for https, send, head, body: Content-Length, chunked, or to close; up to 5 redirects to https only; `Connection: close`; one request at a time). Anchors: the generated `fuji_ta.c`; the test build links the test CA's anchors instead.
- [ ] **Step 4: Run** → all pass; `make -f Makefile.lisa check` still green.
- [ ] **Step 5: Commit (R):** `git commit -m "Lisa card: an HTTP and HTTPS client on Riptide, with BearSSL"`

### Task 3: The shared `struct lisacard_serial` and the card's FujiNet glue

**Files:**
- Modify (A and R, identical): `emu68/src/lisa/lisacard.h` / `src/lisa/lisacard.h`
- Create (R): `src/lisa/fuji_card.c`, `src/lisa/fuji_card.h`
- Modify (R): `src/lisa/ltcp_prov.c` (`ltcp_main`'s loop calls `fuji_card_turn()` each pass and sets `card_hurry` while it is busy)
- Create (R): `tests/lisa/fuji_run.sh`, `tests/lisa/fujiterm.py` (drives `riptide-lisacard` with version-3 blocks as `ltcpterm.py` does, writing Serial B bytes and reading replies)

**Interfaces (lisacard.h), inside `struct lisacard_ltcp`, replacing the start of `pad`:**

```c
#define LISACARD_SERIAL_MAGIC 0x4C535242u  /* 'LSRB' */
#define LISACARD_SB_DATA      512u         /* Serial B bytes each way a turn */
#define LISACARD_MEDIA_DATA   2048u        /* an M: image chunk a turn */
/* host_flags */
#define LISACARD_SB_H_ON      1u           /* the host wants a FujiNet on Serial B */
/* media_op (card), one per media_seq */
#define LISACARD_MEDIA_BEGIN  1u           /* media_total, media[] the name (NUL-ended) */
#define LISACARD_MEDIA_DATA_OP 2u          /* media_len bytes in media[] */
#define LISACARD_MEDIA_END    3u           /* media_total 1 = good: check and insert; 0 = discard */
#define LISACARD_MEDIA_EJECT  4u
#define LISACARD_MEDIA_STATUS 5u           /* ask whether a diskette is in the drive */
struct lisacard_serial {                   /* big-endian, as the rest of the block */
    uint32_t magic;            /* host: LISACARD_SERIAL_MAGIC */
    uint16_t host_flags;       /* host: LISACARD_SB_H_* */
    uint16_t to_card_len;      /* host: bytes the Lisa sent, in to_card[] */
    uint16_t to_lisa_room;     /* host: how many bytes it can take this turn (<= LISACARD_SB_DATA) */
    uint16_t to_lisa_len;      /* card: bytes for the Lisa, in to_lisa[] */
    uint16_t media_seq;        /* card: one more for each new media_op */
    uint16_t media_ack;        /* host: media_seq once dealt with */
    uint16_t media_op;         /* card: LISACARD_MEDIA_* */
    uint16_t media_len;        /* card: bytes in media[] */
    int16_t  media_result;     /* host: 0 done; else FUJI_MERR_* / FUJI_EJECT_*; STATUS: 1 disk in, 0 none */
    uint16_t spare;            /* 0 */
    uint32_t media_total;      /* card: see media_op */
    uint32_t host_time;        /* host: Unix seconds (UTC) now, or 0 */
    uint8_t  to_card[LISACARD_SB_DATA];
    uint8_t  to_lisa[LISACARD_SB_DATA];
    uint8_t  media[LISACARD_MEDIA_DATA];
};
#define LISACARD_SERIAL_BYTES 3104u
_Static_assert(sizeof(struct lisacard_serial) == LISACARD_SERIAL_BYTES, "struct lisacard_serial is 3104 bytes");
/* struct lisacard_ltcp's pad becomes: struct lisacard_serial serial; uint8_t pad[LISACARD_EXT_BYTES - 12u -
   LISACARD_LTCP_EXCH - LISACARD_SERIAL_BYTES]; its existing _Static_assert must still hold. */
```

(Header 32 bytes; the builder recomputes and fixes `LISACARD_SERIAL_BYTES` if the field list changes, keeping the asserts.)

- Produces (R, `fuji_card.h`): `void fuji_card_turn(struct lisacard_serial *s);` `int fuji_card_busy(void);`
  Behaviour each turn when `magic` matches and `LISACARD_SB_H_ON` is set: feed `to_card[0..to_card_len)` to `fujibus_rx_byte`; pop at most `to_lisa_room` bytes from `fujibus_tx_pop` into `to_lisa`; poll `fuji_http`; map the responder's media callbacks onto `media_op`/`media_seq` (one op outstanding: wait for `media_ack == media_seq` before the next; `media_data` returns "taken" only once its chunk is acknowledged, so the HTTP body is read no faster than the host takes it); `media_disk_present` uses the last STATUS answer; `host_time` → `fuji_http_set_time` while Riptide's clock is unset.
  The responder's `allow_local` stays 0 except in the test build (`-DFUJI_ALLOW_LOCAL`).

- [ ] **Step 1: Add the struct to both `lisacard.h` copies; build A's kernel and R's card (`host` and `arm`) to prove the asserts hold.**
- [ ] **Step 2: Write `fujiterm.py` and `fuji_run.sh`.** Assertions: a FujiBus N: OPEN of `http://peer/hello` sent as bytes in `to_card` is answered with ACK, then READ returns "hello\n" through `to_lisa`, never more than `to_lisa_room` bytes a turn (set it to 3 in one run); a MOUNT of `https://peer/disk.dc42` produces BEGIN(819284, name), DATA chunks of ≤ 2048 bytes totalling 819,284, END(1), each sent only after the previous `media_ack`; with `media_result` FUJI_MERR_INSERT at END, a following STATUS reports that error; with `host_flags` 0 nothing is read from `to_card` and nothing written.
- [ ] **Step 3: Run** → fails.
- [ ] **Step 4: Implement `fuji_card.c` and the call in `ltcp_main`.**
- [ ] **Step 5: Run** `make -f Makefile.lisa check` → all pass; `make -f Makefile.lisa arm AURORA68=/work/Aurora68` builds `lisa-net.a68` (note its size in the commit message).
- [ ] **Step 6: Commit (R and A separately):** R: `"Lisa card: a FujiNet on Serial B through the host's block (lisacard.h: struct lisacard_serial)"`; A: `"lisacard.h: struct lisacard_serial, Serial B and M: in the host's block (copy of Riptide's)"`

### Task 4: Serial B and `M:` in the board (kernel and `lisarun` alike)

**Files (A):**
- Modify: `emu68/src/lisa/lisa_board.h`, `emu68/src/lisa/lisa_board.c`
- Create: `tools/lisa/serialtest.c` (built by `tools/lisa/build.sh` like `cardtest.c`), with a fake card program that echoes and scripts media ops through the service block (follow `cardtest.c`'s way of standing in for the card)

**Interfaces:**
- Produces (`lisa_board.h`, fields of `struct LisaMachine`): `uint16_t serialb_fujinet;` (host sets 1 to offer it), `uint8_t *media_mem; uint32_t media_max;` (host-provided buffer, at least 1,048,576 bytes), `uint32_t (*unix_time)(struct LisaMachine *m);` (0 if unknown); counters `serialb_in, serialb_out, serialb_dropped, media_mounts`.
- Produces: `void lisaSerialTick(struct LisaMachine *m, uint64_t micros);` called by the host as often as it calls `lisaCardIdle` (or more): moves bytes from the host's to-Lisa ring into `lisaSccReceive(&m->scc, LISA_SCC_B, b)` at one byte per 1042 µs, never when the FIFO is full.
- Behaviour: when `serialb_fujinet` is 1, the board sets `scc.transmit` for channel B to put bytes in a to-card ring (4096 bytes; overflow counted in `serialb_dropped`); the first byte starts the host's card if it is not running (as the LisaTCP call does) and asks for a turn at once (`service_more`); before each service turn the board fills `struct lisacard_serial` (magic, `LISACARD_SB_H_ON`, `to_card`, `to_lisa_room` = free space in an 8192-byte to-Lisa ring capped at 512, `host_time`), after the turn takes `to_lisa` into the ring and serves one media op: BEGIN (reject with `FUJI_MERR_SIZE`-equivalent if `total > media_max`), DATA (append), END (`ok` 1: `lisaSonyImage` must accept it, then `lisaSonyInsert` if no diskette is in, else `FUJI_MERR_INSERT`; `ok` 0 or failure: discard), EJECT (`lisaSonyEject`), STATUS (1/0); then `media_ack = media_seq`. While bytes wait either way, `service_more` stays set so turns come at once. If a tool takes the card (Lagoon), the rings are emptied and Serial B bytes are dropped until the host's card runs again.

- [ ] **Step 1: Write `serialtest.c`.** Assertions: with `serialb_fujinet` 0, bytes written to channel B leave no trace (`serialb_in` 0) and the SCC behaves as today; with 1 and no card program, bytes are counted in `serialb_dropped` and nothing hangs (card absent); an echo card returns "ABC" and the Lisa side receives 'A','B','C' no faster than one per 1042 µs of `lisaSerialTick` time and never a FIFO overrun; a 4 KB reply arrives complete and in order (4 KB reply); scripted BEGIN/DATA×N/END(1) of a valid 400 KB DC42 inserts it (Sony reports a diskette); END(1) of 400 KB of zeros is refused and the drive stays empty (bad image at END); BEGIN with `total` > `media_max` is refused; MOUNT path with a diskette already in gives `FUJI_MERR_INSERT`.
- [ ] **Step 2: Run** `tools/lisa/build.sh && build/lisa/serialtest` → fails.
- [ ] **Step 3: Implement in `lisa_board.c`.**
- [ ] **Step 4: Run** → passes; `tools/lisa/build.sh` builds every existing test program with `-Werror`, and `cardtest`, `desktest` still pass.
- [ ] **Step 5: Commit (A):** `"Lisa: Serial B to the host's card, a FujiNet's bytes paced at 9600 baud, and M: images into the Sony drive"`

### Task 5: Hosts: `lisarun` and the Pi kernel

**Files (A):**
- Modify: `tools/lisa/lisarun.c` (`--fujinet` sets `serialb_fujinet` with `--card`; allocates `media_mem` 1 MB; `unix_time` from `time(NULL)`; calls `lisaSerialTick` where it calls `lisaCardIdle`; `--serial-b` and `--fujinet` are exclusive, with an error message)
- Modify: `emu68/src/psmac/psmac_lisa.c` (parse `lisa.serialb=fujinet|off`, default fujinet when `lisa-net.a68` is present and `lisa.native` is not off; allocate the 1 MB `media_mem` the way the floppy images are allocated; `unix_time` from the kernel's network time; `lisaSerialTick` beside `lisaCardIdle`; log line `[LISA] Serial B: FujiNet (lisa-net.a68)` or `[LISA] Serial B: off`)

- [ ] **Step 1: End-to-end test script** `tools/lisa/fujinet-check.sh`: builds R's `riptide-lisacard` (path from `RIPTIDE=`), runs `lisarun --card ... --net ... --fujinet` on the 1024x768 ProFile from `~/Documents/aurora68-work/lisa-home/out` with a `--script` that opens LisaFuji from the Disk window and presses `A` (tests 1 to 3), saves the screen, and a second run that opens Lisa Store and waits for the catalog. Assertions (from the saved screens via `lisaocr`-style text match or a reference crop): LisaFuji shows its three test results as passed; Lisa Store's list is not empty and its status line is not "Looking for the FujiNet...". The network for `--net` is the test network `tests/lisa/run.sh` uses in R, with outside access for the live feed; if outside access is impossible in the container, the script serves a copy of the feed from `https_peer.py` and sets `FUJI_ALLOW_LOCAL`.
- [ ] **Step 2: Run** → fails before the host changes.
- [ ] **Step 3: Implement the `lisarun` and `psmac_lisa.c` changes; build the kernel.**
- [ ] **Step 4: Run** the check → passes; kernel builds with no new warnings.
- [ ] **Step 5: Commit (A):** `"Lisa: lisa.serialb and lisarun --fujinet: the FujiNet on the Pi and on the PC"`

### Task 6: On the Pi, and the records

**Files:**
- Modify (A): `docs/28-lisa.md` (a new dated section after 56: what, how, tests, what was tried where, as upstream writes them), `release/lisa/READ-ME-FIRST.txt` (Options: `lisa.serialb=`; a "FujiNet" paragraph: put `lisa-net.a68` on the card, Lisa Store and LisaFuji work, mounts are in memory only, Lagoon stops the FujiNet until restart, SLIP users set `lisa.serialb=off`)
- Modify (R): `docs/LISA.md` (the FujiNet, the struct, BearSSL and anchors, the tests)

- [ ] **Step 1: Card for the Pi:** copy the new `kernel8.img` (gunzipped) and `lisa-net.a68` onto Mike's SD card (`/Volumes/PI3`), back up the old pair first to `~/Documents/aurora68-work/card-backup-<time>/`; `cmdline.txt` drops `wifi=off` and gains `wifi.ssid=... wifi.psk=... wifi.country=US` (Mike supplies the WiFi details; never committed).
- [ ] **Step 2: Mike's check on the Pi 3:** boot log line `[LISA] Serial B: FujiNet`; LisaFuji tests 1 to 3 pass; Lisa Store browses, mounts one app's disk, the app is dragged to the ProFile and opens; Aurora68 Network still pings; startup time and a window drag feel as before (Serial B idle).
- [ ] **Step 3: Write the documents** from what Steps 1 to 2 and the tests showed (record failures as upstream does).
- [ ] **Step 4: Commit (A and R):** `"Lisa: the FujiNet on Serial B, its record (section 57) and the read-me"` / `"Lisa card: docs/LISA.md, the FujiNet"`
- [ ] **Step 5: Push both branches to Mike's forks (`origin`) only when Mike asks; pull requests to farsonic come after his review.**
