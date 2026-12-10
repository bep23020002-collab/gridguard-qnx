/*
 * gridguardd.c - GridGuard power-protection resource manager for QNX 8.0.
 *
 * Registers /dev/gridguard in the QNX pathname space. Because QNX drivers
 * are ordinary user-space processes, any POSIX program (cat, echo, a Python
 * script, a dashboard) can use the protection device, and a crash in this
 * driver cannot take down the kernel or the alarm clients.
 *
 *   read()   -> status text            (io_read)
 *   write()  -> text commands          (io_write)
 *   devctl() -> binary API + alarms    (io_devctl)
 *   close()  -> drop alarm subscriber  (io_close_ocb)
 *
 * Usage: gridguardd [-s sim|udp] [-p period_us] [-P udp_port]
 *                   [-r rated_A] [-t trip_A] [-k i2t_A2s] [-q prio]
 *                   [-U user|uid:gid] [-R]   (-U: run as user; -R: keep root abilities)
 *
 * SPDX-License-Identifier: MIT
 */
/* Handlers use the default iofunc OCB; without this RESMGR_OCB_T is void. */
struct _iofunc_ocb;
#define RESMGR_OCB_T struct _iofunc_ocb
#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/resmgr.h>
#include <sys/slog2.h>
#include "gg_internal.h"

gg_ctx_t       gg;
slog2_buffer_t gg_log;

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t      io_funcs;
static iofunc_attr_t          dev_attr;

/* ------------------------------------------------------------ helpers */

static int format_status(char *buf, size_t len)
{
    gg_status_t s;
    pthread_mutex_lock(&gg.lock);
    s = gg.st;
    pthread_mutex_unlock(&gg.lock);

    return snprintf(buf, len,
        "GridGuard @ QNX 8.0  (" GG_DEVICE_PATH ")\n"
        "state        : %s\n"
        "trip reason  : %s\n"
        "source       : %s\n"
        "current      : %7.3f A\n"
        "voltage      : %7.2f V\n"
        "power        : %7.1f W\n"
        "thermal      : %6.1f %% of I2t budget\n"
        "limits       : rated %.2f A | trip %.2f A | i2t %.1f A2s\n"
        "sampler      : %llu samples @ %u us, jitter last %u us / max %u us\n"
        "trips        : %u (last: %u client(s) alarmed)\n",
        gg_state_str(s.state), gg_reason_str(s.trip_reason),
        gg.source == GG_SRC_UDP ? "udp (ESP32)" : "sim",
        s.current_a, s.voltage_v, s.power_w, s.thermal_pct,
        s.limits.rated_a, s.limits.trip_a, s.limits.i2t_limit,
        (unsigned long long)s.samples, s.period_us,
        s.last_jitter_us, s.max_jitter_us,
        s.trip_count, s.clients_notified);
}

static void set_limits_locked(const gg_limits_t *l)
{
    if (l->rated_a > 0.0f)   gg.limits.rated_a   = l->rated_a;
    if (l->trip_a > 0.0f)    gg.limits.trip_a    = l->trip_a;
    if (l->i2t_limit > 0.0f) gg.limits.i2t_limit = l->i2t_limit;
}

/* Text command interface, e.g.  echo "inject 9 3000" > /dev/gridguard */
static int handle_command(char *cmd)
{
    float a = 0, b = 0;
    int rc = EOK;

    pthread_mutex_lock(&gg.lock);
    if (strncmp(cmd, "reset", 5) == 0) {
        gg_reset_trip_locked();
    } else if (sscanf(cmd, "inject %f %f", &a, &b) == 2) {
        gg.inject_a        = a;
        gg.inject_until_ns = gg_now_ns() + (uint64_t)(b * 1e6);
    } else if (sscanf(cmd, "rated %f", &a) == 1) {
        set_limits_locked(&(gg_limits_t){ .rated_a = a });
    } else if (sscanf(cmd, "trip %f", &a) == 1) {
        set_limits_locked(&(gg_limits_t){ .trip_a = a });
    } else if (sscanf(cmd, "i2t %f", &a) == 1) {
        set_limits_locked(&(gg_limits_t){ .i2t_limit = a });
    } else {
        rc = EINVAL;
    }
    pthread_mutex_unlock(&gg.lock);

    slog2f(gg_log, 0, SLOG2_INFO, "command '%s' -> %s",
           cmd, rc == EOK ? "ok" : "rejected");
    return rc;
}

