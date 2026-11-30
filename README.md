# sensord — Your First QNX Resource Manager

A temperature sensor as an ordinary POSIX device (`/dev/sensor0`) on
**QNX 8.0**, built as a resource manager in ~200 lines of C. Read it
with plain `cat` — no QNX API needed on the client side.

Built for the **BlackBerry QNX Global Hackathon 2026** (Best
Codelab/Tutorial + Best Use of QNX-specific Technologies).

## What it does

`sensord` simulates a temperature sensor (24.5 °C base, slow sine drift,
a little noise), samples it every 100 ms, and exposes it as a character
device:

```
$ cat /dev/sensor0
25.01 C
$ sensorctl --watch 4
sensor: 25.00 C
sensor: 24.98 C
sensor: 25.59 C
sensor: 25.31 C
```

One reading per second is also appended to `/data/sensor.log`:

```
2026-11-30 13:27:16  24.81 C
2026-11-30 13:27:17  25.01 C
2026-11-30 13:27:18  25.60 C
```

## How it works

In QNX, *everything* is a resource manager: a process that registers a
pathname and answers POSIX messages (`open`, `read`, `write`) sent to
it. `sensord` registers `/dev/sensor0`, and the kernel routes client
`read()` calls to its `io_read` handler. A 100 ms timer pulse drives the
sampling; the pulse handler and the read handler run in the same
single-threaded dispatch loop, so no locking is needed.

The full walkthrough — concepts, image build, QEMU boot, the sshd fix,
and the code explained line by line — is in
[`codelab/codelab.md`](codelab/codelab.md).

## Build & run

```bash
source ~/qnx800/sdp800/qnxsdp-env.sh
cd app && make            # qcc cross-compiler, x86_64
```

Boot a QNX 8.0 image in QEMU (see the codelab, §2–§4), copy the
binaries in, and run:

```
# /data/sensord >/tmp/sensord.log 2>&1 &
# cat /dev/sensor0
```

The final image in this project auto-starts `sshd` (ed25519-only — the
stock RSA host key segfaults `sshd` on load) and `sensord` on boot; see
`bootproof/` in the companion notes for the `mkqnximage` snippets.

## Files

| Path | What it is |
|---|---|
| `app/sensord.c` | The resource manager (~200 lines) |
| `app/sensorctl.c` | The POSIX client (`--watch`, `--log`) |
| `app/Makefile` | `qcc` build |
| `codelab/codelab.md` | Step-by-step tutorial (~45 min) |

## Gotchas worth knowing

- **`MsgReply`'s status is the byte count.** Pass `EOK` (0) and every
  `read()` returns 0 bytes even though the data was copied
  (`MsgReply(ctp->rcvid, nbytes, buf, nbytes)` — QNX docs sample
  `io_read1.c`).
- **Include `<sys/iofunc.h>` before `<sys/dispatch.h>`**, or
  `RESMGR_OCB_T` defaults to `void *` and `ocb->offset` won't compile.
- **The serial console only talks to a connected client** — keep one
  persistent `socat` session open; one-shot probes show nothing.

## License

MIT. See [LICENSE](LICENSE).
