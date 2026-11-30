# Build Your First QNX Resource Manager: A Temperature Sensor in ~200 Lines of C

> A hands-on codelab for QNX 8.0. You will build `sensord`, a resource
> manager that exposes a simulated temperature sensor as an ordinary POSIX
> device (`/dev/sensor0`), run it in QEMU, and read it with plain
> `open()` / `read()` — no QNX API needed on the client side.
>
> **Time:** ~45 minutes. **Level:** you know C and the command line.
> **What you learn:** resource managers, the dispatch loop, message
> passing, pulses and timers — the defining technologies of QNX.

---

## 0. What is a resource manager, and why does it matter?

In QNX, *everything* is a resource manager. The filesystem, the network
stack, device drivers — they are all ordinary processes that register a
pathname (like `/dev/sensor0`) and answer POSIX messages (`open`,
`read`, `write`) sent to that pathname. A client just calls `open()` and
`read()`; the kernel routes the messages; the server replies. The client
never knows it is talking to a process instead of a file.

That is the whole architecture in one sentence, and this codelab makes you
build one.

**What we build:** `sensord`, a server that simulates a temperature
sensor (24.5 °C base, slow sine drift, a little noise), updates it every
100 ms, and logs one reading per second to `/data/sensor.log`. Plus
`sensorctl`, a tiny client that reads it.

---

## 1. Prerequisites

