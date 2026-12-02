/*
 * vgctl.c — VitalGuard control client.
 *
 *   vgctl load on|off     toggle the load_gen CPU hog
 *
 * Sends VG_MSG_LOAD_SET to load_gen's name_attach channel.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/dispatch.h>

#include "vg_common.h"

int main(int argc, char **argv)
{
    vg_load_set_t msg;
    vg_reply_t reply;
    int coid;

    if (argc != 3 || strcmp(argv[1], "load") != 0 ||
        (strcmp(argv[2], "on") != 0 && strcmp(argv[2], "off") != 0)) {
        fprintf(stderr, "usage: %s load on|off\n", argv[0]);
        return EXIT_FAILURE;
    }
    coid = name_open(VG_NAME_LOAD_GEN, 0);
    if (coid < 0) {
        fprintf(stderr, "vgctl: load_gen not found: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }
    memset(&msg, 0, sizeof(msg));
    msg.type   = VG_MSG_LOAD_SET;
    msg.enable = (strcmp(argv[2], "on") == 0) ? 1 : 0;
    if (MsgSend(coid, &msg, sizeof(msg), &reply, sizeof(reply)) < 0) {
        fprintf(stderr, "vgctl: MsgSend failed: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }
    printf("vgctl: load_gen hog -> %s\n", msg.enable ? "ON" : "OFF");
    return EXIT_SUCCESS;
}
