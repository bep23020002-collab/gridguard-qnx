# Codelab: turn a sensor into a device file with your first QNX 8.0 resource manager

**Time:** about 60 minutes · **Level:** you know C, you have never written a QNX driver
**You will build:** `/dev/sensor`, a device that any program can `cat`, fed by a
sampling thread, running on a free QNX 8.0 virtual machine. No hardware needed.

On Linux, publishing a device file usually means a kernel module. On QNX a
driver is an ordinary process: it tells the process manager "I own
`/dev/sensor`", and the kernel routes every `open/read/write` on that path to
it as a **message**. A driver that crashes never takes the kernel down with
it. That user-space driver is called a *resource manager*.

> Environment used to write and test this codelab: QNX SDP 8.0 (Build 141) on
> Windows, `qcc` 12.2.0 (`gcc_ntox86_64`), QNX 8.0.0 x86_64 guest on
> VirtualBox. Linux hosts work the same way. macOS is not a supported SDP 8.0
> host.

---

## 1. Get QNX 8.0 for free (15–30 min, mostly downloading)

1. Create a myQNX account and request the free non-commercial license at
   <https://qnx.software/en/developers/get-started/qnx-everywhere>.
2. Install **QNX Software Center** (Windows or Linux 64-bit), sign in, and
   check that the license appears on the *Licenses* page.
3. *Add Installation* → **QNX Software Development Platform 8.0**. On Windows
   it lands in `C:\qnx800`.
4. Install **VirtualBox**.

