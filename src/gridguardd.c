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
 *                   [-A ai_uid]              (uid restricted to advise-only, default 521)
 *                   [-C uid]...              (non-root uid allowed to send commands;
 *                                             repeatable. Everyone else, the AI included,
 *                                             is refused: an allowlist, not a denylist)
 *                   [-c demo|class10]        (thermal curve: short demo I2t, or a
 *                                             class-10 motor-protection thermal image)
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

/* Caller holds gg.lock. Fill in the AI fields that depend on "now". */
static void ai_status_update_locked(void)
{
    if (gg.ai_ocb == NULL) {
        gg.st.ai_online = 0;
        return;
    }
    uint64_t age_ns = gg_now_ns() - gg.ai_last_ns;
    gg.st.ai_age_ms = (uint32_t)(age_ns / 1000000u);
    /* An advisor that stopped talking for 2 s counts as offline, even if
     * its connection is still open (e.g. it is starved or hung). */
    gg.st.ai_online = gg.st.ai_age_ms < 2000;
}

static void snapshot(gg_status_t *s)
{
    pthread_mutex_lock(&gg.lock);
    ai_status_update_locked();
    *s = gg.st;
    pthread_mutex_unlock(&gg.lock);
}

static const char *advice_str(uint32_t l)
{
    switch (l) {
    case GG_ADVICE_OK:           return "OK";
    case GG_ADVICE_WARN:         return "WARN";
    case GG_ADVICE_REQUEST_TRIP: return "REQUEST-TRIP";
    default:                     return "?";
    }
}

static int format_status(char *buf, size_t len)
{
    gg_status_t s;
    snapshot(&s);

    return snprintf(buf, len,
        "GridGuard @ QNX 8.0  (" GG_DEVICE_PATH ")\n"
        "state        : %s\n"
        "trip reason  : %s\n"
        "source       : %s\n"
        "current      : %7.3f A\n"
        "voltage      : %7.2f V\n"
        "power        : %7.1f W\n"
        "thermal      : %6.1f %% of I2t budget\n"
        "limits       : rated %.2f A | trip %.2f A | thermal curve %s\n"
        "sampler      : %llu samples @ %u us, late ticks (> half a period): %u\n"
        "trips        : %u (last: %u client(s) alarmed)\n"
        "ai advisor   : %s, advice %s, score %.1f, %u ms ago (%u received)\n"
        "ai reason    : %s\n"
        "ai policy    : advise-only for uid %d, %u privileged request(s) denied\n",
        gg_state_str(s.state), gg_reason_str(s.trip_reason),
        gg.source == GG_SRC_UDP ? "udp (ESP32)" : "sim",
        s.current_a, s.voltage_v, s.power_w, s.thermal_pct,
        s.limits.rated_a, s.limits.trip_a,
        gg.curve ? "IEC class 10 (tau 200 s)" : "demo I2t",
        (unsigned long long)s.samples, s.period_us,
        s.late_ticks,
        s.trip_count, s.clients_notified,
        s.ai_online ? "online" : "OFFLINE (fixed curves only)",
        advice_str(s.ai_level), s.ai_score, s.ai_age_ms, s.ai_advice_count,
        s.ai_reason[0] ? s.ai_reason : "-",
        gg.ai_uid, s.ai_denied);
}

/*
 * Who may change the protection? An ALLOWLIST: only root and the uids given
 * with -C (for example the web panel) may send commands, change limits or
 * clear a trip. Everyone else is refused, not just the AI advisor: a rogue
 * process under any other uid gets the same EPERM. The AI (-A, default 521)
 * keeps its own advise-only channel (GG_DCMD_ADVISE), which can only make
 * the breaker more careful.
 *
 * We ask the kernel for the client's credentials on every privileged
 * request, so the check cannot be faked by the client. If the kernel call
 * fails we refuse (fail closed).
 */
