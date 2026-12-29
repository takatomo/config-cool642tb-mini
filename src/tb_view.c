/*
 * nakano 設定モジュール：トラックボールのセンサーの見え方（設定アプリの「センサーの見え方」の表示用）
 *
 *   tbq                 センサーの見え方の数値（前回の tbq 以降）
 *   tbframe             センサーの画像（22×22）を撮って、ここに置いておく
 *   tbframe get <先頭>  撮った画像を 80 画素ずつ返す
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>

#include "cfg_channel.h"

#if DT_NODE_EXISTS(DT_NODELABEL(trackball)) && DT_NODE_HAS_COMPAT(DT_NODELABEL(trackball), nakano_pmw3610)

#include <pmw3610_diag.h>

static const struct device *const trackball = DEVICE_DT_GET(DT_NODELABEL(trackball));

#define FRAME_CHUNK 80
static uint8_t frame[PMW3610_FRAME_PIXEL_COUNT];
static bool frame_valid;

int nakano_cfg_trackball_cmd(const char *cmd, char *reply, size_t size) {
    if (!strcmp(cmd, "tbq")) {
        struct pmw3610_quality q;
        pmw3610_diag_take_quality(trackball, &q);
        /* 画素の明るさ（読めなければ -1）。この命令はシステムのワークキューで動くので、
         * センサーの動きの読み取りと重ならない */
        uint8_t avg = 0, mx = 0, mn = 0;
        bool pix_ok = pmw3610_diag_read_pixels(trackball, &avg, &mx, &mn) == 0;
        snprintf(reply, size, "ok tbq %u %u %u %u %u %u %u %d %d %d %d", q.squal, q.shutter,
                 q.squal_min, q.squal_max, q.shutter_max, (unsigned)q.reads, (unsigned)q.dropped,
                 q.smart_state, pix_ok ? avg : -1, pix_ok ? mx : -1, pix_ok ? mn : -1);
        return 0;
    }
    if (!strcmp(cmd, "tbframe")) {
        int err = pmw3610_diag_capture_frame(trackball, frame);
        frame_valid = (err == 0);
        snprintf(reply, size, err ? "err tbframe %d" : "ok tbframe %d",
                 err ? err : PMW3610_FRAME_PIXEL_COUNT);
        return 0;
    }
    if (!strncmp(cmd, "tbframe get ", 12)) {
        int off = atoi(cmd + 12);
        if (!frame_valid || off < 0 || off >= PMW3610_FRAME_PIXEL_COUNT) {
            snprintf(reply, size, "err tbframe get");
            return 0;
        }
        int n = MIN(FRAME_CHUNK, PMW3610_FRAME_PIXEL_COUNT - off);
        int w = snprintf(reply, size, "ok tbframe %d ", off);
        for (int i = 0; i < n && w + 2 < (int)size; i++) {
            w += snprintf(reply + w, size - w, "%02x", frame[off + i]);
        }
        return 0;
    }
    return -ENOENT;
}

#else

int nakano_cfg_trackball_cmd(const char *cmd, char *reply, size_t size) { return -ENOENT; }

#endif