> **On Windows?** Read [Windows host notes](#windows-host-notes) below
> before you install. Six things there cost us hours each.

## 2. Build and boot a QNX 8.0 VM (5 min)

In a Windows command prompt:

```bat
C:\qnx800\qnxsdp-env.bat
mkdir C:\qnxvm && cd C:\qnxvm
mkqnximage --type=vbox --arch=x86_64 --build --run
```

`mkqnximage` builds a complete QNX system image and a VirtualBox VM, then
starts it. The VM gets an address on VirtualBox's host-only network
(`192.168.56.x`), and the number can change between boots, so ask for it.
Run this from the same folder:

```bat
mkqnximage --getip
```

Below, replace `<qnx-ip>` with that address. Check that you can reach the VM:

```bat
ssh -c aes128-ctr -o MACs=hmac-sha2-256 root@<qnx-ip> uname -a
```

You should see `QNX ... 8.0.0 ... x86_64`. (The `-c`/`-o` options work around
an incompatibility between Windows' built-in OpenSSH and the QNX sshd; on
Linux a plain `ssh root@<qnx-ip>` is enough.)

## Windows host notes

Everything in this codelab was done on a Windows PC. These are the problems
we actually hit, and what fixed each one.

1. **Spaces in your user name.** The SDP tools do not like paths with
   spaces. Install the SDP in `C:\qnx800`, not under your profile folder.
   QNX Software Center also keeps a workspace under your profile by
   default, so start it with `-data <folder without spaces>` (for example,
   add `-data C:\qnxsc` to its shortcut).

2. **VirtualBox running on Hyper-V ("NEM" mode).** If Hyper-V, WSL2,
   *Virtual Machine Platform*, Memory integrity or VBS is active, VirtualBox
   quietly runs on top of Hyper-V. Its status bar then shows a green turtle
   icon. QNX still boots, but timers are unreliable and the VM can freeze
   under full CPU load. To fix it:
   - Windows Security → Device security → Core isolation: turn **Memory
     integrity** off.
   - Check that `msinfo32` shows *Virtualization-based security: Not
     enabled*.
   - In an administrator prompt run `bcdedit /set hypervisorlaunchtype off`,
     then reboot.

   Afterwards the turtle is gone and VirtualBox uses AMD-V/VT-x directly.

3. **Saved VM state fails to load after switching modes.** If you switch
   between NEM and AMD-V/VT-x while the VM was saved, starting it fails with
   `VERR_SSM_LOADED_TOO_MUCH`. Throw the saved state away (the VM simply
   cold-boots):
   ```bat
   VBoxManage discardstate <vm-name>
   ```

4. **CRLF line endings.** Git on Windows (`core.autocrlf`) turns `\n` into
   `\r\n`, and QNX's `sh` then fails with `\r: command not found`. Pin
   scripts and image snippets to LF in `.gitattributes`:
   ```
   *.sh     text eol=lf
   *.py     text eol=lf
   *.custom text eol=lf
   ```

5. **`Corrupted MAC on input` from ssh/scp.** Windows' built-in OpenSSH and
   the QNX sshd do not agree on the default cipher and MAC. Add
   `-c aes128-ctr -o MACs=hmac-sha2-256` to every `ssh` and `scp`.

6. **New IP (and host key) after every boot.** The VM gets its address by
   DHCP, so it can change. Run `mkqnximage --getip` again, and when you
   rebuild the image, refresh the host key:
   ```bat
   ssh-keygen -R <qnx-ip>
   ssh-keyscan <qnx-ip> >> %USERPROFILE%\.ssh\known_hosts
   ```

## 3. The smallest useful resource manager

Create `sensor.c` on your host. Read it once top to bottom first. The comments
mark the four QNX-specific ideas.

```c
/* sensor.c - expose a sampled value as /dev/sensor on QNX 8.0 */

/* (1) Tell the resmgr headers what our "open control block" type is.
 *     In QNX 8.0 RESMGR_OCB_T defaults to void, so without these two lines
 *     you cannot touch ocb->offset in a handler. Must come BEFORE includes. */
struct _iofunc_ocb;
#define RESMGR_OCB_T struct _iofunc_ocb

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static double          latest;      /* the "sensor" value           */
static unsigned long   samples;

/* ---- the sampling thread: replace the sine wave with your I2C/SPI read */
static void *sampler(void *arg)
{
    (void)arg;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double t = (now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) / 1e9;

        pthread_mutex_lock(&lock);
        latest = 25.0 + 3.0 * sin(t);       /* e.g. a temperature in C */
        samples++;
        pthread_mutex_unlock(&lock);

        usleep(10000);                      /* 100 Hz */
    }
    return NULL;
}

/* ---- (2) the read handler: called when ANY process read()s /dev/sensor */
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    char buf[128];
    pthread_mutex_lock(&lock);
    int len = snprintf(buf, sizeof buf, "value=%.3f samples=%lu\n",
                       latest, samples);
    pthread_mutex_unlock(&lock);

    /* Use the file offset so `cat` sees end-of-file after one line. */
    size_t off = (size_t)ocb->offset, n = 0;
    if (off < (size_t)len) {
        n = (size_t)len - off;
        if (n > msg->i.nbytes)
            n = msg->i.nbytes;
    }
    ocb->offset += n;

    /* (3) Reply directly. buf lives on our stack, so we must not return an
     *     IOV pointing at it: MsgReply copies the bytes into the client now. */
    MsgReply(ctp->rcvid, (long)n, buf + off, n);
    return _RESMGR_NOREPLY;
}

int main(void)
{
    static resmgr_connect_funcs_t cfuncs;
    static resmgr_io_funcs_t      iofuncs;
    static iofunc_attr_t          attr;

    /* (4) Register the path. From now on the process manager forwards
     *     every open("/dev/sensor") to this process. Needs root. */
    dispatch_t *dpp = dispatch_create();
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cfuncs,
                     _RESMGR_IO_NFUNCS, &iofuncs);
    iofuncs.read = io_read;                 /* everything else: defaults */
    iofunc_attr_init(&attr, S_IFCHR | 0444, NULL, NULL);

    if (resmgr_attach(dpp, NULL, "/dev/sensor", _FTYPE_ANY, 0,
                      &cfuncs, &iofuncs, &attr) == -1) {
        perror("resmgr_attach (are you root?)");
        return EXIT_FAILURE;
    }

    pthread_t t;
    pthread_create(&t, NULL, sampler, NULL);

    printf("/dev/sensor ready\n");
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {                              /* the message loop */
        ctp = dispatch_block(ctp);          /* wait for a client message */
        dispatch_handler(ctp);              /* call io_read & friends    */
    }
}
```

What just happened:

| Idea | What it does |
|---|---|
| `resmgr_attach()` | Claims a path in the QNX **pathname space** |
| `iofunc_func_init()` | Fills in POSIX-correct defaults for every operation (`stat`, `close`, permissions...) so you only write the ones you care about |
| `dispatch_block()` / `dispatch_handler()` | Receive a **message** from a client and call your handler. Your `read()` in another process is literally a `MsgSend()` to this loop |
| `MsgReply()` | Unblocks the client and copies the data into its buffer in one kernel call |

## 4. Build, copy, run (5 min)

On the host:

```bat
C:\qnx800\qnxsdp-env.bat
qcc -Vgcc_ntox86_64 -Wall -O2 -o sensor sensor.c -lm
scp -c aes128-ctr -o MACs=hmac-sha2-256 sensor root@<qnx-ip>:/tmp/
```

It should compile with no warnings. Then on the target
(`ssh -c aes128-ctr -o MACs=hmac-sha2-256 root@<qnx-ip>`), output from our
test run:

```sh
# /tmp/sensor &
# ls -l /dev/sensor
cr--r--r--  1 root root 0,   1 2026-12-10 09:02 /dev/sensor
# cat /dev/sensor
value=27.541 samples=75
# cat /dev/sensor                # about one second later
value=27.680 samples=157
```

The `c` at the start of the permissions means a character device, the same
as a "real" kernel driver would show. The sample counter keeps rising
because the sampler thread runs whether or not anyone is reading.

Any language works, because it is just a file:

```sh
while true; do cat /dev/sensor; sleep 1; done
```

## 5. Look inside: it really is message passing

```sh
# pidin -p sensor
     pid tid name        prio STATE      Blocked
  540696   1 tmp/sensor   10r RECEIVE    1
  540696   2 tmp/sensor   10r NANOSLEEP
```

Thread 1 is the dispatch loop, sitting in `RECEIVE` on channel 1 and
waiting for a client message. Thread 2 is the sampler, asleep in `usleep()`.
When you `cat /dev/sensor`, thread 1 briefly runs `io_read`, replies, and
goes back to `RECEIVE`. Try `pidin -p sensor fds` while a client holds the
device open to see who is connected. The kernel has no idea
that "sensor" is special. It is one process passing messages to another.

## 6. Make it real-time (optional, 10 min)

`usleep()` gives you a "roughly 100 Hz" loop. For a periodic task with a
deadline, let the kernel wake you with a timer **pulse**, at a fixed priority:

```c
int chid = ChannelCreate(0);
int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
struct sigevent ev;
SIGEV_PULSE_INIT(&ev, coid, 50 /* priority */, _PULSE_CODE_MINAVAIL, 0);

timer_t tid;
timer_create(CLOCK_MONOTONIC, &ev, &tid);
struct itimerspec its = { {0, 1000000}, {0, 1000000} };   /* 1 ms */
timer_settime(tid, 0, &its, NULL);

for (;;) {
    struct _pulse p;
    MsgReceivePulse(chid, &p, sizeof p, NULL);   /* woken every 1 ms */
    /* sample + react here */
}
```

Start the thread with `SCHED_FIFO` (see `pthread_attr_setschedpolicy`) and
it will preempt every ordinary process on the system the moment the pulse
arrives. The companion project, **GridGuard**
(<https://github.com/bep23020002-collab/gridguard-qnx>), builds a 1 kHz
power-protection driver this way. It also pushes alarms to clients with
`MsgDeliverEvent()` and measures the latency.

## 7. Troubleshooting (things that actually bit us)

| Symptom | Cause / fix |
|---|---|
| `error: 'void' ... has no member named 'offset'` | Add `struct _iofunc_ocb; #define RESMGR_OCB_T struct _iofunc_ocb` **before** the includes (step 3) |
| Warning when printing `ctp->rcvid` with `%d` | In 8.0 a receive ID is `rcvid_t` (a `long`). Use `%ld` and store it as `rcvid_t` |
| `resmgr_attach: Operation not permitted` | Run as root, or grant the `PROCMGR_AID_PATHSPACE` ability |
| `sh: demo.sh: not found` / `\r: command not found` on the target | The script was checked out on Windows with CRLF line endings. Add `*.sh text eol=lf` to `.gitattributes` and re-clone |
| VM freezes under load, timing numbers jump to milliseconds | VirtualBox is running on top of Hyper-V (NEM mode). See [Windows host notes](#windows-host-notes), item 2 |
| A 1 ms periodic timer is usually on time but occasionally tens of ms late | Expected inside a VM: the hypervisor sometimes stalls the whole guest. Measure latencies *inside* the guest with `ClockCycles()`, and use real hardware for final timing numbers |
| `Corrupted MAC on input` when using `ssh`/`scp` from Windows | Windows' built-in OpenSSH and the QNX sshd disagree on the default cipher/MAC. Add `-c aes128-ctr -o MACs=hmac-sha2-256` |
| `ssh: connect to host 192.168.56.101 ... timed out` after a reboot | The VM got a different host-only address. Run `mkqnximage --getip` in the VM folder |
| `VERR_SSM_LOADED_TOO_MUCH` when starting the VM | Its saved state came from the other virtualization mode. Run `VBoxManage discardstate <vm-name>` |
| `cat` prints forever | Your read handler ignores `ocb->offset`, so it never returns 0 bytes (EOF) |

## What you learned

- A QNX driver is a normal process that owns a path; clients use plain POSIX calls.
- Under the hood every I/O call is a synchronous message: `MsgSend` → `MsgReceive` → `MsgReply`.
- Timer pulses + `SCHED_FIFO` give you deterministic periodic work without any kernel code.

**Next:** add an `io_write` handler to accept commands (`echo "rate 200" >
/dev/sensor`), or an `io_devctl` handler for a binary API. GridGuard's
`src/gridguardd.c` shows both.
