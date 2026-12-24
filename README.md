![S5 Unlocker v3.1](s5_unlocker_v31_hero_aaf6400b.png)

**[Leave a tip ↗](https://buy.stripe.com/5kQ7sMebI3HNfgSfFxgjC00)** · **[Open in Chrome (v3.1.1)](https://rileydeacon.github.io/s5-unlocker/)** · **[Plugins & SDK](https://rileydeacon.github.io/s5-unlocker/#customize)** · **[Troubleshooting & FAQ](https://rileydeacon.github.io/s5-unlocker/#help)**

**S5 Unlocker** is a free, open-source WebUSB tool that unlocks hidden modes and features on the **original Panasonic Lumix DC-S5 and DC-S5D (Firmware 2.9)**.

Key features include **6K Open Gate**, **3K Open Gate (24p / 25p / 48p / 50p / 60p)**, **Full-Width CinemaScope**, **0% NR & Sharpening**, **1.65x & 1.25x Anamorphic De-Squeeze**, **400M ALL-I**, and **unlimited recording**.

> *S5 Unlocker is an unofficial open-source tool, not affiliated with, sponsored, or endorsed by Panasonic. It supports only the original Lumix DC-S5 and DC-S5D on Firmware 2.9 and is provided as-is under the [MIT License](LICENSE) — use at your own risk.*

## How it Connects
S5 Unlocker connects to the camera via USB-C in Chrome or Edge on a Mac, Windows, Linux or Android device. For offline use, [download the 3.1.1 ZIP](https://rileydeacon.github.io/s5-unlocker/S5-Unlocker-3.1.1.zip), extract it and open `index.html` in Chrome.

**3.1.1 card update.** Already on 3.1 with Always On and SD support? Back up your card. Replace only S5UCORE.BIN and ARIA.S5P inside S5PLUG. Keep the folder, settings and saved looks. No camera reinstall is needed. If you already have E15, the camera files are identical.

**Upgrading from 3.0?** Choose **Update or change setup** and select every mode you want to keep. This installs the 3K Open Gate 24p MF Assist fix. Back up your card, then follow the [3.1.1 plugin setup guide](https://rileydeacon.github.io/s5-unlocker/downloads/) for the new pack and four camera settings.

## Install Modes
**Temporary Mode** works only in temporary RAM and will disappear upon battery removal, battery depletion or after long periods of time powered off.

**Always On Mode** installs a small helper in empty flash memory so your modes automatically re-apply after a cold boot. You can remove it using S5 Unlocker at any time.

## Feature List

| Feature | Details |
| --- | --- |
| **6K Open Gate**<br>*Full Sensor 3:2, 10-bit 4:2:0 HEVC* | Record in full 6K resolution or downsample in-camera before HEVC compression to 4.6K, 4.2K, 3.84K or 2.88K. Record at 23.98p, 24.00p or 25.00p with selectable HEVC bitrates of 200M, 150M, 100M or 72M. |
| **3K Open Gate @ 24p–60p**<br>*Full Sensor 3:2, 10-bit 4:2:0 HEVC* | Record the full sensor via 2x2 pixel binning (~2x faster rolling shutter) at 24.00p, 48.00p & 59.94p (NTSC) or 25.00p & 50.00p (PAL) with selectable bitrates (200M, 150M, 100M or 72M). |
| **Unlimited Recording Time in All Modes** | Removes Panasonic's fixed 30-minute recording timer across every mode (thermal protection still applies). |
| **0% Noise Reduction & Sharpening**<br>*V-Log + Global 3D NR* | Turn off hidden V-Log noise reduction & sharpening (at `0` = completely off; raise to `+0.5..+10` anytime for stock) and hardware 3D temporal NR globally for a more organic, film-like texture. |
| **6K CinemaScope**<br>*Full Width 2.4:1, 10-bit 4:2:0 HEVC* | Record in widescreen (6K, 4K, 3.8K or 2.88K) and downsample in-camera before HEVC compression at 23.98p, 24.00p or 25.00p with selectable bitrates and native 2.4:1 live-view letterboxing. |
| **4K CinemaScope High-FPS**<br>*Full Width 2.4:1, 10-bit 4:2:0 HEVC* | Record in high-FPS widescreen at 48.00p (NTSC, 4096×1664) or 50.00p (PAL, 3840×1664) with selectable bitrates and native 2.4:1 live-view letterboxing. |
| **1.65x & 1.25x Anamorphic De-Squeeze**<br>*In-Camera Live View Display* | Unlocks Panasonic's built-in **1.65x** and **1.25x** anamorphic display de-squeeze options alongside the stock ratios (enabled automatically). |
| **10-bit 4:2:2 1080p S&Q Slow-Motion**<br>*NTSC Only* | Upgrades all 1080p 23.98p S&Q modes to 10-bit 4:2:2.<br>*Note: the menu badge will still show 8-bit 4:2:0.* |
| **ALL-I Recording**<br>*NTSC Only* | Record All-Intra C4K, 4K UHD, 4K 4:3 Anamorphic (400M) and 1080p (200M) at 24.00p, 23.98p, 29.97p and 59.94p. 400M options require V60/V90 cards for sustained recording. |
| **Additional Features** | • True 24.00p C4K, 4K UHD & 4K Anamorphic 4:3 (150M 10-bit 4:2:2, NTSC)<br>• Super35 4K UHD 48.00p (APS-C, 200M/150M/100M/72M 10-bit 4:2:0 HEVC)<br>• Force HDMI Output to 1080p |

> *Note that in PAL, CinemaScope 50p uses the `4K 50p` slot and CinemaScope 25p uses the `5.9K 25p` slot in the Rec Quality menu.*

## S5 plugins and open SDK

After each cold boot, including a battery swap, open Menu → Video → Rec Quality once with the plugin card inserted. Return to standby. You can leave the recording mode unchanged. If LCD View Assist only switches between Vlog_709 and plain log, start the plugins this way first. Leave HDMI View Assist as it is.

Use Always On with SD support. Keep the core and all five plugins from the [3.1.1 pack](https://rileydeacon.github.io/s5-unlocker/downloads/S5-Plugin-Pack.zip) together.

* **Synchro Scan** lets you trim shutter frequency in 0.1 Hz steps. Use ANGLE/ISO, set Fn2 to **Off (Disable Press and Hold)**, then hold Fn2 and turn the top rear dial in standby. Wait for the Hz badge after switching modes.
* **Gyroflow** logs motion alongside your clips. For Gyroflow, turn off in-body stabilization (IBIS), lens stabilization and electronic stabilization before recording. The motion log omits those corrections. If the matching `.gcsv` is missing, check `S5PLUG` for `GYRO_####.gcsv`. Check timing and coverage on long takes.
* **ARIA Log** uses My Photo Style 1. Reset that slot, set its base to V-Log and press DISP / Save. Regular V-Log remains available.
* **False Colour** cycles the LCD through monitoring, a false colour exposure guide and plain log. Load `ARIA_FC.VLT` for ARIA or `VLOG_FC.VLT` for V-Log into SET4. Select Vlog_709 or SET1–3 for monitoring.
* **AREA 14** loads saved looks in camera. The camera plugin and protocol are free under the MIT license. The optional [desktop editor](https://rileydeacon.github.io/s5-unlocker/#area14) includes Print 709 and a lifetime offline license for Apple Silicon Macs and Windows x64 (unsigned Beta).

### Build the camera plugins

Read the [3.1 SDK guide](sdk/SDK_3_1.md) and [plugin examples](source/v3/plugins/). The [ABI header](sdk/s5p_abi.h) includes extensions through 1.3. The matched AREA 14 preview protocol is 0x0109.

From the repository root on macOS with Xcode Command Line Tools, run `python3 -B source/build.py`. To pack a single plugin, specify its output path explicitly.

```sh
python3 -B sdk/pack_s5p.py source/v3/plugins/synchro.c --name synchro --flags 0x11 --out SYNCHRO.S5P
```

[Earlier SDK and examples](https://github.com/rileydeacon/s5-unlocker/tree/v3.0/sdk) · [Previous releases](https://github.com/rileydeacon/s5-unlocker/releases)

## Shooting Tips & Unlock Quirks
* Not all mode icons update to reflect the true recording format—this is a known and accepted quirk. Go to **Menu → Video → Rec Quality** and read the text detail under each mode to confirm your recording mode.
* When recording in lower custom bit rates the remaining time counter still estimates 200M but will tick down proportionally slower as you film, relative to your chosen bit rate.
* Any modes above 200M will require V60 or V90 cards for sustained recording.

> **Note:** If you are using temporary install mode and leave the camera set to an unlocked mode (e.g., 6K Open Gate) when removing the battery, you may see an empty Rec Quality screen after the cold boot. If this happens, enter live view, press Q and select a new Rec Quality mode via the touch screen. If that does not work, use the Reset Rec Settings in the Setup menu.

### Rolling Shutter Speeds

| Mode                                   |          Readout |
| -------------------------------------- | ---------------: |
| **Open Gate 23.98p**                   |      **30.9 ms** |
| **Open Gate True 24.00p / PAL 25p**    |      **26.5 ms** |
| **3K Open Gate 24.00p / 25.00p (PAL)** |     **~15.5 ms** |
| **3K Open Gate 48.00p**                |      **14.8 ms** |
| **3K Open Gate 50.00p (PAL)**          |      **12.8 ms** |
| **3K Open Gate 59.94p**                |      **12.4 ms** |
| **CinemaScope 23.98p / 24.00p / 25p**  | **14.9–15.0 ms** |
| **CinemaScope High-FPS** *(48p / 50p)* | **15.0–15.5 ms** |

### BMCC 6K Matching LUTs
John Druzbik ([johndruzbik.com](https://johndruzbik.com/blog/five-camera-color-matrix-remapping/)) created a free set of BMCC 6K matching LUTs for use when matching the S5 to the BMCC 6K. Visit his website to view the comparisons and read about the LUT creation process.

## Credits & Links

An independent open-source project by [Riley Deacon](https://rileydeacon.com). Special thanks to **John Druzbik** ([johndruzbik.com](https://johndruzbik.com)) for contributing to 0% NR & Sharpening and **Shueib Dahir** for PAL testing.

[Open in Chrome (v3.1.1)](https://rileydeacon.github.io/s5-unlocker/) · [Plugins & SDK](https://rileydeacon.github.io/s5-unlocker/#customize) · [Troubleshooting & FAQ](https://rileydeacon.github.io/s5-unlocker/#help) · [Report an issue](https://github.com/rileydeacon/s5-unlocker/issues) · [Buy me a coffee](https://buy.stripe.com/5kQ7sMebI3HNfgSfFxgjC00)
