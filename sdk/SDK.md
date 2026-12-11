# S5 Unlocker Plugin SDK (API v1.1)

Build and run custom `.S5P` plugins on the **Panasonic Lumix DC-S5 / DC-S5D (FW 2.9)** with **S5 Unlocker v2.5 (Always On Mode)** (or v2.4) — strictly in volatile RAM, with zero flash writes and zero raw firmware addresses in your plugin code. *(Plugins do not work in Temporary Mode.)*

---

## How It Works

1. On boot, S5 Unlocker v2.5 loads `S5U.BIN` (the Stage-1 loader) from the root of your SD card (`Slot 2` first, then `Slot 1`), which chainloads `S5PLUG/S5UCORE.BIN` (the API v1.1 runtime) with **no camera reflash**.
2. `S5UCORE.BIN` scans `S5PLUG/` for `.S5P` plugins, verifies each file's magic, ABI version, CRC-32, capability conflicts, and relocations, then loads them into a **64 KiB volatile RAM arena** (up to **8 plugins** simultaneously).
3. Your plugin's `s5p_plugin_init(const s5p_host_api_t *api, s5p_hooks_t *out_hooks)` registers callbacks and uses only the versioned `api` function table.
4. Deleting `S5U.BIN` or `S5PLUG/` from the SD card and rebooting always restores 100% stock camera behavior.

---

## Quick Start (Build a `.S5P` in 1 Command)

Requirements: macOS with Xcode Command Line Tools (`xcrun clang` + `xcrun ld`) and `python3` (stdlib only).

```bash
# Live Synchro Scan (API v1.1)
python3 pack_s5p.py examples/synchro.c --name synchro --flags 0x11 --out SYNCHRO.S5P

# 1-Tap False Color (API v1.0)
python3 pack_s5p.py examples/falseclr.c --name falseclr --flags 0x40 --out FALSECLR.S5P

# Gyroflow IMU Logger (API v1.0)
python3 pack_s5p.py examples/gyroflow.c --name gyroflow --flags 0x02 --out GYROFLOW.S5P

# Manual Dual Native ISO Lock (API v1.1)
python3 pack_s5p.py examples/dualiso.c --name dualiso --flags 0x80 --out DUALISO.S5P
```

Drop your `.S5P` file into `S5PLUG/` on your SD card (alongside `S5U.BIN` and `S5PLUG/S5UCORE.BIN`), add its filename to `S5PLUG/LIST.TXT`, and cold-boot the camera.

### Loading Plugins (`S5PLUG/LIST.TXT`)
`S5UCORE.BIN` supports two modes (up to **8 plugins** loaded simultaneously):
- **Custom manifest (`S5PLUG/LIST.TXT`):** Name your plugins anything (e.g., `GYROFLOW.S5P`, `FALSECLR.S5P`, `SYNCHRO.S5P`, `MY_TOOL.S5P`), one filename per line. Blank lines and `#` / `;` comments are ignored, so users can toggle any plugin on/off by adding `#` in front of its line.
- **Zero-config fallback (no `LIST.TXT`):** Automatically loads built-in names (`GYROFLOW.S5P`, `FALSECLR.S5P`, `SYNCHRO.S5P`, `DUALISO.S5P`, plus `CUSTOM1.S5P`–`CUSTOM4.S5P`).

---

## API v1.1 Capabilities (`s5p_abi.h`)

### Lifecycle & Overlay Hooks (`s5p_hooks_t`)
- `on_standby_tick(info)` — Called at ~50 Hz while idle in standby.
- `on_rec_start(info)` — Called once when video recording starts.
- `on_rec_frame(frame_idx)` — Called at ~50 Hz during recording (safe for draining IMU samples or live parameter updates).
- `on_rec_stop(info)` — Called once when video recording stops (safe for flushing sidecar files to SD).
- `on_osd_paint(osd, info)` *(v1.1)* — Synchronous flicker-free 512x384 8-bit CLUT overlay callback (visible LCD viewport ~360 px wide; `0` = transparent, `1` = dark, `2` = white; auto-gated off in Menus & Playback).

### Host Services (`s5p_host_api_t`)
- **Config files:** `cfg_read_int("MYPLUG.TXT", "key", &val)` — Reads simple `key=value` integers from `S5PLUG/`.
- **Sidecar writer:** `sidecar_open(clip_path, "ext")` / `sidecar_write_async(...)` / `sidecar_close(...)` — Buffers in DRAM during recording (up to 30 min) and writes next to the recorded `.MOV`/`.MP4` after clip stop.
- **500 Hz IMU stream:** `get_imu_sample(gyro, accel, &ts_us)` — 100% passive shadow reader (zero interference with IBIS/OIS).
- **View Assist & LUTs:** `get_view_assist`, `set_view_assist`, `hw_lut_load` — Control LCD View Assist hooks and load `.VLT` LUTs into hardware display RAM.
- **Clip info:** `get_clip_info(&info)` — Read `is_recording`, `photo_style`, active `qid`, and exact `fps_num` / `fps_den` *(v1.1)*.
- **Live Synchro Scan *(v1.1)*:** `set_shutter_synchro(target_dhz)` — Fine shutter override in `0.1 Hz` steps (`603` = `60.3 Hz`, `0` = stock); automatically enforces single-frame cadence during active recording.
- **Exposure & Dial State *(v1.1)*:** `get_exposure_info(&ex)` — Active ISO, shutter Tv, aperture Av, mode dial, `ss_gain_mode` (`SEC/ISO`, `ANGLE/ISO`, `SEC/dB`), and instant UI shutter/angle dial values.
- **Lens Telemetry *(v1.1)*:** `get_lens_info(&focal_mm10, &fnum10, &focus_pos)` — Live focal length, aperture, and focus position.
- **Manual Dual Native ISO *(v1.1)*:** `set_dual_iso(rec_mode, lv_mode)` / `get_dual_iso(...)` — Lock Low (LCG) or High (HCG) native ISO circuit (`0=AUTO`, `1=LOW`, `2=HIGH`).
- **System Health & Audio *(v1.1)*:** `get_system_health(&h)` (CMOS & body temperatures in `0.1 C`, battery mV, 1 ms tick) and `get_audio_levels(&a)` (live & peak L/R dBFS).

---

## Platform Limits & Safety Rules

- **Volatile RAM only:** Plugins cannot write to camera flash or NVRAM.
- **Freestanding C:** No `libc`, no `malloc`, no floating-point or division library dependencies (`__aeabi_uidiv`); keep stack usage small.
- **Shared 64 KiB arena (v1.1 Stage-2):** All loaded plugins share the 64 KiB arena (up to 8 plugins).
- **Exclusive capabilities:** Hardware resources (`S5P_CAP_VIEW_ASSIST`, `S5P_CAP_SHUTTER_TG`, `S5P_CAP_DUAL_ISO`, `S5P_CAP_HW_LUT`, etc.) can only be claimed by one plugin at a time; conflicting plugins are cleanly skipped.
- **Hardware walls (DC-S5 silicon):**
  - No 3D LUTs baked into recorded video (the S5's 3D LUT engine is display-only).
  - Electronic lens focus drive is not exposed in API v1.1.

Want a new safe capability exposed in `s5p_host_api_t`? Open a GitHub Issue describing your plugin idea and the API call you need.

## Third-Party Plugins

The S5 Unlocker SDK is open for anyone to build and share their own `.S5P` plugins on their own repositories. To keep S5 Unlocker lean and verified, this repository only ships and maintains official plugins — third-party plugins are not reviewed, hosted, or listed here.

