# LuaWriterDeck — TODO & Next Steps

## Completed So Far
- **Goal 1:** ESP-IDF v5.5.2 scaffold for `ESP32-S3-WROOM-1-N16R8` (16 MB Flash, 8 MB Octal PSRAM), 16 MB partition layout (`partitions.csv`), and Web-Serial merged image packaging (`scripts/package_web_flash.sh`).
- **Goal 2:** ST7305 RLCD driver (landscape `400×300` default + `300×400` portrait), 9 pre-rendered PSF/PCF bitmap fonts (`mono-20b` default, `mono-16` status bar), PCF85063 RTC, battery ADC, `KEY`/`BOOT` buttons, embedded Lua 5.4.9 in PSRAM, and direct NimBLE HOGP BLE keyboard client with NVS bonding and idle-sleep auto-reconnect.
- **Goal 3 (QA Passed):** LittleFS mounted at `/lfs`, PSRAM piece-table `text_engine` with word-burst undo/redo, paragraph-local word-wrap cache, optimized piece-span forward/backward search, `Ctrl+G` jump-to-line/percentage, software key repeat, `Ctrl+O` project/file browser (create, rename, delete), `USER_GUIDE.md`, double-buffered TE-synced RLCD flush, and preloaded `Frankenstein.txt` (447 KB) test novel.
- **Goal 4 (Implemented, Pending Hardware QA):** WAL crash-recovery journal (`/lfs/.state/journal.wal`), 1-bit SDMMC MicroSD FAT32 mount (`/sdcard`), project mirroring + RTC-timestamped rolling backups (`/sdcard/.backups/`), and `KEY+BOOT` / `Ctrl+U` TinyUSB MSC mode with safe host reconciliation.

---

## Completed Goal 3 QA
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
- [x] **Hardware Stress-Test with `Frankenstein.txt` (QA Sign-Off):**
  - Verified load time, `PageUp`/`PageDown` scrolling, typing latency at start/middle/end of a 447 KB file, `Ctrl+F` forward/backward search latency, `Ctrl+G` jump accuracy, `Ctrl+Z`/`Ctrl+Y` undo/redo, and boot-to-cursor resume after power cycle.
- [x] **Orientation & Overlay QA (QA Sign-Off):**
  - Verified `Ctrl+O` (create/rename/delete), `Ctrl+P`, `Ctrl+F`, and `Ctrl+G` usability on hardware in both `landscape` and `portrait` orientations.

---

## Goal 4 — Aggressive Persistence, MicroSD Mirroring & USB-C Drive Mode
- [x] **Write-Ahead Edit Journal (WAL):**
  - Log incremental insert/delete/undo/redo ops to `/lfs/.state/journal.wal` (CRC32-framed records, 500 ms / 8-op `fsync`) so unsaved keystrokes between periodic atomic saves survive sudden power loss or reset, with automatic replay on boot and torn-tail truncation.
- [x] **MicroSD (FAT32) Bring-Up:**
  - Added onboard 1-bit SDMMC pin definitions (`CLK=GPIO38`, `CMD=GPIO21`, `D0=GPIO39`) to `components/board_rlcd42/include/board_pins.h` and mounted FAT32 at `/sdcard` in `components/storage_fs/src/storage_sd.c` with `CONFIG_FATFS_LFN_HEAP=y`.
- [x] **Mirroring & Rolling Local Snapshots:**
  - Mirror `/lfs/projects/` to `/sdcard/projects/` on boot, saves, renames, and deletes (skipping unchanged files via size+CRC32).
  - Save RTC-timestamped rolling snapshots (`/sdcard/.backups/<project>/<file>.YYYYMMDD-HHMMSS.bak`, up to 20 kept) on 5-minute intervals, file switches, and pre-large-delete bursts (`>= 64` bytes).
