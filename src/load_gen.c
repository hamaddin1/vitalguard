/*
 * load_gen.c — VitalGuard toggleable low-priority CPU hog.
 *
 * The demo's stressor: spinner threads at the lowest FIFO priority burn
 * CPU while the supervisor's control loop (priority 50) must hold its
 * deadlines. Because QNX scheduling is strictly priority-based, the hog
 * starves and the control loop's period stays bounded — the relative
 * determinism claim the demo makes (absolute numbers under QEMU/TCG are
 * emulation-relative; see README).
 *
 * Control: a name_attach channel ("vitalguard/load_gen") accepts
 * VG_MSG_LOAD_SET messages (see vgctl). For the demo the hog switches
 * itself ON a few seconds after boot so the serial log shows the
 * supervisor's statistics before and after the load starts.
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

#include "vg_common.h"

#define SPINNERS        2
#define AUTO_ON_DELAY_S 5

static volatile int g_enabled = 0;

static void *spinner_thread(void *arg)
{
    struct sched_param sp;
    volatile uint64_t x = (uint64_t)(uintptr_t)arg + 1;

    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = VG_PRIO_LOAD_SPIN;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    for (;;) {
        if (g_enabled) {
            /* Burn a slice, then yield briefly so the toggle stays
             * responsive even on a single free core. */
            uint64_t i;
            for (i = 0; i < 2000000ull; i++)
                x = x * 2862933555777941757ull + 3037000493ull;
        } else {
            struct timespec ts = { 0, 50 * 1000 * 1000 };
            nanosleep(&ts, NULL);
        }
    }
    (void)x;
    return NULL;
}

int main(void)
{
    name_attach_t *attach;
    pthread_t spin[SPINNERS];
    struct sched_param sp;
    int i, announced = 0;
    time_t start = time(NULL);
    union {
        vg_load_set_t set;
        uint16_t      type;
    } msg;
    vg_reply_t reply;

    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = VG_PRIO_LOAD_CTL;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    for (i = 0; i < SPINNERS; i++)
        pthread_create(&spin[i], NULL, spinner_thread, (void *)(uintptr_t)i);

    attach = name_attach(NULL, VG_NAME_LOAD_GEN, 0);
    if (attach == NULL) {
        fprintf(stderr, "[load_gen] name_attach failed: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }
    printf("[load_gen] up: %d spinner threads at prio=%d, hog OFF (auto-on in %d s, or use vgctl)\n",
           SPINNERS, VG_PRIO_LOAD_SPIN, AUTO_ON_DELAY_S);
    fflush(stdout);

    for (;;) {
        /* Poll with short receives using a timerfd-style approach:
         * MsgReceive with a timeout via TimerTimeout. */
        uint64_t timeout_ns = 250ull * 1000 * 1000;
        int rcvid;
        TimerTimeout(CLOCK_REALTIME, _NTO_TIMEOUT_RECEIVE, NULL, &timeout_ns, NULL);
        rcvid = MsgReceive(attach->chid, &msg, sizeof(msg), NULL);
        if (rcvid > 0) {
            if (msg.type == VG_MSG_LOAD_SET) {
                g_enabled = msg.set.enable ? 1 : 0;
                printf("[load_gen] hog %s (vgctl)\n", g_enabled ? "ON" : "OFF");
                fflush(stdout);
                reply.code = 0;
                MsgReply(rcvid, 0, &reply, sizeof(reply));
            } else {
                MsgReply(rcvid, ENOSYS, NULL, 0);
            }
            continue;
        }
        if (!announced && !g_enabled &&
            time(NULL) - start >= AUTO_ON_DELAY_S) {
            g_enabled = 1;
            announced = 1;
            printf("[load_gen] hog ON (auto): supervisor deadlines must hold\n");
            fflush(stdout);
        }
    }
    return EXIT_SUCCESS;
}
