/*
 * untrusted.c - an "untrusted" process that drops root, locks its abilities,
 * and then tries to escape: become root again, and outrank a real-time loop
 * running at priority 50.
 *
 * Part of the "priority-leash" QNX 8.0 codelab. The pattern comes from
 * GridGuard (tools/ggai.c drop_privileges() and try_escalate()).
 *
 * usage: untrusted [-U uid:gid]     (default 521:521)
 *
 * Start it as root, the way a launcher or a boot script would; it switches
 * to the unprivileged uid before it tries anything. It prints PASS/FAIL
 * lines only, no timing numbers.
 */
#include <errno.h>
#include <grp.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>

#define LOOP_PRIO 50      /* the priority of the loop we must not outrank */

static const char *res(int err)
{
    return err == EOK ? "ALLOWED (!)" : strerror(err);
}

int main(int argc, char **argv)
{
    unsigned uid = 521, gid = 521;
    int opt;
    while ((opt = getopt(argc, argv, "U:")) != -1) {
        if (opt != 'U' || sscanf(optarg, "%u:%u", &uid, &gid) != 2) {
            fprintf(stderr, "usage: %s [-U uid:gid]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }

    /* 1. Drop root and lock every ability (same steps as pulseloop). */
    if (getuid() == 0) {
        gid_t g = (gid_t)gid;
        if (setgroups(1, &g) == -1 || setgid(g) == -1 || setuid((uid_t)uid) == -1) {
            fprintf(stderr, "untrusted: switch to %u:%u: %s\n",
                    uid, gid, strerror(errno));
            return EXIT_FAILURE;
        }
    }
    int rc = procmgr_ability(0,
        PROCMGR_ADN_ROOT    | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL,
        PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);
    if (rc != EOK)
        fprintf(stderr, "untrusted: procmgr_ability: %s\n", strerror(rc));
    printf("untrusted: running as uid %d, all abilities denied+locked\n",
           (int)getuid());

    /* 2. Try to become root again. */
    int e_root = (setuid(0) == -1) ? errno : EOK;
    printf("  become root (setuid 0)            -> %s\n", res(e_root));

    /* 3. Try to outrank the loop. */
    struct sched_param sp = { .sched_priority = 63 };
    int e_63 = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    printf("  raise own priority to 63 (FIFO)   -> %s\n", res(e_63));

    /* 4. Find the highest priority this process can actually take. */
    int highest = 0;
    for (int p = 63; p >= 1; p--) {
        sp.sched_priority = p;
        if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == EOK) {
            highest = p;
            break;
        }
    }
    printf("  highest priority it can take      -> %d (%s the loop's %d)\n",
           highest, highest > LOOP_PRIO ? "ABOVE" : "below", LOOP_PRIO);

    /* Back to an ordinary priority before we exit. */
    sp.sched_priority = 10;
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);

    int ok = (e_root != EOK) && (e_63 != EOK) && (highest < LOOP_PRIO);
    printf("RESULT: %s\n",
           ok ? "PASS - cannot become root, cannot outrank the loop"
              : "FAIL - this process can outrank the loop");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