/* ------------------------------------------------------------ handlers */

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status;
    if ((status = iofunc_read_verify(ctp, msg, ocb, NULL)) != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    char buf[1024];
    int  len = format_status(buf, sizeof buf);
    if (len < 0)
        return EIO;
    if (len >= (int)sizeof buf)
        len = sizeof buf - 1;

    /* A fresh snapshot is rendered for every read; the open file offset
     * gives `cat` a normal end-of-file after one snapshot. */
    size_t off = (size_t)ocb->offset;
    size_t n   = 0;
    if (off < (size_t)len) {
        n = (size_t)len - off;
        if (n > msg->i.nbytes)
            n = msg->i.nbytes;
    }
    ocb->offset += n;
    if (n > 0)
        ocb->attr->flags |= IOFUNC_ATTR_ATIME;

    /* Reply straight from our stack buffer (it is gone after return). */
    MsgReply(ctp->rcvid, (long)n, buf + off, n);
    return _RESMGR_NOREPLY;
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status;
    if ((status = iofunc_write_verify(ctp, msg, ocb, NULL)) != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    char   cmd[128];
    size_t n = nbytes < sizeof cmd - 1 ? nbytes : sizeof cmd - 1;

    /* The payload follows the io_write header in the client's message. */
    if (resmgr_msgget(ctp, cmd, n, sizeof(msg->i)) == -1)
        return errno;
    cmd[n] = '\0';
    cmd[strcspn(cmd, "\r\n")] = '\0';

    if ((status = handle_command(cmd)) != EOK)
        return status;

    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    if (nbytes > 0)
        ocb->attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    return _RESMGR_NPARTS(0);
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status;
    if ((status = iofunc_devctl_default(ctp, msg, ocb)) != _RESMGR_DEFAULT)
        return status;

    void  *in     = _DEVCTL_DATA(msg->i);
    void  *out    = _DEVCTL_DATA(msg->o);
    size_t in_len = msg->i.nbytes;
    int    nbytes = 0;

    switch ((unsigned)msg->i.dcmd) {
    case GG_DCMD_GET_STATUS: {
        gg_status_t s;
        pthread_mutex_lock(&gg.lock);
        s = gg.st;
        pthread_mutex_unlock(&gg.lock);
        memcpy(out, &s, sizeof s);
        nbytes = sizeof s;
        break;
    }
    case GG_DCMD_SET_LIMITS:
        if (in_len < sizeof(gg_limits_t))
            return EINVAL;
        pthread_mutex_lock(&gg.lock);
        set_limits_locked((const gg_limits_t *)in);
        pthread_mutex_unlock(&gg.lock);
        break;

    case GG_DCMD_RESET:
        pthread_mutex_lock(&gg.lock);
        gg_reset_trip_locked();
        pthread_mutex_unlock(&gg.lock);
        break;

    case GG_DCMD_ARM_ALARM: {
        /* The client hands us a (registered) pulse sigevent. We keep the
         * rcvid so the sampler can later MsgDeliverEvent() it - the client
         * just blocks in MsgReceive(), no polling. */
        if (in_len < sizeof(struct sigevent))
            return EINVAL;
        int slot = -1;
        pthread_mutex_lock(&gg.lock);
        for (int i = 0; i < GG_MAX_CLIENTS; i++) {
            if (gg.clients[i].used && gg.clients[i].ocb == ocb) {
                slot = i; /* re-arm replaces the old registration */
                break;
            }
            if (!gg.clients[i].used && slot < 0)
                slot = i;
        }
        if (slot >= 0) {
            gg.clients[slot].used  = true;
            gg.clients[slot].rcvid = ctp->rcvid;
            gg.clients[slot].ocb   = ocb;
            memcpy(&gg.clients[slot].event, in, sizeof(struct sigevent));
        }
        pthread_mutex_unlock(&gg.lock);
        if (slot < 0)
            return EAGAIN;
        slog2f(gg_log, 0, SLOG2_INFO, "alarm subscriber rcvid %ld in slot %d",
               (long)ctp->rcvid, slot);
        break;
    }
    default:
        return ENOSYS;
    }

    memset(&msg->o, 0, sizeof msg->o);
    msg->o.ret_val = 0;
    msg->o.nbytes  = nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + nbytes);
}