- **QNX SDP 8.0** installed on a Linux host (Ubuntu 22.04/24.04). The
  free non-commercial license comes from [qnx.com/getqnx](https://www.qnx.com/getqnx)
  (create a myQNX account, accept and **deploy** the license in the
  License Manager, then install with the QNX Software Center).
- **QEMU** (`sudo apt-get install -y qemu-system-x86`, version 8.2.2
  works). No KVM is needed — software emulation (TCG) is fine for this
  demo. No bridged networking is needed either — QEMU user networking
  (slirp) is enough.
- An SSH keypair (`~/.ssh/id_ed25519`); the image builder embeds your
  public key so you can SSH into the guest as root.

Check your setup:

```bash
source ~/qnx800/sdp800/qnxsdp-env.sh
qcc -Vgcc_ntox86_64 --version   # cross-compiler answers
qemu-system-x86_64 --version    # QEMU 8.2.2
```

---

## 2. Build a bootable QNX image

`mkqnximage` builds a minimal QNX 8.0 image for QEMU. The
`--ssh-ident` flag puts your public key in the guest root's
`authorized_keys`, so SSH works with no password.

```bash
source ~/qnx800/sdp800/qnxsdp-env.sh
mkdir -p ~/qnx-lab && cd ~/qnx-lab
~/qnx800/sdp800/host/common/bin/mkqnximage --noprompt --clean --ram=512M \
    --ssh-ident=$HOME/.ssh/id_ed25519.pub
# output: output/disk-qemu.vmdk  output/ifs.bin
```

Notes:

- `--ram=512M`: the default 1 GB guest is too big for a small host VM.
  512 MB boots fine.
- The license file lives in two places: the Software Center CLI reads
  `/root/.qnx/license/`, while `mkqnximage` reads `$HOME/.qnx/license/`.
  If the build complains about a license, copy it across:
  `mkdir -p ~/.qnx/license && cp /root/.qnx/license/licenses ~/.qnx/license/licenses`.

---

## 3. Boot it in QEMU and connect

```bash
cd ~/qnx-lab
setsid qemu-system-x86_64 -smp 2 --cpu max -m 512M \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp::2222-:22 \
  -device virtio-net-pci,netdev=net0,mac=52:54:00:95:4c:d0 \
  -pidfile output/qemu.pid -nographic -kernel output/ifs.bin \
  -serial unix:output/ser.sock,server,nowait \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -vga none >/dev/null 2>&1 < /dev/null &
```

Boot takes ~2–3 minutes under software emulation; the first ~100 seconds
are silent. The serial console is on the Unix socket — connect with a
**persistent** session (output only reaches a client that is already
connected when it is printed, so one-shot probes show nothing):

```bash
socat - UNIX-CONNECT:output/ser.sock
```

You get a root shell with no login prompt. Check the guest network:

```
# ifconfig vtnet0 | grep inet
        inet 10.0.2.15 netmask 0xffffff00 broadcast 10.0.2.255
```

The guest got its address from QEMU's built-in DHCP. The host is
reachable from the guest at `10.0.2.2`, and the guest's SSH port is
forwarded to host port `2222`.

---

## 4. SSH works — except the stock sshd doesn't

Try the stock sshd first, and watch it fail. This is the first real
QNX lesson of the lab: **the default sshd segfaults at startup**
(exit 139) because loading the RSA host key crashes it. The fix is an
ed25519-only config, run in foreground mode (`-D` — the fully
daemonized mode accepts TCP connections but resets them before the
banner).

Create `/data/sshd.conf` in the guest:

```
Port 22
HostKey /data/var/ssh/ssh_host_ed25519_key
PidFile /tmp/sshd.pid
StrictModes no
UsePAM no
PasswordAuthentication no
PermitRootLogin yes
PermitUserEnvironment yes
Subsystem sftp /system/bin/sftp-server
SshdSessionPath /system/bin/sshd-session
SshdAuthPath /system/bin/sshd-auth
```

Two details matter here:

- `SshdSessionPath` / `SshdAuthPath` point at `/system/bin/`, not the
  default `/usr/libexec/` — that directory does not exist in the minimal
  image and cannot be created (the root filesystem is read-only).
- `/data/var/empty` must exist: `mkdir -p /data/var/empty`.

Then start it (from the serial console):

```
# /system/bin/sshd -D -e -f /data/sshd.conf >/tmp/sshdD.log 2>&1 &
```

From the host:

```bash
ssh -i ~/.ssh/id_ed25519 -o StrictHostKeyChecking=no \
    -o UserKnownHostsFile=/dev/null -p 2222 root@127.0.0.1
```

You are in. `scp` works too (the `sftp` subsystem is enabled above),
which is how we will deploy the app.

> **Why this matters for the hackathon:** this sshd fix is not in any
> tutorial — it was found by reading the crash, testing the RSA key with
> `ssh-keygen -y` (the key itself is fine; only sshd's load path faults),
> and bisecting the config. Real embedded work looks like this.

---

## 5. The server: `sensord.c`

Create `sensord.c`. The full file is ~200 lines; here it is in five
pieces, each explained.

### 5.1 Setup: dispatch channel, function tables, pathname

```c
#include <sys/iofunc.h>   /* MUST come before <sys/dispatch.h> — see §7 */
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>

dispatch_t *dpp = dispatch_create();

resmgr_attr_t resmgr_attr;
memset(&resmgr_attr, 0, sizeof resmgr_attr);
resmgr_attr.nparts_max = 1;
resmgr_attr.msg_max_size = 2048;

resmgr_connect_funcs_t connect_funcs;
resmgr_io_funcs_t io_funcs;
iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                 _RESMGR_IO_NFUNCS, &io_funcs);
io_funcs.read = io_read;          /* our read handler, §5.3 */

iofunc_attr_t attr;
iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

resmgr_attach(dpp, &resmgr_attr, "/dev/sensor0", _FTYPE_ANY, 0,
              &connect_funcs, &io_funcs, &attr);
```

Three ideas in these 20 lines:

- `dispatch_create()` opens the channel every client message arrives on.
- `iofunc_func_init()` fills both function tables with defaults; we
  override exactly one entry, `read`. Everything else (open, close,
  lseek, stat) behaves like a normal character device for free.
- `resmgr_attach()` registers the pathname. From this moment, any
  `open("/dev/sensor0", ...)` anywhere in the system is routed to us.

### 5.2 The sensor: a 100 ms timer pulse

```c
#define PULSE_CODE (_PULSE_CODE_MINAVAIL + 1)

pulse_attach(dpp, 0, PULSE_CODE, pulse_handler, NULL);

int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
struct sigevent ev;
SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_CODE, 0);
timer_t timerid;
timer_create(CLOCK_MONOTONIC, &ev, &timerid);
struct itimerspec ts = { {0, 100*1000000L}, {0, 100*1000000L} };
timer_settime(timerid, 0, &ts, NULL);
```

The timer fires a pulse into our own dispatch channel every 100 ms.
The pulse handler just recomputes the reading and, once a second,
appends a line to the log:

```c
static int pulse_handler(message_context_t *ctp, int code,
                         unsigned flags, void *handle)
{
    static int count = 0;
    g_temp_c = sample_temperature();   /* 24.5 + 3*sin(t/60s) + noise */
    if (++count % 10 == 0)
        log_reading();                 /* "2026-11-30 13:27:16  24.81 C" */
    return 0;
}
```

Because the pulse handler and the read handler run in the same dispatch
thread, one after the other, no locking is needed — a classic QNX
single-threaded server.

### 5.3 The read handler: the heart of the lab

```c
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    char buf[32];
    int len = snprintf(buf, sizeof buf, "%.2f C\n", g_temp_c);

    int nonblock;
    int status = iofunc_read_verify(ctp, msg, ocb, &nonblock);
    if (status != EOK)
        return status;

    if (ocb->offset >= len) {          /* EOF: client read the whole line */
        MsgReply(ctp->rcvid, 0, NULL, 0);
        return _RESMGR_NOREPLY;
    }
    int nbytes = msg->i.nbytes;
    if (nbytes > len - (int)ocb->offset)
        nbytes = len - (int)ocb->offset;
    MsgReply(ctp->rcvid, nbytes, buf + ocb->offset, nbytes);
    ocb->offset += nbytes;
    return _RESMGR_NOREPLY;
}
```

Read it slowly — there are three things to notice:

1. `iofunc_read_verify()` goes first (the header says: *"Should be at
   start of read handler function"*). It rejects reads on a descriptor
   opened write-only.
2. `ocb->offset` tracks how much of the line this client already
   consumed. A second `read()` on the same descriptor gets EOF (status
   0), so `cat` terminates instead of looping forever. A new `open()`
   gets a fresh OCB with offset 0.
3. **`MsgReply`'s status is the byte count, not `EOK`.** This is the
   lab's big gotcha (§7) — pass `EOK` (0) and every `read()` returns
   0 bytes, even though the data was copied.

### 5.4 The dispatch loop: five lines that run forever

```c
dispatch_context_t *ctp = dispatch_context_alloc(dpp);
for (;;) {
    ctp = dispatch_block(ctp);
    dispatch_handler(ctp);
}
```

`dispatch_block()` waits for the next message (a client `read`, a timer
pulse, anything). `dispatch_handler()` routes it to the right function
(`io_read`, `pulse_handler`, …) and replies if the handler asks it to.
That is the entire server runtime.

---

## 6. The client: `sensorctl.c` (plain POSIX, zero QNX API)

```c
int fd = open("/dev/sensor0", O_RDONLY);
char buf[32];
lseek(fd, 0, SEEK_SET);              /* rewind: previous read hit EOF */
ssize_t n = read(fd, buf, sizeof buf - 1);
buf[n] = '\0';
printf("sensor: %s", buf);
```

That is the whole point of a resource manager: the client cannot tell
it is talking to a process. The full client adds `--watch [n]` (a
reading every 500 ms) and `--log` (dump `/data/sensor.log`).

Build both, deploy, run:

```bash
source ~/qnx800/sdp800/qnxsdp-env.sh
qcc -Vgcc_ntox86_64 -o sensord sensord.c -lm
qcc -Vgcc_ntox86_64 -o sensorctl sensorctl.c
scp -P 2222 sensord sensorctl root@127.0.0.1:/data/
ssh -p 2222 root@127.0.0.1
```

In the guest:

```
# /data/sensord >/tmp/sensord.log 2>&1 &
# cat /dev/sensor0
25.01 C
# /data/sensorctl --watch 4
sensor: 25.00 C
sensor: 24.98 C
sensor: 25.59 C
sensor: 25.31 C
# /data/sensorctl --log
2026-11-30 13:27:16  24.81 C
2026-11-30 13:27:17  25.01 C
2026-11-30 13:27:18  25.60 C
2026-11-30 13:27:19  25.81 C
2026-11-30 13:27:20  25.81 C
```

The readings move: a slow sine drift plus noise, sampled every 100 ms.
`cat` works, the client works, the log grows once a second. You have a
resource manager.

---

## 7. Three gotchas (and how to spot them)

### 7.1 `MsgReply`'s status is the byte count

```c
MsgReply(ctp->rcvid, nbytes, buf, nbytes);   /* right */
MsgReply(ctp->rcvid, EOK,    buf, nbytes);   /* WRONG: read() returns 0 */
```

`read()` returns the status value of the reply, not the number of data
bytes copied. `EOK` is 0, so the client sees an empty read and `cat`
prints nothing. The data *was* copied — the return value lied about it.
The QNX docs' sample (`io_read1.c`, "Hello, world!") passes `nbytes`
as the status; the EOF case passes `0`. If your reads return 0 bytes
while your handler clearly ran, check this first.

### 7.2 Include `<sys/iofunc.h>` before `<sys/dispatch.h>`

`RESMGR_OCB_T` defaults to `void *` in `<sys/resmgr.h>` — and
`dispatch.h` pulls `resmgr.h` in. `iofunc.h` defines it as
`struct _iofunc_ocb` (which carries the `.offset` field your read
handler needs). Include `iofunc.h` first, or `ocb->offset` will not
compile. The symptom is a confusing `request for member 'offset' in
something not a structure or union`.

### 7.3 The serial console only talks to a connected client

Boot output and the shell prompt are delivered to whoever is connected
to the serial socket *when they are printed*. A short `timeout 10 socat`
probe returns empty on a perfectly healthy guest. Keep one persistent
`socat` session open for the whole lab.

---

## 8. Where to go from here

- **Make the sensor real:** replace `sample_temperature()` with a real
  data source — read a file, a serial port, or another resource
  manager's device.
- **Add a `write` handler:** let clients set the base temperature with
  `echo 30 > /dev/sensor0` (hint: `io_funcs.write`, `io_write_t`,
  `MsgReply(ctp->rcvid, nbytes_written, NULL, 0)` — the status rule
  from §7.1 applies to writes too).
- **Add a second device:** attach `/dev/sensor1` from the same process
  with a different `iofunc_attr_t` and a per-device handle.
- **Multi-threaded dispatch:** `dispatch_create_channel()` + one thread
  per CPU for a server that must not block on a slow client — and the
  locking that comes with it (the pulse/read race you avoided in §5.2
  comes back).

---

## Appendix: files

| File | What it is |
|---|---|
| `app/sensord.c` | The resource manager (~200 lines) |
| `app/sensorctl.c` | The POSIX client (~90 lines) |
| `app/Makefile` | `qcc` build (see repo) |

Full source, build instructions and the demo video are in the project
repository. License: MIT.

*Tested on QNX SDP 8.0, QEMU 8.2.2 (TCG, 512 MB guest), 30 Nov 2026.*
