/* GYROFLOW.S5P — Zero-Menu Gyroflow .gcsv Sidecar Logger (S5 Plugins API v1)
 *
 * Drains the S5's 500.0 Hz IMU ring buffer (gyro + accel + 2,000 us monotonic
 * timebase) alongside each recorded clip as "<clip_stem>.gcsv" (or sequential
 * fallback if clip_path is NULL) using the host's sidecar writer.
 * Zero on-camera menu, zero raw firmware addresses, zero libc/libgcc.
 *
 * Calibrated FW 2.9 scales (host aligns gyro + accel into right-handed ENU XYZ):
 *   tscale = 0.000001        (microseconds; 500.0 Hz = 2,000 us/sample)
 *   gscale = 0.000571909489  (rad/s per LSB; raw udeg/s >> 15 = 0.032768 deg/s)
 *   ascale = 0.000061035156  (g per LSB; 1 / 16384, +/-2g 16-bit)
 *
 * Optional Slot 2 config: B:\S5PLUG\GYROFLOW.TXT
 *   enabled=1        (1 = active, 0 = paused without deleting file)
 *   orient_idx=0     (0=XYZ, 1=XZY, 2=YXZ, 3=YZX, 4=ZXY, 5=ZYX)
 */
#include "s5p_abi.h"

typedef struct {
    const s5p_host_api_t *api;
    int32_t               enabled;
    int32_t               orient_idx;
    int                   handle;
    uint32_t              t0_us;
    uint8_t               has_t0;
    uint8_t               pad[3];
} gyroflow_state_t;

static gyroflow_state_t g_st;

static const char *const k_orient[6] = {
    "XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX"
};

static uint32_t append_str(char *buf, uint32_t pos, uint32_t cap, const char *s) {
    for (uint32_t i = 0u; s[i] != '\0' && pos < cap; ++i) {
        buf[pos++] = s[i];
    }
    return pos;
}

static uint32_t append_ch(char *buf, uint32_t pos, uint32_t cap, char c) {
    if (pos < cap) {
        buf[pos++] = c;
    }
    return pos;
}

/* Division-free base-10 uint32 formatter (avoids libgcc __udivsi3 on ARMv7-R). */
static uint32_t append_u32(char *buf, uint32_t pos, uint32_t cap, uint32_t v) {
    static const uint32_t p10[10] = {
        1000000000u, 100000000u, 10000000u, 1000000u, 100000u,
        10000u, 1000u, 100u, 10u, 1u
    };
    int started = 0;
    for (uint32_t i = 0u; i < 10u; ++i) {
        uint32_t d = 0u;
        uint32_t step = p10[i];
        while (v >= step) {
            v -= step;
            d++;
        }
        if (d != 0u || started || i == 9u) {
            pos = append_ch(buf, pos, cap, (char)('0' + d));
            started = 1;
        }
    }
    return pos;
}

static uint32_t append_i32(char *buf, uint32_t pos, uint32_t cap, int32_t v) {
    uint32_t mag;
    if (v < 0) {
        pos = append_ch(buf, pos, cap, '-');
        mag = (uint32_t)(-(v + 1)) + 1u;
    } else {
        mag = (uint32_t)v;
    }
    return append_u32(buf, pos, cap, mag);
}

static void gyroflow_on_rec_start(const s5p_clip_info_t *info) {
    if (!g_st.enabled || g_st.api == NULL) {
        return;
    }
    if (g_st.api->sidecar_open == NULL || g_st.api->sidecar_write_async == NULL) {
        return;
    }
    if (g_st.handle >= 0 && g_st.api->sidecar_close != NULL) {
        g_st.api->sidecar_close(g_st.handle);
        g_st.handle = -1;
    }

    const char *clip_path = (info != NULL) ? info->clip_path : NULL;
    int h = g_st.api->sidecar_open(clip_path, "gcsv");
    if (h < 0) {
        return;
    }
    g_st.handle = h;
    g_st.has_t0 = 0u;
    g_st.t0_us = 0u;

    int32_t oi = g_st.orient_idx;
    if (oi < 0 || oi >= 6) {
        oi = 0;
    }

    char hdr[208];
    uint32_t n = 0u;
    n = append_str(hdr, n, sizeof(hdr), "GYROFLOW IMU LOG\n");
    n = append_str(hdr, n, sizeof(hdr), "version,1.3\n");
    n = append_str(hdr, n, sizeof(hdr), "id,Panasonic_DC-S5\n");
    n = append_str(hdr, n, sizeof(hdr), "orientation,");
    n = append_str(hdr, n, sizeof(hdr), k_orient[oi]);
    n = append_str(hdr, n, sizeof(hdr), "\n");
    n = append_str(hdr, n, sizeof(hdr), "note,S5_Unlocker_v3\n");
    n = append_str(hdr, n, sizeof(hdr), "tscale,0.000001\n");
    n = append_str(hdr, n, sizeof(hdr), "gscale,0.000571909489\n");
    n = append_str(hdr, n, sizeof(hdr), "ascale,0.000061035156\n");
    n = append_str(hdr, n, sizeof(hdr), "t,gx,gy,gz,ax,ay,az\n");

    g_st.api->sidecar_write_async(g_st.handle, hdr, n);
}