- [x] **USB-C Mass Storage Mode (TinyUSB MSC):**
  - Implemented `KEY+BOOT` chord, `Ctrl+U`, and `Ctrl+P` toggle to flush dirty edits, mirror to SD, save `/lfs/.state/sd_manifest.txt`, and expose `/sdcard` over TinyUSB MSC (`espressif/esp_tinyusb`).
  - On exit (`Esc`, `Ctrl+U`, `KEY`, `KEY+BOOT`, or host eject), uninstall TinyUSB, restore USB Serial/JTAG PHY, remount `/sdcard`, and reconcile host-added/modified `.txt`/`.md` files back into `/lfs/projects/` (ignoring host deletions).
- [ ] **Goal 4 Hardware QA (On-Device Verification):**
  - Test sudden power cut before the 4 s idle save and verify WAL replay recovers typed characters and cursor position on reboot.
  - Test MicroSD hot/cold mount, project mirroring, and `/sdcard/.backups/` timestamped snapshots + retention pruning on physical hardware.
  - Test `KEY+BOOT` and `Ctrl+U` USB-C Drive Mode mount on PC, file edits/additions/deletions from host, safe eject reconciliation, and subsequent `idf.py flash` / Web-Serial flashing.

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

---

## Goal 6 — Feature Requests
- [x] **Dark Mode:**
  - Added Dark Mode (white text on black background, preserving a black top header bar with a white bottom divider) across editor, overlays, prompts, USB-C screen, and status bars, persisted in `/lfs/.state/session.cfg` and toggleable in `Ctrl+P`.
- [x] **Dark Mode Hardware QA:**
  - Verified Dark Mode visual contrast, header divider, search highlights, and overlay selection bars on-device.
- [ ] **Backlight:**
  - Add backlight / frontlight brightness control and toggle (if fitted via expansion/hardware mod, or verify board hardware support).
- [ ] **Sound:**
  - Add audio feedback / keyclick or alert chimes via the onboard I2S audio codec (toggleable in `Ctrl+P` settings, with mute option).
- [ ] **No-Keyboard E-Reader Mode:**
  - Add a read-only e-reader mode usable entirely without a BLE keyboard using the onboard `KEY` and `BOOT` buttons (e.g., page forward/back, reading progress/bookmarks, and exiting back to editor mode).
- [x] **Lua REPL:**
  - Implemented interactive on-device Lua REPL (`mono-16b`) launched from `Ctrl+P` preferences/settings, supporting common filesystem operations (`ls`, `cd`, `pwd`, `cat`, `mkdir`, `touch`, `cp`, `mv`, `rm`, `df`), running `.lua` scripts (`run`/`dofile`/`loadfile`), command history, scrollback, multi-line input, and `exit` to return to the editor.
- [x] **Turtle Graphics & Canvas Mode (Batch Mode):**
  - Added clipped Bresenham `rlcd_draw_line()`, `rlcd_draw_circle()`/`rlcd_fill_circle()`, and a persistent 15 KB PSRAM offscreen canvas (`display.line`, `display.circle`, `display.target`, `display.canvas_blit`), Batch Mode `turtle` library (`turtle.update`/`turtle.done`/`turtle.show`), `F4` Canvas View toggle, `Ctrl+C` script interrupt hook, and `REPL_Guide.md`.
- [x] **Turtle Graphics Hardware QA:**
  - Verified on-device graphics operations via `turtle_test.lua` (`display.line`: `7380 /s`, `turtle.fd`: `5128 /s`, `display.circle`: `3333 /s`, `turtle.circle`: `2857 /s`, `turtle.update`: `37.3 ms` / `26.8 FPS`).
- [ ] **Lua REPL Hardware QA:**
  - Verify Lua REPL launch from `Ctrl+P`, expression/multi-line evaluation, filesystem commands across `/lfs` and `/sdcard`, Dark/Light & landscape/portrait rendering, `F4` canvas view toggle, `Ctrl+C` script abort, and `exit` back to the editor on-device.
- [ ] **UART / Serial Console Keyboard Input Evaluation:**
  - Evaluate whether there is a real need for USB Serial/JTAG or UART keyboard input support (e.g., for testing via `idf.py monitor` without local echo).