static int io_close_ocb(resmgr_context_t *ctp, void *reserved,
                        RESMGR_OCB_T *ocb)
{
    pthread_mutex_lock(&gg.lock);
    for (int i = 0; i < GG_MAX_CLIENTS; i++)
        if (gg.clients[i].used && gg.clients[i].ocb == ocb)
            gg.clients[i].used = false;
    pthread_mutex_unlock(&gg.lock);
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

/* ------------------------------------------------------------ main */

static void usage(const char *argv0)
{
    fprintf(stderr,
        "usage: %s [-s sim|udp] [-p period_us] [-P udp_port]\n"
        "          [-r rated_A] [-t trip_A] [-k i2t_A2s] [-q sampler_prio]\n"
        "          [-U user|uid:gid] [-R]\n",
        argv0);
    exit(EXIT_FAILURE);
}

static void log_init(void)
{
    slog2_buffer_set_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.buffer_set_name               = "gridguard";
    cfg.num_buffers                   = 1;
    cfg.verbosity_level               = SLOG2_INFO;
    cfg.buffer_config[0].buffer_name  = "main";
    cfg.buffer_config[0].num_pages    = 4;
    if (slog2_register(&cfg, &gg_log, 0) == -1)
        fprintf(stderr, "slog2_register failed (logging disabled)\n");
}

/*
 * Least privilege. Root is only needed to attach /dev/gridguard
 * (PROCMGR_AID_PATHSPACE) and to create the SCHED_FIFO sampler
 * (PROCMGR_AID_PRIORITY). Once that is done we optionally become an
 * unprivileged user, then deny *every* ability in both the root and non-root
 * domains and lock them, so even a compromised gridguardd cannot regain root,
 * spawn programs, map physical memory or take over other paths.
 */
static int drop_privileges(const char *user)
{
    if (user != NULL) {
        /* QNX convention (as in io-sock, devb-*): -U uid:gid or -U name */
        uid_t uid;
        gid_t gid;
        char *end, *end2 = NULL;
        unsigned long u = strtoul(user, &end, 10);
        unsigned long g = (*end == ':') ? strtoul(end + 1, &end2, 10) : 0;
        if (end != user && *end == ':' && end2 != end + 1 && *end2 == '\0') {
            uid = (uid_t)u;
            gid = (gid_t)g;
        } else {
            struct passwd *pw = getpwnam(user);
            if (pw == NULL) {
                fprintf(stderr, "unknown user '%s'\n", user);
                return -1;
            }
            uid = pw->pw_uid;
            gid = pw->pw_gid;
        }
        if (setgroups(1, &gid) == -1 || setgid(gid) == -1 || setuid(uid) == -1) {
            fprintf(stderr, "switch to user '%s': %s\n", user, strerror(errno));
            return -1;
        }
    }

    int rc = procmgr_ability(0,
        PROCMGR_ADN_ROOT    | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL,
        PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);
    if (rc != EOK) {
        fprintf(stderr, "procmgr_ability: %s\n", strerror(rc));
        return -1;
    }

    /* Prove it: these must now fail. setuid(0) is only a meaningful test
     * once we have left root (-U); a process whose real uid is already 0
     * may always "set" uid 0 under POSIX, so without -U we rely on the
     * priority test alone. */
    const bool still_root = (getuid() == 0);
    int e_uid = still_root ? EPERM : ((setuid(0) == -1) ? errno : 0);
    int e_pri = 0;
    struct sched_param sp = { .sched_priority = 254 };
    if ((e_pri = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp)) == 0) {
        sp.sched_priority = 10; /* undo, should never happen */
        pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
    }

    slog2f(gg_log, 0, SLOG2_INFO,
           "privileges dropped: uid=%d gid=%d, all abilities denied+locked; "
           "self-test setuid(0) -> %s, prio 254 -> %s",
           (int)getuid(), (int)getgid(),
           still_root ? "n/a (still uid 0, use -U)" : e_uid ? strerror(e_uid) : "ALLOWED(!)",
           e_pri ? strerror(e_pri) : "ALLOWED(!)");
    printf("gridguardd: privileges dropped (uid %d), setuid(0) -> %s, "
           "prio 254 -> %s\n", (int)getuid(),
           still_root ? "n/a (still uid 0, use -U)" : e_uid ? strerror(e_uid) : "ALLOWED(!)",
           e_pri ? strerror(e_pri) : "ALLOWED(!)");
    return (e_uid && e_pri) ? 0 : -1;
}

