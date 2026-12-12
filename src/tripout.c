/*
 * tripout.c - optional trip output to a real relay over UDP (-T, off by
 * default).
 *
 * gridguardd's own "relay" is the latched TRIPPED state that subscribers
 * are told about. With -T ip:port[:token] it also tells a real board to
 * open its relay: on every trip it sends
 *
 *     "OPEN,<token>,<reason>,<trip_count>\n"
 *
 * a few times (UDP may drop one). There is deliberately no "close"
 * message: a network packet may only make the circuit safer. Closing the
 * relay again is done by a person at the board.
 *
 * The 1 kHz sampler never touches the network. trip_locked() only posts a
 * semaphore; this thread, one priority below the sampler, does the send.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/slog2.h>
#include "gg_internal.h"

extern slog2_buffer_t gg_log;

#define TRIPOUT_REPEAT   5           /* copies per trip            */
#define TRIPOUT_GAP_NS   20000000L   /* 20 ms between the copies   */

static sem_t              kick;
static int                sock = -1;
static struct sockaddr_in dst;
static char               token[32] = "gg";

/* Parse "a.b.c.d:port[:token]". Returns 0 on success. */
int gg_tripout_parse(const char *arg)
{
    char host[64];
    int port = 0, n = 0;
    if (sscanf(arg, "%63[^:]:%d%n", host, &port, &n) < 2 || port <= 0 || port > 65535)
        return -1;
    if (arg[n] == ':') {
        if (strlen(arg + n + 1) == 0 || strlen(arg + n + 1) >= sizeof token ||
            strpbrk(arg + n + 1, ",\n") != NULL)
            return -1;
        strcpy(token, arg + n + 1);
    } else if (arg[n] != '\0') {
        return -1;
    }
    memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;
    dst.sin_port   = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &dst.sin_addr) != 1)
        return -1;
    gg.tripout = 1;
    return 0;
}

/* Called by the sampler with gg.lock held: must not block. */
void gg_tripout_kick(void)
{
    if (gg.tripout)
        sem_post(&kick);
}

static void *tripout_thread(void *arg)
{
    (void)arg;
    pthread_setname_np(0, "gg-tripout");
    for (;;) {
        if (sem_wait(&kick) == -1)
            continue;
        pthread_mutex_lock(&gg.lock);
        const uint32_t why   = gg.st.trip_reason;
        const uint32_t count = gg.st.trip_count;
        pthread_mutex_unlock(&gg.lock);

        char msg[96];
        int len = snprintf(msg, sizeof msg, "OPEN,%s,%s,%u\n",
                           token, gg_reason_str(why), count);
        int sent = 0;
        for (int k = 0; k < TRIPOUT_REPEAT; k++) {
            if (sendto(sock, msg, (size_t)len, 0,
                       (struct sockaddr *)&dst, sizeof dst) == len)
                sent++;
            struct timespec ts = { 0, TRIPOUT_GAP_NS };
            nanosleep(&ts, NULL);
        }
        slog2f(gg_log, 0, SLOG2_CRITICAL,
               "trip output: OPEN (%s, trip %u) sent %d/%d to %s:%d",
               gg_reason_str(why), count, sent, TRIPOUT_REPEAT,
               inet_ntoa(dst.sin_addr), ntohs(dst.sin_port));
    }
    return NULL;
}

/* Start before privileges are dropped. No-op without -T. */
int gg_tripout_start(void)
{
    if (!gg.tripout)
        return 0;
    if (sem_init(&kick, 0, 0) == -1)
        return -1;
    if ((sock = socket(AF_INET, SOCK_DGRAM, 0)) == -1) {
        slog2f(gg_log, 0, SLOG2_ERROR, "trip output socket: %s", strerror(errno));
        return -1;
    }

    pthread_attr_t attr;
    struct sched_param sp = { .sched_priority = gg.sampler_prio - 1 };
    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    pthread_attr_setschedparam(&attr, &sp);
    pthread_t t;
    int rc = pthread_create(&t, &attr, tripout_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc == 0)
        slog2f(gg_log, 0, SLOG2_INFO, "trip output enabled: OPEN -> %s:%d",
               inet_ntoa(dst.sin_addr), ntohs(dst.sin_port));
    return rc;
}
