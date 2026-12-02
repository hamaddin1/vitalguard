/*
 * supervisor.c — VitalGuard control core.
 *
 * A QNX native message-passing server (name_attach + MsgReceive) running
 * its receive/process thread at high FIFO priority. For every sensor
 * sample it:
 *   - measures release->processed latency against the sample's deadline
 *     (ClockCycles() accounting; a sample processed after its deadline
 *     increments the miss counter),
 *   - validates the value against physiological limits,
 *   - on a violation, raises an alarm by sending a pulse to alarm_mgr
 *     (MsgSendPulse on a name_open connection).
 *
 * Shared state is guarded by a mutex created with PTHREAD_PRIO_INHERIT,
 * so a low-priority thread holding the state can never indefinitely
 * block the control thread (priority inheritance). A dashboard thread
 * snapshots the state once per second and prints one status line.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>

#include "vg_common.h"

static vg_status_t      g_status;
static pthread_mutex_t  g_lock;             /* PTHREAD_PRIO_INHERIT */
static uint64_t         g_start_cyc;
static int              g_alarm_coid = -1;  /* lazy name_open to alarm_mgr */

static void set_my_priority(int prio)
{
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = prio;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0)
        fprintf(stderr, "[supervisor] warning: could not set priority %d\n", prio);
}

static int value_out_of_range(int sensor, int32_t v)
{
    switch (sensor) {
    case VG_SENSOR_HR:   return v < VG_HR_LOW_X10   || v > VG_HR_HIGH_X10;
    case VG_SENSOR_SPO2: return v < VG_SPO2_LOW_X10;
    case VG_SENSOR_FLOW: return v < VG_FLOW_LOW_X10 || v > VG_FLOW_HIGH_X10;
    default:             return 0;
    }
}

static void raise_alarm(const vg_sample_t *s, uint64_t now_cyc)
{
    if (g_alarm_coid < 0)
        g_alarm_coid = name_open(VG_NAME_ALARM_MGR, 0);
    if (g_alarm_coid >= 0) {
        MsgSendPulse(g_alarm_coid, VG_PRIO_ALARM_RX, VG_PULSE_ALARM, s->sensor);
    }
    g_status.alarms++;
    g_status.last_alarm_sensor     = s->sensor;
    g_status.last_alarm_value_x10  = s->value_x10;
    g_status.last_alarm_cyc        = now_cyc;
}

static void process_sample(const vg_sample_t *s)
{
    uint64_t now_cyc = ClockCycles();
    uint64_t lat_ns  = vg_cyc_to_ns(now_cyc - s->release_cyc);

    pthread_mutex_lock(&g_lock);
    g_status.samples++;
    if (s->sensor < VG_NUM_SENSORS) {
        g_status.last_value_x10[s->sensor] = s->value_x10;
        g_status.seen[s->sensor] = 1;
    }
    if (now_cyc > s->deadline_cyc)
        g_status.misses++;
    if (g_status.samples == 1 || lat_ns < g_status.lat_min_ns)
        g_status.lat_min_ns = lat_ns;
    if (lat_ns > g_status.lat_max_ns)
        g_status.lat_max_ns = lat_ns;
    /* Running average without floating point. */
    g_status.lat_avg_ns += (int64_t)(lat_ns - g_status.lat_avg_ns) /
                           (int64_t)g_status.samples;
    g_status.jitter_peak_ns = g_status.lat_max_ns - g_status.lat_min_ns;
    if (value_out_of_range(s->sensor, s->value_x10))
        raise_alarm(s, now_cyc);
    pthread_mutex_unlock(&g_lock);
}

static void fill_status(vg_status_t *out)
{
    pthread_mutex_lock(&g_lock);
    *out = g_status;
    pthread_mutex_unlock(&g_lock);
    out->uptime_s = vg_cyc_to_ns(ClockCycles() - g_start_cyc) / 1000000000ull;
}

/* Once per second: one dashboard line on the console (serial in QEMU). */
static void *dashboard_thread(void *arg)
{
    (void)arg;
    for (;;) {
        struct timespec ts = { 1, 0 };
        vg_status_t st;
        nanosleep(&ts, NULL);
        fill_status(&st);
        printf("[supervisor] t=%" PRIu64 "s samples=%" PRIu64
               " miss=%" PRIu64
               " lat avg=%" PRIu64 "us max=%" PRIu64 "us jit=%" PRIu64 "us"
               " HR=%d.%d SpO2=%d.%d FLOW=%d.%d alarms=%" PRIu32 "\n",
               st.uptime_s, st.samples, st.misses,
               st.lat_avg_ns / 1000, st.lat_max_ns / 1000,
               st.jitter_peak_ns / 1000,
               st.last_value_x10[VG_SENSOR_HR] / 10,
               abs(st.last_value_x10[VG_SENSOR_HR]) % 10,
               st.last_value_x10[VG_SENSOR_SPO2] / 10,
               abs(st.last_value_x10[VG_SENSOR_SPO2]) % 10,
               st.last_value_x10[VG_SENSOR_FLOW] / 10,
               abs(st.last_value_x10[VG_SENSOR_FLOW]) % 10,
               st.alarms);
        fflush(stdout);
    }
    return NULL;
}

int main(void)
{
    name_attach_t *attach;
    pthread_mutexattr_t mattr;
    pthread_t dash;
    union {
        vg_sample_t     sample;
        vg_get_status_t get_status;
        uint16_t        type;
    } msg;
    vg_reply_t reply;

    set_my_priority(VG_PRIO_SUPERVISOR);

    pthread_mutexattr_init(&mattr);
    pthread_mutexattr_setprotocol(&mattr, PTHREAD_PRIO_INHERIT);
    pthread_mutex_init(&g_lock, &mattr);

    memset(&g_status, 0, sizeof(g_status));
    g_status.last_alarm_sensor = -1;
    g_start_cyc = ClockCycles();

    attach = name_attach(NULL, VG_NAME_SUPERVISOR, 0);
    if (attach == NULL) {
        fprintf(stderr, "[supervisor] name_attach failed: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }

    pthread_create(&dash, NULL, dashboard_thread, NULL);

    printf("[supervisor] up: name=%s prio=%d (FIFO), waiting for samples\n",
           VG_NAME_SUPERVISOR, VG_PRIO_SUPERVISOR);
    fflush(stdout);

    for (;;) {
        int rcvid = MsgReceive(attach->chid, &msg, sizeof(msg), NULL);
        if (rcvid < 0)
            continue;
        if (rcvid == 0)
            continue;               /* stray pulse: none expected here */

        switch (msg.type) {
        case VG_MSG_SAMPLE:
            process_sample(&msg.sample);
            reply.code = 0;
            MsgReply(rcvid, 0, &reply, sizeof(reply));
            break;
        case VG_MSG_GET_STATUS: {
            vg_status_t st;
            fill_status(&st);
            MsgReply(rcvid, 0, &st, sizeof(st));
            break;
        }
        default:
            MsgReply(rcvid, ENOSYS, NULL, 0);
            break;
        }
    }
    return EXIT_SUCCESS;
}