static void gyroflow_on_rec_frame(uint32_t frame_idx) {
    (void)frame_idx;
    if (g_st.handle < 0 || g_st.api == NULL || g_st.api->get_imu_sample == NULL) {
        return;
    }

    /* Drain up to 64 unread 500 Hz IMU samples per video frame, coalescing into
     * 256-byte chunks so the host sees 1-3 writes per frame instead of 1 per sample. */
    char batch[256];
    uint32_t bpos = 0u;

    for (uint32_t s = 0u; s < 64u; ++s) {
        int16_t gyro[3];
        int16_t accel[3];
        uint32_t ts_us = 0u;
        if (g_st.api->get_imu_sample(gyro, accel, &ts_us) != 0) {
            break;
        }
        if (!g_st.has_t0) {
            g_st.t0_us = ts_us;
            g_st.has_t0 = 1u;
        }
        uint32_t dt_us = ts_us - g_st.t0_us;

        if (bpos + 64u > sizeof(batch)) {
            g_st.api->sidecar_write_async(g_st.handle, batch, bpos);
            bpos = 0u;
        }

        bpos = append_u32(batch, bpos, sizeof(batch), dt_us);
        for (uint32_t i = 0u; i < 3u; ++i) {
            bpos = append_ch(batch, bpos, sizeof(batch), ',');
            bpos = append_i32(batch, bpos, sizeof(batch), (int32_t)gyro[i]);
        }
        for (uint32_t i = 0u; i < 3u; ++i) {
            bpos = append_ch(batch, bpos, sizeof(batch), ',');
            bpos = append_i32(batch, bpos, sizeof(batch), (int32_t)accel[i]);
        }
        bpos = append_ch(batch, bpos, sizeof(batch), '\n');
    }

    if (bpos > 0u) {
        g_st.api->sidecar_write_async(g_st.handle, batch, bpos);
    }
}

static void gyroflow_on_rec_stop(const s5p_clip_info_t *info) {
    (void)info;
    if (g_st.handle >= 0 && g_st.api != NULL && g_st.api->sidecar_close != NULL) {
        g_st.api->sidecar_close(g_st.handle);
    }
    g_st.handle = -1;
    g_st.has_t0 = 0u;
}

int s5p_plugin_init(const s5p_host_api_t *api, s5p_hooks_t *out_hooks) {
    if (api == NULL || out_hooks == NULL || api->abi_ver != S5P_ABI_VER) {
        return S5P_ERR_BAD_ABI;
    }
    g_st.api = api;
    g_st.enabled = 1;
    g_st.orient_idx = 0;
    g_st.handle = -1;
    g_st.has_t0 = 0u;
    g_st.t0_us = 0u;

    if (api->cfg_read_int != NULL) {
        int32_t v = 0;
        if (api->cfg_read_int("GYROFLOW.TXT", "enabled", &v) == 0) {
            g_st.enabled = (v != 0) ? 1 : 0;
        }
        if (api->cfg_read_int("GYROFLOW.TXT", "orient_idx", &v) == 0 && v >= 0 && v < 6) {
            g_st.orient_idx = v;
        }
    }

    out_hooks->on_rec_start = gyroflow_on_rec_start;
    out_hooks->on_rec_frame = gyroflow_on_rec_frame;
    out_hooks->on_rec_stop = gyroflow_on_rec_stop;
    return S5P_OK;
}
