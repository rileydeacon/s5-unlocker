#ifndef S5P_ABI_H
#define S5P_ABI_H

#include <stddef.h>
#include <stdint.h>

#define S5P_MAGIC             0x31503553u /* "S5P1" */
#define S5P_ABI_VER           1u
#define S5P_API_MINOR_V10     0u
#define S5P_API_MINOR_V11     1u
#define S5P_MAX_PLUGINS       8u
#define S5P_MAX_PLUGIN_SIZE   (96u * 1024u)
#define S5P_NAME_MAX          16u
#define S5P_PATH_MAX          64u

/* Volatile RAM arena bounds for S5P plugins. */
#define S5P_HOST_BASE_ADDR    0x07EE7020u
#define S5P_ARENA_BASE_ADDR   0x07EE9000u
#define S5P_ARENA_LIMIT_ADDR  0x07F06000u
#define S5P_ARENA_SIZE        (S5P_ARENA_LIMIT_ADDR - S5P_ARENA_BASE_ADDR) /* 116 KiB (64 KiB on v1.1 Stage-2) */

/* Capability / resource ownership bitmask.
 * Shared capabilities may be claimed by multiple plugins simultaneously.
 * Exclusive capabilities may only be claimed by one loaded plugin at a time. */
#define S5P_CAP_OSD_PASSIVE   (1u << 0) /* Shared: passive 512x384 CLUT overlay */
#define S5P_CAP_REC_SIDECAR   (1u << 1) /* Shared: async SD sidecar writer */
#define S5P_CAP_HW_WFM        (1u << 2) /* Exclusive: hardware waveform overlay */
#define S5P_CAP_HW_LUT        (1u << 3) /* Exclusive: display 3D LUT slot */
#define S5P_CAP_SHUTTER_TG    (1u << 4) /* Exclusive: live shutter synchro scan */
#define S5P_CAP_FOCUS_DRIVE   (1u << 5) /* Exclusive: electronic focus motor drive */
#define S5P_CAP_VIEW_ASSIST   (1u << 6) /* Exclusive: LCD View Assist / False Color toggle */
#define S5P_CAP_DUAL_ISO      (1u << 7) /* Exclusive: Manual Dual Native ISO lock */

#define S5P_CAP_EXCLUSIVE_MASK \
    (S5P_CAP_HW_WFM | S5P_CAP_HW_LUT | S5P_CAP_SHUTTER_TG | S5P_CAP_FOCUS_DRIVE | S5P_CAP_VIEW_ASSIST | S5P_CAP_DUAL_ISO)

#define S5P_CAM_DC_S5_FW29    0x8012u
#define S5P_CAM_DC_S1H_FW28   0x8932u

enum s5p_status {
    S5P_OK              = 0,
    S5P_ERR_NO_FILE     = -1,
    S5P_ERR_BAD_HDR     = -2,
    S5P_ERR_BAD_ABI     = -3,
    S5P_ERR_BAD_SIZE    = -4,
    S5P_ERR_BAD_CRC     = -5,
    S5P_ERR_RELOC_OOB   = -6,
    S5P_ERR_CONFLICT    = -7,
    S5P_ERR_OOM         = -8,
    S5P_ERR_MAX_PLUGINS = -9,
    S5P_ERR_INIT_FAIL   = -10
};

/* On-SD binary header for *.S5P drop-in plugins (44 bytes, little-endian).
 * File layout:
 *   [0 .. 43]                                  s5p_header_t
 *   [44 .. 44 + reloc_count*2 - 1]             uint16_t word-offsets (offset = val * 4)
 *   [44 + reloc_count*2 .. +payload_size - 1]  ARMv7-R Thumb-2 payload (linked at 0x0)
 */
typedef struct __attribute__((packed)) {
    uint32_t magic;        /* S5P_MAGIC ("S5P1") */
    uint16_t abi_ver;      /* S5P_ABI_VER */
    uint16_t flags;        /* S5P_CAP_* bitmask */
    uint32_t payload_size; /* code + rodata + initialized data (4-byte aligned) */
    uint32_t bss_size;     /* zero-initialized RAM bytes after payload */
    uint32_t entry_off;    /* byte offset of s5p_init_fn inside payload (even) */
    uint32_t reloc_count;  /* count of uint16_t word-offsets following header */
    uint32_t crc32;        /* IEEE 802.3 CRC-32 over [relocs || payload] */
    char     name[S5P_NAME_MAX]; /* NUL-terminated short ID, e.g. "gyroflow" */
} s5p_header_t;

typedef struct {
    const char *clip_path;   /* e.g. "A:\\DCIM\\100_PANA\\P1118468.MOV" */
    uint16_t    qid;         /* active Rec Quality ID */
    uint16_t    width;
    uint16_t    height;
    uint16_t    reserved;
    uint32_t    fps_num;     /* e.g. 24000, 24, 25, 30000, 48, 60000 */
    uint32_t    fps_den;     /* e.g. 1001 or 1 */
    uint8_t     photo_style; /* active Photo Style ID (0x0A = V-Log) */
    uint8_t     is_recording;
    uint8_t     pad[2];
} s5p_clip_info_t;

