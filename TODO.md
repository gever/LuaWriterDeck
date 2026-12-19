# LuaWriterDeck — TODO & Next Steps

## Completed So Far
- **Goal 1:** ESP-IDF v5.5.2 scaffold for `ESP32-S3-WROOM-1-N16R8` (16 MB Flash, 8 MB Octal PSRAM), 16 MB partition layout (`partitions.csv`), and Web-Serial merged image packaging (`scripts/package_web_flash.sh`).
- **Goal 2:** ST7305 RLCD driver (landscape `400×300` default + `300×400` portrait), 9 pre-rendered PSF/PCF bitmap fonts (`mono-20b` default, `mono-16` status bar), PCF85063 RTC, battery ADC, `KEY`/`BOOT` buttons, embedded Lua 5.4.9 in PSRAM, and direct NimBLE HOGP BLE keyboard client with NVS bonding and idle-sleep auto-reconnect.
- **Goal 3 (In QA):** LittleFS mounted at `/lfs`, PSRAM piece-table `text_engine` with word-burst undo/redo, paragraph-local word-wrap cache, optimized piece-span forward/backward search, `Ctrl+G` jump-to-line/percentage, software key repeat, `Ctrl+O` project/file browser (create, rename, delete), `USER_GUIDE.md`, double-buffered TE-synced RLCD flush, and preloaded `Frankenstein.txt` (447 KB) test novel.

---

## Immediate Next Steps (Finish Goal 3 QA)
- [x] **UTF-8 / Smart Punctuation Reduction:**
  - `test/Frankenstein.txt` replaced with clean Project Gutenberg `pg84.txt` via `curl`, and `text_doc_load()` now reduces UTF-8 BOM, smart quotes, em/en-dashes, ellipses, and Latin-1 accented letters in-place to plain ASCII.
- [x] **Search & Navigation Polish:**
  - `text_doc_find()` refactored to scan contiguous piece-table spans directly (`orig_buf`/`add_buf`) without per-byte `find_piece()` lookups, and verified on a 1.8 MB 1000-piece host benchmark.
  - Added jump-to-percentage / jump-to-line (`Ctrl+G`) in `main/boot.lua`.
  - Added software key-repeat handling (400 ms initial delay, 75 ms interval) in `main/boot.lua` for held `Backspace`, `Delete`, arrows, and `PageUp`/`PageDown`.
- [x] **File & Project Management Polish:**
  - Added file/project rename (`^R`/`F2`) and delete (`Del`/`^D` with `y`/`n` confirmation and recursive directory removal in `storage_fs`) in the `Ctrl+O` browser, plus portrait/landscape footer prompt fitting.
- [x] **Display Tearing Fix:**
  - Double-buffered `s_fbs[2]` with `on_color_trans_done` DMA completion sync and `RLCD_PIN_TE` (`GPIO 6`) V-blank sync in `components/board_rlcd42/src/st7305_rlcd.c`; confirmed fixed on hardware.
- [ ] **Hardware Stress-Test with `Frankenstein.txt` (QA Sign-Off):**
  - Verify load time, `PageUp`/`PageDown` scrolling, typing latency at start/middle/end of a 447 KB file, `Ctrl+F` forward/backward search latency, `Ctrl+G` jump accuracy, `Ctrl+Z`/`Ctrl+Y` undo/redo, and boot-to-cursor resume after power cycle.
- [ ] **Orientation & Overlay QA (QA Sign-Off):**
  - Verify `Ctrl+O` (create/rename/delete), `Ctrl+P`, `Ctrl+F`, and `Ctrl+G` usability on hardware in both `landscape` and `portrait` orientations.

---

## Goal 4 — Aggressive Persistence, MicroSD Mirroring & USB-C Drive Mode
*(Starts once Goal 3 QA signs off.)*
- [ ] **Write-Ahead Edit Journal (WAL):**
  - Log incremental insert/delete ops to `/lfs/.state/journal.wal` so unsaved keystrokes between periodic atomic saves survive sudden power loss or reset, with automatic replay on boot.
- [ ] **MicroSD (FAT32) Bring-Up:**
  - Add onboard MicroSD pin definitions to `components/board_rlcd42/include/board_pins.h` (`SDMMC`/`SDSPI`), initialize the slot, and mount FAT32 at `/sdcard`.
- [ ] **Mirroring & Rolling Local Snapshots:**
  - Mirror `/lfs/projects/` to `/sdcard/projects/` after saves and periodically.
  - Save RTC-timestamped rolling snapshots (e.g., `/sdcard/.backups/<project>/<file>.YYYYMMDD-HHMMSS.bak`) with configurable retention limits and pre-large-delete snapshots.
- [ ] **USB-C Mass Storage Mode (TinyUSB MSC):**
  - Detect USB-C host connection, flush/save any open manuscript, pause live editing safely, and expose the FAT32 MicroSD over TinyUSB MSC.
  - On USB-C disconnect/unmount, remount `/sdcard` and reconcile host-modified/added `.txt`/`.md` files back into `/lfs/projects/`.
  - Ensure Web-Serial / console flashing remains straightforward (e.g., `BOOT` button or menu toggle for MSC vs. serial/flashing).

---

## Goal 5 — Wi-Fi HTTP PUT Sync, Power Management & Polish
- [ ] **Configurable Wi-Fi & HTTP PUT Backup:**
  - Store Wi-Fi credentials and target HTTP endpoint (`http://<ip>:<port>/<path>`) in `/lfs/.state/sync.cfg` (editable in UI or via USB-C config file).
  - Implement non-blocking background **HTTP PUT** uploads for changed manuscripts and snapshots, with SHA-256/mtime tracking and an offline retry queue.
- [ ] **RTC & Time Sync:**
  - Auto-sync PCF85063 RTC via SNTP whenever Wi-Fi connects for sync, plus manual date/time setting in `Ctrl+P` settings.
- [ ] **Power Management:**
  - Implement idle light-sleep / deep-sleep with `KEY` or BLE wake, flushing state and preserving instant boot-to-cursor resume.
- [ ] **Custom Loadable Fonts & Release Packaging:**
  - Allow loading user-supplied `.psf` / `.bdf` bitmap fonts from `/lfs/fonts` or `/sdcard/fonts` into `rlcd_font_register()`.
  - Publish repeatable Web-Serial release binaries and `manifest.json` updates under `web-flash/`.
