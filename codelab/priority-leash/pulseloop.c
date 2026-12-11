/*
 * pulseloop.c - a 1 kHz pulse-driven loop that starts as root at priority 50,
 * then drops to an unprivileged uid and denies + locks every procmgr ability.
 *
 * Part of the "priority-leash" QNX 8.0 codelab. The pattern comes from
 * GridGuard (src/sampler.c, src/gridguardd.c drop_privileges()).
 *
 * usage: pulseloop [-n] [-U uid:gid]
 *   -n          use a plain channel instead of _NTO_CHF_FIXED_PRIORITY
 *               (shows pitfall 2 of the codelab)
 *   -U uid:gid  unprivileged user to switch to (default 520:520)
 *
 * Start it as root. It prints one PASS/FAIL line about the loop thread's
 * priority after 1000 ticks, then keeps running until you slay it.
 * It prints no timing numbers on purpose.
 */
#include <errno.h>
#include <grp.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>

#define LOOP_PRIO        50
#define PULSE_CODE_TICK  (_PULSE_CODE_MINAVAIL + 1)
#define CHECK_AFTER      1000          /* ticks after the privilege drop */

static int         fixed = 1;          /* -n clears it */
static sem_t       ready;              /* loop -> main: timer is running */
static atomic_int  dropped;            /* main -> loop: privileges gone */

static void *loop_thread(void *arg)
{
    (void)arg;

    /* Set up the channel and the timer while the process is still root,
     * the same order GridGuard uses. */
    int chid = ChannelCreate(fixed ? _NTO_CHF_FIXED_PRIORITY : 0);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (chid == -1 || coid == -1) {
        fprintf(stderr, "pulseloop: channel setup: %s\n", strerror(errno));
        exit(EXIT_FAILURE);
    }

    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, LOOP_PRIO, PULSE_CODE_TICK, 0);

    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        fprintf(stderr, "pulseloop: timer_create: %s\n", strerror(errno));
        exit(EXIT_FAILURE);
    }
    struct itimerspec its = {
        .it_value    = { 0, 1000000 },     /* 1 ms */
        .it_interval = { 0, 1000000 },
    };
    if (timer_settime(tid, 0, &its, NULL) == -1) {
        fprintf(stderr, "pulseloop: timer_settime: %s\n", strerror(errno));
        exit(EXIT_FAILURE);
    }
    sem_post(&ready);

    unsigned long ticks = 0;
    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1)
            continue;
        if (p.code != PULSE_CODE_TICK || !atomic_load(&dropped))
            continue;

        if (++ticks == CHECK_AFTER) {
            /* sched_curpriority is the priority this thread is running at
             * right now, i.e. just after receiving a pulse. */
            int policy;
            struct sched_param sp;
            pthread_getschedparam(pthread_self(), &policy, &sp);
            int cur = sp.sched_curpriority;
            printf("pulseloop: loop thread priority after %d ticks: %d -> %s\n",
                   CHECK_AFTER, cur,
                   cur >= LOOP_PRIO ? "PASS (kept its priority)"
                                    : "FAIL (pulse priority was clamped)");
            fflush(stdout);
        }
    }
    return NULL;
}

static int drop_privileges(uid_t uid, gid_t gid)
{
    if (setgroups(1, &gid) == -1 || setgid(gid) == -1 || setuid(uid) == -1) {
        fprintf(stderr, "pulseloop: switch to %d:%d: %s\n",
                (int)uid, (int)gid, strerror(errno));
        return -1;
    }
    /* Deny every ability, in both the root and the non-root domain, and
     * lock the decision so it cannot be undone later. */
    int rc = procmgr_ability(0,
        PROCMGR_ADN_ROOT    | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL,
        PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);
    if (rc != EOK) {
        fprintf(stderr, "pulseloop: procmgr_ability: %s\n", strerror(rc));
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    unsigned uid = 520, gid = 520;
    int opt;
    while ((opt = getopt(argc, argv, "nU:")) != -1) {
        switch (opt) {
        case 'n': fixed = 0; break;
        case 'U':
            if (sscanf(optarg, "%u:%u", &uid, &gid) != 2) {
                fprintf(stderr, "pulseloop: -U wants uid:gid\n");
                return EXIT_FAILURE;
            }
            break;
        default:
            fprintf(stderr, "usage: %s [-n] [-U uid:gid]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }
    if (getuid() != 0) {
        fprintf(stderr, "pulseloop: start me as root (I drop root myself)\n");
        return EXIT_FAILURE;
    }

    sem_init(&ready, 0, 0);

    /* The loop thread gets SCHED_FIFO 50 explicitly, not by inheritance. */
    pthread_attr_t attr;
    struct sched_param sp = { .sched_priority = LOOP_PRIO };
    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    pthread_attr_setschedparam(&attr, &sp);

    pthread_t t;
    int rc = pthread_create(&t, &attr, loop_thread, NULL);
    if (rc != EOK) {
        fprintf(stderr, "pulseloop: create loop thread: %s\n", strerror(rc));
        return EXIT_FAILURE;
    }
    sem_wait(&ready);

    if (drop_privileges((uid_t)uid, (gid_t)gid) != 0)
        return EXIT_FAILURE;

    printf("pulseloop: loop thread created at priority %d (%s channel), "
           "now uid %d, all abilities denied+locked\n",
           LOOP_PRIO, fixed ? "_NTO_CHF_FIXED_PRIORITY" : "plain",
           (int)getuid());
    fflush(stdout);
    atomic_store(&dropped, 1);

    pthread_join(t, NULL);
    return EXIT_SUCCESS;
}