int main(int argc, char **argv)
{
    const char *run_as = NULL;
    int keep_root = 0;
    /* defaults: 1 kHz sampling, 5 A circuit, 15 A instantaneous trip */
    gg.source           = GG_SRC_SIM;
    gg.period_us        = 1000;
    gg.sampler_prio     = 50;
    gg.udp_port         = 5005;
    gg.limits.rated_a   = 5.0f;
    gg.limits.trip_a    = 15.0f;
    gg.limits.i2t_limit = 50.0f;

    int opt;
    while ((opt = getopt(argc, argv, "s:p:P:r:t:k:q:U:R")) != -1) {
        switch (opt) {
        case 'U': run_as    = optarg; break;
        case 'R': keep_root = 1;      break;
        case 's':
            if      (strcmp(optarg, "sim") == 0) gg.source = GG_SRC_SIM;
            else if (strcmp(optarg, "udp") == 0) gg.source = GG_SRC_UDP;
            else usage(argv[0]);
            break;
        case 'p': gg.period_us          = (unsigned)atoi(optarg); break;
        case 'P': gg.udp_port           = atoi(optarg);           break;
        case 'r': gg.limits.rated_a     = strtof(optarg, NULL);   break;
        case 't': gg.limits.trip_a      = strtof(optarg, NULL);   break;
        case 'k': gg.limits.i2t_limit   = strtof(optarg, NULL);   break;
        case 'q': gg.sampler_prio       = atoi(optarg);           break;
        default:  usage(argv[0]);
        }
    }
    if (gg.period_us < 100 || gg.period_us > 1000000)
        usage(argv[0]);

    gg.st.period_us = gg.period_us;
    gg.st.source    = (uint32_t)gg.source;
    gg.st.limits    = gg.limits;

    /* Default QNX mutexes already do priority inheritance; we say so
     * explicitly because the 1 kHz sampler shares this lock with the
     * (lower priority) resource-manager thread. */
    pthread_mutexattr_t ma;
    pthread_mutexattr_init(&ma);
    pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
    pthread_mutex_init(&gg.lock, &ma);
    pthread_mutexattr_destroy(&ma);

    log_init();

    /* --- resource manager setup --- */
    dispatch_t *dpp = dispatch_create();
    if (dpp == NULL) {
        perror("dispatch_create");
        return EXIT_FAILURE;
    }

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max   = 1;
    rattr.msg_max_size = 2048;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read      = io_read;
    io_funcs.write     = io_write;
    io_funcs.devctl    = io_devctl;
    io_funcs.close_ocb = io_close_ocb;

    iofunc_attr_init(&dev_attr, S_IFCHR | 0666, NULL, NULL);

    if (resmgr_attach(dpp, &rattr, GG_DEVICE_PATH, _FTYPE_ANY, 0,
                      &connect_funcs, &io_funcs, &dev_attr) == -1) {
        fprintf(stderr, "resmgr_attach(%s): %s (need root or the "
                "PROCMGR_AID_PATHSPACE ability)\n",
                GG_DEVICE_PATH, strerror(errno));
        return EXIT_FAILURE;
    }

    if (gg_source_start() != 0 || gg_sampler_start() != 0) {
        fprintf(stderr, "failed to start worker threads\n");
        return EXIT_FAILURE;
    }

    if (!keep_root && drop_privileges(run_as) != 0) {
        fprintf(stderr, "refusing to run with privileges (use -R to allow)\n");
        return EXIT_FAILURE;
    }

    printf("gridguardd: %s ready, source=%s, %u us period, sampler prio %d\n",
           GG_DEVICE_PATH, gg.source == GG_SRC_UDP ? "udp" : "sim",
           gg.period_us, gg.sampler_prio);
    slog2f(gg_log, 0, SLOG2_INFO, "started: %s", GG_DEVICE_PATH);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            perror("dispatch_block");
            return EXIT_FAILURE;
        }
        dispatch_handler(ctp);
    }
}