typedef struct {
    uint8_t *fb;              /* 512x384 8-bit CLUT OSD surface (0 = transparent, 1 = dark, 2 = white; ~360 px visible) */
    uint16_t w;
    uint16_t h;
    uint16_t pitch;
    uint8_t  live_view_clean; /* 1 only in Live View (auto-hidden in Menus & Playback) */
    uint8_t  reserved;
} s5p_osd_t;

typedef struct {
    int16_t  cmos_temp_c10;  /* Sensor temperature in 0.1 deg C (e.g. 385 = 38.5 C) */
    int16_t  body1_temp_c10; /* Body temperature #1 in 0.1 deg C */
    int16_t  body2_temp_c10; /* Body temperature #2 in 0.1 deg C */
    uint16_t batt_mv;        /* Battery voltage in mV (e.g. 8230 = 8.23 V) */
    uint32_t tick_ms;        /* Monotonic 1 ms uptime tick */
} s5p_health_t;

typedef struct {
    int32_t l_dbfs;          /* Live left channel level in dBFS (-96..0) */
    int32_t r_dbfs;          /* Live right channel level in dBFS (-96..0) */
    int32_t peak_l_dbfs;     /* Peak-hold left channel level in dBFS */
    int32_t peak_r_dbfs;     /* Peak-hold right channel level in dBFS */
} s5p_audio_t;

typedef struct {
    uint16_t iso;               /* Active ISO (e.g. 640, 4000) */
    uint16_t shutter_tv_q88;    /* Live actual Q8.8 APEX Tv */
    uint16_t aperture_av_q88;   /* Active Q8.8 APEX Av */
    uint16_t qid;               /* Active video Rec Quality ID */
    uint16_t tg_hmax;           /* Active sensor HMAX */
    uint16_t tg_vmax;           /* Active sensor VMAX */
    uint16_t tg_shs1;           /* Active sensor shutter offset */
    uint8_t  mode_dial;         /* Shooting mode dial (0x12 = Creative Video) */
    uint8_t  ss_gain_mode;      /* SS/Gain Operation: 0=SEC/ISO, 1=ANGLE/ISO, 2=SEC/dB */
    uint16_t shutter_ui_tv_q88; /* Instant UI SEC shutter dial (Q8.8 APEX Tv) */
    uint16_t shutter_angle_q88; /* Instant UI ANGLE shutter dial in 0.01 deg (18000 = 180.0 deg) */
} s5p_exposure_t;

typedef struct {
    uint32_t abi_ver;
    uint16_t camera_id;      /* e.g. S5P_CAM_DC_S5_FW29 (0x8012) */
    uint8_t  slot_drive;     /* 'B' (Slot 2) or 'A' (Slot 1) */
    uint8_t  api_minor;      /* 0 = API v1.0, 1 = API v1.1 (extended fields valid below) */

    /* Non-blocking SD config & sidecar helpers */
    int      (*cfg_read_int)(const char *cfg_name, const char *key, int32_t *out);
    int      (*sidecar_open)(const char *clip_path, const char *ext);
    int      (*sidecar_write_async)(int handle, const void *buf, uint32_t len);
    void     (*sidecar_close)(int handle);

    /* Camera state & hardware primitives (zero raw FW addresses in plugins) */
    void     (*get_clip_info)(s5p_clip_info_t *out);
    int      (*get_imu_sample)(int16_t gyro[3], int16_t accel[3], uint32_t *ts_us);
    int      (*get_lens_info)(uint16_t *focal_mm10, uint16_t *fnum10, uint32_t *focus_pos);
    void     (*hw_wfm_set)(uint32_t mode, uint16_t x, uint16_t y);
    int      (*hw_lut_load)(const char *vlt_path);
    int      (*focus_step)(int8_t dir_speed);
    int      (*get_view_assist)(uint8_t *lcd_on, uint8_t *lut_slot);
    int      (*set_view_assist)(uint8_t lcd_on, uint8_t lut_slot);

    /* API v1.1 extensions (valid when api_minor >= S5P_API_MINOR_V11) */
    int      (*set_dual_iso)(uint8_t rec_mode, uint8_t lv_mode); /* 0=AUTO, 1=LOW/LCG, 2=HIGH/HCG */
    int      (*get_dual_iso)(uint8_t *rec_circuit, uint8_t *lv_circuit, uint16_t *analog_gain);
    int      (*get_system_health)(s5p_health_t *out);
    int      (*get_audio_levels)(s5p_audio_t *out);
    int      (*set_shutter_synchro)(uint32_t target_dhz); /* 0=off, else 0.1 Hz (e.g. 603 = 60.3 Hz) */
    int      (*get_exposure_info)(s5p_exposure_t *out);
} s5p_host_api_t;

typedef struct {
    void (*on_standby_tick)(const s5p_clip_info_t *info);
    void (*on_rec_start)(const s5p_clip_info_t *info);
    void (*on_rec_frame)(uint32_t frame_idx);
    void (*on_rec_stop)(const s5p_clip_info_t *info);
    void (*on_osd_paint)(const s5p_osd_t *osd, const s5p_clip_info_t *info);
    void (*on_chord)(uint32_t btn_mask, const s5p_clip_info_t *info);
} s5p_hooks_t;

/* Every .S5P exports this single entry point; return 0 (S5P_OK) on success. */
typedef int (*s5p_init_fn)(const s5p_host_api_t *api, s5p_hooks_t *out_hooks);

#endif
