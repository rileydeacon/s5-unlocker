# S5 Unlocker 3.1 camera SDK

Run `python3 -B source/build.py` from the extracted folder on macOS with Xcode command line tools. The loader, core and five camera plugins land in `source/.build/v3/v11`. Use the matching manifest and monitoring LUTs from the plugin pack. The separate AREA 14 desktop app is sold independently.

See `s5p_abi.h` for the plugin API and `source/v3/plugins` for examples. The AREA14 camera plugin retains the BAYER filename prefix for saved looks. Use it with the corresponding core.

## Live preview and editable recall

The 544-byte B16L page uses protocol 0x0109. See `source/v3/core/live.h` for operations and result codes. Reject unknown versions, inactive slots and stale epochs. Preview and restore are temporary. Only save on explicit request. Result 6 means the outcome is uncertain. Read back before any further action.

SVA and SVB rotate by generation. Preserve both on upgrade. See `look_save.h` and `save_live.h` for validation. BSV2 saves hold a 512-byte compiled grade and 1024 bytes of editable data. Preserve unknown recipe contents. The newest valid save takes precedence over the matching BIN.