static int client_euid(resmgr_context_t *ctp)
{
    struct _client_info *info = NULL;
    if (iofunc_client_info_ext(ctp, 0, &info, 0) != EOK || info == NULL)
        return -1;
    int euid = (int)info->cred.euid;
    iofunc_client_info_ext_free(&info);
    return euid;
}

static bool uid_may_control(int euid)
{
    if (euid == 0)
        return true;
    for (int i = 0; i < gg.n_ctl; i++)
        if (gg.ctl_uid[i] == euid)
            return true;
    return false;
}

static int deny_ai(const char *what)
{
    pthread_mutex_lock(&gg.lock);
    gg.st.ai_denied++;
    pthread_mutex_unlock(&gg.lock);
    slog2f(gg_log, 0, SLOG2_WARNING,
           "DENIED: AI advisor (uid %d) attempted %s -> EPERM", gg.ai_uid, what);
    return EPERM;
}

/* EOK if the caller may change the protection, else EPERM (logged). */
static int check_control(resmgr_context_t *ctp, const char *what)
{
    int euid = client_euid(ctp);
    if (euid < 0 || euid == gg.ai_uid)     /* the AI never, even if listed */
        return deny_ai(what);
    if (uid_may_control(euid))
        return EOK;
    slog2f(gg_log, 0, SLOG2_WARNING,
           "DENIED: uid %d (not root or a -C control uid) attempted %s -> EPERM",
           euid, what);
    return EPERM;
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
    } else if (sscanf(cmd, "ramp %f %f", &a, &b) == 2) {
        gg.ramp_a        = a;
        gg.ramp_start_ns = gg_now_ns();
        gg.ramp_dur_ns   = (uint64_t)(b * 1e6);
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

    /* Routine commands (benchmarks send thousands) are debug-level, so
     * they cannot push security events out of the slog2 ring buffer. */
    slog2f(gg_log, 0, rc == EOK ? SLOG2_DEBUG1 : SLOG2_WARNING,
           "command '%s' -> %s",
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

    char buf[1536];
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

    /* Text commands can raise limits or clear a trip: allowlist only. */
    if ((status = check_control(ctp, "write command")) != EOK)
        return status;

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
        snapshot(&s);
        memcpy(out, &s, sizeof s);
        nbytes = sizeof s;
        break;
    }
    case GG_DCMD_SET_LIMITS:
        if ((status = check_control(ctp, "SET_LIMITS")) != EOK)
            return status;
        if (in_len < sizeof(gg_limits_t))
            return EINVAL;
        pthread_mutex_lock(&gg.lock);
        set_limits_locked((const gg_limits_t *)in);
        pthread_mutex_unlock(&gg.lock);
        break;

    case GG_DCMD_RESET:
        if ((status = check_control(ctp, "RESET")) != EOK)
            return status;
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
        slog2f(gg_log, 0, SLOG2_DEBUG1, "alarm subscriber rcvid %ld in slot %d",
               (long)ctp->rcvid, slot);
        break;
    }
    case GG_DCMD_GET_WAVE: {
        /* Read-only copy of the last GG_WAVE_LEN samples, oldest first.
         * Fits in the receive buffer (msg_max_size), so no extra IOVs. */
        gg_wave_t w;
        pthread_mutex_lock(&gg.lock);
        uint64_t n = gg.st.samples;
        w.last_sample = n ? n - 1 : 0;
        w.count       = n < GG_WAVE_LEN ? (uint32_t)n : GG_WAVE_LEN;
        w.period_us   = gg.period_us;
        for (uint32_t k = 0; k < w.count; k++)
            w.current_a[k] = gg.wave[(n - w.count + k) % GG_WAVE_LEN];
        pthread_mutex_unlock(&gg.lock);
        memcpy(out, &w, sizeof w);
        nbytes = sizeof w;
        break;
    }
    case GG_DCMD_ADVISE: {
        /* Advice can only add caution: WARN is logged and shown, and
         * REQUEST_TRIP trips immediately. There is no message that can
         * delay, raise or clear a trip, so a wrong or hijacked advisor can
         * at worst cause a nuisance trip. */
        if (in_len < sizeof(gg_advice_t))
            return EINVAL;
        gg_advice_t a;
        memcpy(&a, in, sizeof a);
        a.reason[sizeof a.reason - 1] = '\0';

        pthread_mutex_lock(&gg.lock);
        bool new_advisor = (gg.ai_ocb != ocb);
        uint32_t prev    = gg.st.ai_level;
        gg.ai_ocb        = ocb;
        gg.ai_last_ns    = gg_now_ns();
        gg.st.ai_level   = a.level;
        gg.st.ai_score   = a.score;
        gg.st.ai_advice_count++;
        memcpy(gg.st.ai_reason, a.reason, sizeof gg.st.ai_reason);
        bool tripped = false;
        if (a.level == GG_ADVICE_REQUEST_TRIP &&
            gg.st.state != GG_STATE_TRIPPED) {
            gg_request_trip_locked(GG_TRIP_AI);
            tripped = true;
        }
        pthread_mutex_unlock(&gg.lock);

        if (new_advisor)
            slog2f(gg_log, 0, SLOG2_INFO, "AI advisor connected (rcvid %ld)",
                   (long)ctp->rcvid);
        if (a.level != prev || tripped)
            slog2f(gg_log, 0,
                   a.level == GG_ADVICE_OK ? SLOG2_INFO : SLOG2_WARNING,
                   "AI advice %s score %.1f: %s%s", advice_str(a.level),
                   a.score, a.reason, tripped ? " -> TRIP" : "");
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
    /* The kernel closes every connection of a process that dies, even
     * after kill -9, so this runs when the AI advisor crashes too. */
    bool ai_lost = (gg.ai_ocb == ocb);
    if (ai_lost) {
        gg.ai_ocb       = NULL;
        gg.st.ai_online = 0;
        gg.st.ai_level  = GG_ADVICE_OK;
    }
    pthread_mutex_unlock(&gg.lock);
    if (ai_lost)
        slog2f(gg_log, 0, SLOG2_WARNING,
               "AI advisor lost - protection continues on fixed curves only");
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

/* ------------------------------------------------------------ main */

static void usage(const char *argv0)
{
    fprintf(stderr,
        "usage: %s [-s sim|udp] [-p period_us] [-P udp_port]\n"
        "          [-r rated_A] [-t trip_A] [-k i2t_A2s] [-q sampler_prio]\n"
        "          [-U user|uid:gid] [-R] [-A ai_uid] [-C control_uid]...\n"
        "          [-c demo|class10] [-T relay_ip:port[:token]]\n",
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
    cfg.buffer_config[0].num_pages    = 16;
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
    gg.ai_uid = 521;
    while ((opt = getopt(argc, argv, "s:p:P:r:t:k:q:U:RA:C:c:T:")) != -1) {
        switch (opt) {
        case 'c':
            if      (strcmp(optarg, "class10") == 0) gg.curve = 1;
            else if (strcmp(optarg, "demo") == 0)    gg.curve = 0;
            else usage(argv[0]);
            break;
        case 'A': gg.ai_uid   = atoi(optarg); break;
        case 'T':
            if (gg_tripout_parse(optarg) != 0) usage(argv[0]);
            break;
        case 'C':
            if (gg.n_ctl < (int)(sizeof gg.ctl_uid / sizeof gg.ctl_uid[0]))
                gg.ctl_uid[gg.n_ctl++] = atoi(optarg);
            break;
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
    gg.st.curve     = (uint32_t)gg.curve;
    gg.st.source    = (uint32_t)gg.source;
    gg.st.tripout   = (uint32_t)gg.tripout;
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

    if (gg_source_start() != 0 || gg_tripout_start() != 0 ||
        gg_sampler_start() != 0) {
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
