/*
 * ggload.c - CPU hog used to show that GridGuard's protection keeps its
 * timing while the system is saturated by lower-priority work.
 *
 *   ggload [-n threads] [-q prio] [-t seconds]
 *
 * Starts one busy-looping SCHED_RR thread per CPU (default) at priority 10
 * (default, same as normal shell programs). Because gridguardd's sampler
 * runs at SCHED_FIFO 50 and the relay client at 60, the QNX scheduler
 * always preempts this load the moment a tick or alarm arrives.
 *
 * SPDX-License-Identifier: MIT
 */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static volatile unsigned long sink;

static void *hog(void *arg)
{
    (void)arg;
    for (;;)
        for (unsigned long i = 0; i < 1000000ul; i++)
            sink += i * 2654435761ul;
    return NULL;
}

int main(int argc, char **argv)
{
    int n = (int)sysconf(_SC_NPROCESSORS_ONLN), prio = 10, secs = 0, opt;
    while ((opt = getopt(argc, argv, "n:q:t:")) != -1) {
        switch (opt) {
        case 'n': n    = atoi(optarg); break;
        case 'q': prio = atoi(optarg); break;
        case 't': secs = atoi(optarg); break;
        default:
            fprintf(stderr, "usage: %s [-n threads] [-q prio] [-t secs]\n",
                    argv[0]);
            return EXIT_FAILURE;
        }
    }
    if (n < 1) n = 1;

    pthread_attr_t attr;
    struct sched_param sp = { .sched_priority = prio };
    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_RR);
    pthread_attr_setschedparam(&attr, &sp);

    for (int i = 0; i < n; i++) {
        pthread_t t;
        if (pthread_create(&t, &attr, hog, NULL) != 0) {
            perror("pthread_create");
            return EXIT_FAILURE;
        }
    }
    printf("ggload: %d busy thread(s) at SCHED_RR %d%s\n", n, prio,
           secs ? "" : " (Ctrl-C to stop)");

    if (secs)
        sleep((unsigned)secs);
    else
        for (;;) pause();
    return EXIT_SUCCESS;
}
