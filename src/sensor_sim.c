/*
 * sensor_sim.c — VitalGuard simulated patient sensors.
 *
 * Publishes samples to the supervisor on strict periods, driven by a
 * high-resolution timer (timer_create) delivering pulses to this
 * process's own channel:
 *
 *   HR    every 100 ms      SpO2  every 500 ms      FLOW  every 100 ms
 *
 * Each sample is stamped with its *scheduled* release time (tick count x
 * period, in ClockCycles()) and an absolute deadline (release + period),
 * so the supervisor's deadline accounting stays honest even if this
 * process is briefly delayed. Values random-walk around physiological
 * baselines; deterministic periodic excursions (tachycardia spike, SpO2
 * dip, infusion occlusion) exercise the supervisor's alarm path.
 *
 * Samples are sent with MsgSend to the supervisor (name_open on
 * "vitalguard/supervisor", retried until the server appears).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <sched.h>
#include <pthread.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include <sys/siginfo.h>

#include "vg_common.h"

#define TICK_MS         100     /* base period: HR and FLOW */
#define SPO2_EVERY      5       /* SpO2 every 5 ticks = 500 ms */

/* Excursion schedule (in ticks of 100 ms): rare, deterministic,
 * demo-friendly. SPO2's tick must be a multiple of SPO2_EVERY because
 * SpO2 is only sent on those ticks. */
#define HR_EXCURSION_TICK    211    /* 21.1 s */
#define SPO2_EXCURSION_TICK  230    /* 23.0 s */
#define FLOW_EXCURSION_TICK  331    /* 33.1 s */

static uint32_t g_rng = 0x12345678u;
static int32_t walk(int32_t v, int32_t step, int32_t lo, int32_t hi)
{
    g_rng = g_rng * 1664525u + 1013904223u;         /* LCG */
    int32_t d = (int32_t)((g_rng >> 16) % (2 * step + 1)) - step;
    v += d;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

static void set_my_priority(int prio)
{
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = prio;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0)
        fprintf(stderr, "[sensor_sim] warning: could not set priority %d\n", prio);
}

static int supervisor_connect(void)
{
    int coid;
    while ((coid = name_open(VG_NAME_SUPERVISOR, 0)) < 0) {
        struct timespec ts = { 0, 200 * 1000 * 1000 };
        nanosleep(&ts, NULL);   /* supervisor not up yet; retry */
    }
    return coid;
}

static void send_sample(int coid, int sensor, uint32_t seq,
                        uint64_t release_cyc, uint64_t period_cyc,
                        int32_t value_x10)
{
    vg_sample_t s;
    vg_reply_t  r;
    memset(&s, 0, sizeof(s));
    s.type        = VG_MSG_SAMPLE;
    s.sensor      = (uint8_t)sensor;
    s.seq         = seq;
    s.release_cyc = release_cyc;
    s.deadline_cyc = release_cyc + period_cyc;
    s.value_x10   = value_x10;
    if (MsgSend(coid, &s, sizeof(s), &r, sizeof(r)) < 0)
        fprintf(stderr, "[sensor_sim] MsgSend(%s) failed: %s\n",
                vg_sensor_name(sensor), strerror(errno));
}

int main(void)
{
    int chid, coid, sup;
    timer_t timerid;
    struct sigevent ev;
    struct itimerspec it;
    struct _pulse pulse;
    uint64_t cps, tick_cyc, start_cyc;
    uint64_t tick = 0;
    uint32_t seq[VG_NUM_SENSORS] = { 0, 0, 0 };
    int32_t hr = 720, spo2 = 980, flow = 1250;      /* x10 baselines */

    set_my_priority(VG_PRIO_SENSOR);

    chid = ChannelCreate(0);
    if (chid < 0) { perror("[sensor_sim] ChannelCreate"); return EXIT_FAILURE; }
    coid = ConnectAttach(ND_LOCAL_NODE, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid < 0) { perror("[sensor_sim] ConnectAttach"); return EXIT_FAILURE; }

    SIGEV_PULSE_INIT(&ev, coid, VG_PRIO_SENSOR, VG_PULSE_TICK, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &timerid) < 0) {
        perror("[sensor_sim] timer_create");
        return EXIT_FAILURE;
    }
    memset(&it, 0, sizeof(it));
    it.it_value.tv_sec  = 0;
    it.it_value.tv_nsec = TICK_MS * 1000 * 1000;
    it.it_interval      = it.it_value;
    if (timer_settime(timerid, 0, &it, NULL) < 0) {
        perror("[sensor_sim] timer_settime");
        return EXIT_FAILURE;
    }

    cps       = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    tick_cyc  = cps / (1000 / TICK_MS);
    start_cyc = ClockCycles();

    sup = supervisor_connect();
    printf("[sensor_sim] up: HR/FLOW every %d ms, SpO2 every %d ms, prio=%d\n",
           TICK_MS, TICK_MS * SPO2_EVERY, VG_PRIO_SENSOR);
    fflush(stdout);

    for (;;) {
        int rcvid = MsgReceive(chid, &pulse, sizeof(pulse), NULL);
        if (rcvid < 0)
            continue;
        if (rcvid > 0) {            /* we only expect pulses */
            MsgReply(rcvid, ENOSYS, NULL, 0);
            continue;
        }
        /* Account for coalesced timer expirations. */
        tick += 1 + timer_getoverrun(timerid);
        uint64_t release = start_cyc + tick * tick_cyc;

        hr   = walk(hr,   3, 600, 1100);
        flow = walk(flow, 5, 1000, 1500);
        int32_t hr_v = hr, flow_v = flow;
        if (tick % HR_EXCURSION_TICK == 0)   hr_v   = 1280;  /* 128 bpm */
        if (tick % FLOW_EXCURSION_TICK == 0) flow_v = 0;     /* occlusion */
        send_sample(sup, VG_SENSOR_HR,   seq[VG_SENSOR_HR]++,
                    release, tick_cyc, hr_v);
        send_sample(sup, VG_SENSOR_FLOW, seq[VG_SENSOR_FLOW]++,
                    release, tick_cyc, flow_v);

        if (tick % SPO2_EVERY == 0) {
            spo2 = walk(spo2, 1, 950, 1000);
            int32_t spo2_v = spo2;
            if (tick % SPO2_EXCURSION_TICK == 0) spo2_v = 880; /* 88 % */
            send_sample(sup, VG_SENSOR_SPO2, seq[VG_SENSOR_SPO2]++,
                        release, tick_cyc * SPO2_EVERY, spo2_v);
        }
    }
    return EXIT_SUCCESS;
}
