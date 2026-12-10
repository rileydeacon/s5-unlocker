# S5 Unlocker Plugin SDK (API v1)

Build and run custom `.S5P` plugins on the **Panasonic Lumix DC-S5 / DC-S5D (FW 2.9)** with **S5 Unlocker v2.4+ (Always On Mode)** — strictly in volatile RAM, with zero flash writes and zero raw firmware addresses in your plugin code. *(Plugins do not work in Temporary Mode.)*

---

## How It Works

1. On boot, S5 Unlocker v2.4 loads `S5U.BIN` (the host runtime) from the root of your SD card (`Slot 2` first, then `Slot 1`).
2. `S5U.BIN` scans `S5PLUG/` for `.S5P` plugins, verifies each file's magic, ABI version, CRC-32, capability conflicts, and relocations, then loads them into a **116 KiB volatile RAM arena** (up to **8 plugins** simultaneously).
3. Your plugin's `s5p_plugin_init(const s5p_host_api_t *api, s5p_hooks_t *out_hooks)` registers callbacks and uses only the versioned `api` function table.
4. Deleting `S5U.BIN` or `S5PLUG/` from the SD card and rebooting always restores 100% stock camera behavior.

---

## Quick Start (Build a `.S5P` in 1 Command)

Requirements: macOS with Xcode Command Line Tools (`xcrun clang` + `xcrun ld`) and `python3` (stdlib only).

```bash
# Compile and pack into a CRC-verified .S5P binary in 1 command
python3 pack_s5p.py examples/falseclr.c --name falseclr --flags 0x40 --out FALSECLR.S5P
```

Or build the Gyroflow example:

```bash
python3 pack_s5p.py examples/gyroflow.c --name gyroflow --flags 0x02 --out GYROFLOW.S5P
```

Drop your `.S5P` file into `S5PLUG/` on your SD card (alongside `S5U.BIN`), add its filename to `S5PLUG/LIST.TXT`, and cold-boot the camera.

### Loading Plugins (`S5PLUG/LIST.TXT`)
`S5U.BIN` supports two modes (up to **8 plugins** loaded simultaneously):
- **Custom manifest (`S5PLUG/LIST.TXT`):** Name your plugins anything (e.g., `GYROFLOW.S5P`, `FALSECLR.S5P`, `MY_COOL_TOOL.S5P`) — one filename per line. Blank lines and `#` / `;` comments are ignored, so users can toggle any plugin on/off by adding `#` in front of its line.
- **Zero-config fallback (no `LIST.TXT`):** Automatically loads built-in names (`GYROFLOW.S5P`, `FALSECLR.S5P`, plus `CUSTOM1.S5P`–`CUSTOM4.S5P`).

---

## API v1 Capabilities (`s5p_abi.h`)

### Lifecycle Hooks (`s5p_hooks_t`)
- `on_standby_tick(info)` — Called at ~50 Hz while idle in standby (safe for SD reads & state updates).
- `on_rec_start(info)` — Called once when video recording starts.
- `on_rec_frame(frame_idx)` — Called at ~50 Hz during recording (safe for draining IMU samples into RAM).
- `on_rec_stop(info)` — Called once when video recording stops (safe for flushing sidecar files to SD).

### Host Services (`s5p_host_api_t`)
- **Config files:** `cfg_read_int("MYPLUG.TXT", "key", &val)` — Reads simple `key=value` integers from `S5PLUG/`.
- **Sidecar writer:** `sidecar_open(clip_path, "ext")` / `sidecar_write_async(...)` / `sidecar_close(...)` — Buffers in DRAM during recording and writes next to the recorded `.MOV`/`.MP4` after clip stop.
- **500 Hz IMU stream:** `get_imu_sample(gyro, accel, &ts_us)` — 100% passive shadow reader (zero interference with IBIS/OIS).
- **View Assist & LUTs:** `get_view_assist`, `set_view_assist`, `hw_lut_load` — Control LCD View Assist hooks and load `.VLT` LUTs into hardware display RAM.
- **Clip info:** `get_clip_info(&info)` — Read `is_recording` and active `photo_style`.

---

## Platform Limits & Safety Rules

- **Volatile RAM only:** Plugins cannot write to camera flash or NVRAM.
- **Freestanding C:** No `libc`, no `malloc`, no floating-point library dependencies; keep stack usage small.
- **Shared 116 KiB arena:** All loaded plugins share the 116 KiB arena (max 96 KiB per plugin).
- **Exclusive capabilities:** Hardware resources (`S5P_CAP_VIEW_ASSIST`, `S5P_CAP_HW_LUT`, etc.) can only be claimed by one plugin at a time; conflicting plugins are cleanly skipped.
- **Hardware walls (DC-S5 silicon):**
  - No 3D LUTs baked into recorded video (the S5's 3D LUT engine is display-only).
  - Custom OSD drawing, electronic lens focus drive, and shutter/AF overrides are not yet exposed in API v1.

Want a new safe capability exposed in `s5p_host_api_t` (e.g., lens focal length, Dual Native ISO, or OSD overlay)? Open a GitHub Issue describing your plugin idea and the API call you need.
