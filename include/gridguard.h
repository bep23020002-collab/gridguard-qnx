/*
 * gridguard.h - public interface of the GridGuard resource manager.
 *
 * Clients talk to /dev/gridguard in three ways:
 *   1. read()   -> human readable status text (works with `cat`)
 *   2. write()  -> text commands (works with `echo "reset" > /dev/gridguard`)
 *   3. devctl() -> binary API defined below (status, limits, alarm events)
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef GRIDGUARD_H
#define GRIDGUARD_H

#include <stdint.h>
#include <devctl.h>
#include <sys/siginfo.h>

#define GG_DEVICE_PATH "/dev/gridguard"

/* Protection state machine */
typedef enum {
    GG_STATE_NORMAL   = 0, /* current below rated value                    */
    GG_STATE_OVERLOAD = 1, /* above rated, thermal (I^2*t) budget filling  */
    GG_STATE_TRIPPED  = 2, /* latched: load must be disconnected           */
} gg_state_t;

typedef enum {
    GG_TRIP_NONE     = 0,
    GG_TRIP_SHORT    = 1, /* instantaneous: I > trip_a                     */
    GG_TRIP_OVERLOAD = 2, /* inverse-time: I^2*t budget exhausted          */
    GG_TRIP_STALE    = 3, /* sensor stopped sending data (fail-safe)       */
} gg_trip_reason_t;

typedef struct {
    float rated_a;    /* continuous current rating (A)                     */
    float trip_a;     /* instantaneous trip level (A)                      */
    float i2t_limit;  /* thermal budget above rating (A^2*s)               */
} gg_limits_t;

typedef struct {
    /* latest sample */
    float    current_a;
    float    voltage_v;
    float    power_w;
    float    thermal_pct;      /* 0..100 % of i2t_limit used               */
    uint32_t state;            /* gg_state_t                               */
    uint32_t trip_reason;      /* gg_trip_reason_t                         */
    gg_limits_t limits;

    /* timing / determinism statistics of the sampler thread */
    uint64_t samples;
    uint32_t period_us;
    uint32_t max_jitter_us;    /* worst |actual - expected| tick period    */
    uint32_t last_jitter_us;

    /* trip bookkeeping */
    uint32_t trip_count;
    uint64_t trip_cycles;      /* ClockCycles() when trip was detected     */
    uint64_t trip_sample;      /* sample index that caused the trip        */
    uint32_t clients_notified; /* alarm events delivered for last trip     */
    uint32_t source;           /* 0 = sim, 1 = udp                         */
} gg_status_t;

/*
 * devctl commands. _DCMD_MISC is the class reserved for custom drivers.
 *   __DIOF: data flows From the driver to the client
 *   __DIOT: data flows To the driver
 *   __DION: no data
 */
#define GG_DCMD_GET_STATUS  __DIOF(_DCMD_MISC, 0x47, gg_status_t)
#define GG_DCMD_SET_LIMITS  __DIOT(_DCMD_MISC, 0x48, gg_limits_t)
#define GG_DCMD_ARM_ALARM   __DIOT(_DCMD_MISC, 0x49, struct sigevent)
#define GG_DCMD_RESET       __DION(_DCMD_MISC, 0x4A)

static inline const char *gg_state_str(uint32_t s)
{
    switch (s) {
    case GG_STATE_NORMAL:   return "NORMAL";
    case GG_STATE_OVERLOAD: return "OVERLOAD";
    case GG_STATE_TRIPPED:  return "TRIPPED";
    default:                return "?";
    }
}

static inline const char *gg_reason_str(uint32_t r)
{
    switch (r) {
    case GG_TRIP_NONE:     return "-";
    case GG_TRIP_SHORT:    return "SHORT-CIRCUIT";
    case GG_TRIP_OVERLOAD: return "THERMAL-OVERLOAD";
    case GG_TRIP_STALE:    return "SENSOR-STALE";
    default:               return "?";
    }
}

#endif /* GRIDGUARD_H */
