# LuaWriterDeck

A Lua-based distraction-free writerdeck built for the **Waveshare ESP32-S3-RLCD-4.2**, engineered from the ground up for **aggressive data preservation**, **instant boot-to-cursor resume**, and **fast editing, scrolling, and searching in novel-length plain-text files**.

---

## Target Hardware

**Waveshare ESP32-S3-RLCD-4.2** (`ESP32-S3-WROOM-1-N16R8`)

- **MCU & Memory:** ESP32-S3 dual-core Xtensa LX7 (up to 240 MHz), 512 KB SRAM, **16 MB Flash**, **8 MB Octal PSRAM**
- **Display:** 4.2" monochrome Reflective LCD (RLCD), **300 × 400** native panel (supporting both landscape `400 × 300` and portrait `300 × 400`), ST7305 SPI driver — sunlight-readable, backlight-free, and faster refresh than traditional e-ink
- **Storage:** Onboard MicroSD (TF) slot + internal 16 MB SPI Flash
- **USB:** Native USB-C connected directly to ESP32-S3 USB OTG (enables USB Mass Storage drive mode and Web-Serial flashing)
- **Connectivity:** 2.4 GHz Wi-Fi and Bluetooth 5.0 (LE)
- **Timekeeping & Power:** Onboard PCF85063 RTC (with coin-cell backup header), 18650 Li-ion battery holder with charge/discharge & ADC voltage monitoring, programmable `KEY` and `BOOT` buttons

> See [QUICK_START.md](QUICK_START.md) for basic device operation and [USER_GUIDE.md](USER_GUIDE.md) for full shortcuts and features.

---

## Build, Flash & Fresh Install

### Standard Build & Flash (ESP-IDF)
Connect the board via USB-C and build/flash with ESP-IDF:

```bash
idf.py -p /dev/ttyACM0 build flash monitor
```

*(If automatic bootloader entry fails, hold **`BOOT`**, plug in or power-cycle USB-C, then release **`BOOT`**.)*

### Fresh Install (Wiping Previous Test Data)
A standard `idf.py flash` only updates the bootloader, partition table, and app (`ota_0`), leaving **`nvs`** (paired BLE keyboards) and **`storage`** (LittleFS at `0x620000` in [partitions.csv](partitions.csv), holding `/lfs/projects/`, `/lfs/.state/session.cfg`, and `/lfs/.state/journal.wal`) intact.

- **Full factory wipe (flash + BLE bonds + LittleFS):**
  ```bash
  idf.py -p /dev/ttyACM0 erase-flash
  idf.py -p /dev/ttyACM0 build flash monitor
  ```
  On first boot after `erase-flash`, `storage_fs_init()` automatically formats the erased `storage` partition and seeds `MyNovel/chapter1.txt` (and `boot.lua` creates `_lua/CMD_type.lua`).

- **Wipe LittleFS only (preserve BLE keyboard pairings in `nvs`):**
  ```bash
  python3 -m esptool --chip esp32s3 -p /dev/ttyACM0 erase-region 0x620000 0x9E0000
  ```
  *(Use `erase_region` if using esptool v4.)*

- **MicroSD card (if inserted):** Flashing only affects internal SPI flash. To reset the card as well, delete `/sdcard/mirror/`, `/sdcard/backups/`, `/sdcard/export/`, and `/sdcard/import/`, or reformat the card on-device (`Ctrl+P` → `SD: Format SD Card...`) or on a host as MBR FAT32 (see [USER_GUIDE.md](USER_GUIDE.md)).

### Web-Serial Installer (`web-flash/`)
1. Build and package the merged `0x0`-aligned binary (`web-flash/firmware/lua_writer_deck_merged.bin`):
   ```bash
   idf.py build
   ./scripts/package_web_flash.sh
   ```
2. Serve `web-flash/` over `http://localhost` or HTTPS and open it in Chrome or Edge:
   ```bash
   python3 -m http.server -d web-flash 8000
   ```
3. Visit `http://localhost:8000`, click install, and select the **Erase device** option when prompted (`"new_install_prompt_erase": true` in [web-flash/manifest.json](web-flash/manifest.json)).

---

## Architecture Decisions

- **Firmware Stack:** Native **ESP-IDF** (C/C++) hosting an embedded **Lua 5.4** runtime, packaged with merged firmware artifacts for **Web-Serial** browser installation (e.g., ESP Web Tools).
- **Keyboard Input:** **Bluetooth LE (BLE) HID** keyboard support (bonding/pairing stored persistently, automatic reconnect on boot/wake).
- **Display Orientation:** Configurable rotation supporting both **landscape (`400 × 300`)** and **portrait (`300 × 400`)**, defaulting to **landscape** first.
- **Storage & USB-C Drive Model (Dual-Tier Redundancy):**
  - **Primary Live Working Store (Internal LittleFS):** All active editing, write-ahead/journaled autosaves, atomic temp-file writes, and session state (last project, active file, exact cursor offset, scroll position) live on a crash-safe **LittleFS** partition in internal Flash.
  - **Mirror, Snapshots, Export/Import & USB-C Drive (FAT32 MicroSD):** Projects and monotonically numbered rolling backups mirror one-way to `/sdcard/mirror/` and `/sdcard/backups/` on a **FAT32-formatted MicroSD card**, while `/sdcard/export/` and `/sdcard/import/` provide explicit outbound project export and safe inbound file intake. When plugged into a computer over USB-C, the device exposes the MicroSD card as a standard **USB Mass Storage (TinyUSB MSC)** drive with clean editor-flush/lock handoff without implicit host-to-flash overwrites.
- **Wi-Fi Backup / Upload:** On-demand and scheduled **HTTP PUT** uploads to a **user-configurable IP address** (with local Wi-Fi config, offline retry queue, and integrity verification).

---

## Core Requirements

### 1. Aggressive Data Preservation (Zero-Data-Loss First)
A writer's manuscript is irreplaceable. Every layer prioritizes durability over convenience:

- **Crash-Safe Saves:** Active edits on LittleFS use journaled/append-log autosaves and atomic write-sync-rename cycles so sudden battery loss or reset never leaves a truncated or zeroed file.
- **Rolling Local Backups:** Automatic monotonically numbered snapshots (using a persistent NVS sequence counter) triggered on idle intervals, session boundaries, and before large deletions—stored on the FAT32 MicroSD card.
- **USB-C Drive Mode:** Plugging into a host PC exposes the FAT32 MicroSD via TinyUSB MSC without requiring custom host software. While mounted by the host, live editing pauses/locks safely while keeping `/lfs` authoritative (use `/sdcard/import/` for explicit inbound drafts).
- **Wi-Fi HTTP PUT Upload:** Pushes modified project files and snapshots to a configured IP endpoint on the local network with retry/backoff and checksum/status tracking.

### 2. Simple, Portable Project Model
- **Projects as Folders:** A writing project is simply a folder containing plain-text files (`.txt` / `.md`)—no proprietary database or lock-in format.
- **Instant Resume on Boot:** Persists the last opened project, active file path, exact cursor byte/line/column position, and viewport scroll offset. Powering on drops the writer directly back into the exact spot they left off.

### 3. Novel-Scale Performance
Novels mean single files ranging from tens of thousands of words to 500 KB–2 MB+ of plain text. Within 8 MB PSRAM and 512 KB SRAM:

- **Large-File Text Engine:** Avoid naive full-file Lua string reallocations on every keystroke. Use a PSRAM-backed native buffer structure (e.g., **piece table** or **paged gap buffer**) exposed to Lua so typing, undo/redo, and autosave remain fast without Lua GC pauses.
- **Fast Scrolling & Line Wrapping:** Maintain a word-wrap / line-offset cache parameterized by active orientation (`400 × 300` or `300 × 400`) so jumping to the saved boot offset and scrolling page-by-page happen in constant or near-constant time.
- **Fast Search:** Streaming/chunked native search in C/PSRAM across large files and multi-file projects without duplicating text in Lua memory.
- **Low-Latency Display Updates:** Dirty-region / partial framebuffer rendering to the ST7305 RLCD to keep typing responsive while maximizing 18650 battery life.

### 4. Lua + Native C/C++ Split
- **Native Firmware Layer (C/C++, ESP-IDF):**
  - ST7305 RLCD driver, rotation-aware 1-bit framebuffer, and bitmap font blitter
  - NimBLE HID host for BLE keyboard input & persistent bonding
  - Partition/filesystem management: internal LittleFS + MicroSD FAT32 + TinyUSB MSC mode switching
  - PSRAM-backed text buffer, line-wrap indexer, and fast search engine exposed as Lua userdata
  - Wi-Fi station + HTTP PUT client, PCF85063 RTC driver, and battery ADC monitor
- **Lua Application Layer (Lua 5.4):**
  - Editor core, keymap/shortcuts, cursor navigation, search UI, and status bar
  - Project/file browser, session/cursor persistence, autosave & snapshot scheduler, and HTTP PUT sync orchestration

---

## Font Handling & Display Rendering

To make it easier to diagnose readability or glyph inconsistencies (rasterization vs. metrics vs. panel pixel mapping), fonts flow through three stages:

### 1. Build-Time Bitmap Extraction (`scripts/gen_fonts.py`)
- Built-in fonts are extracted bit-for-bit from pre-rendered pixel-crafted PSF and X11 PCF bitmap fonts into C headers under `components/board_rlcd42/fonts/` (registered in this order):
  - `mono-16b` (`Lat15-TerminusBold16`, `8×16`, `line_height = 18`)
  - `mono-16` (`Lat15-Terminus16`, `8×16`, `line_height = 18`, used for status bars)
  - `fixed-18` (`Lat15-Fixed18`, `8×18`, `line_height = 20`)
  - `x11-9x18` (`9x18.pcf.gz`, `9×18`, `line_height = 20`)
  - `mono-18` (`Lat15-Terminus18x10`, `10×18`, `line_height = 20`)
  - `mono-20b` (`Lat15-TerminusBold20x10`, `10×20`, `line_height = 22`, **default**)
  - `x11-10x20` (`10x20.pcf.gz`, `10×20`, `line_height = 22`)
  - `mono-22` (`Lat15-Terminus22x11`, `11×22`, `line_height = 24`)
  - `mono-22b` (`Lat15-TerminusBold22x11`, `11×22`, `line_height = 24`)

![LuaWriterDeck Standard Fonts](docs/font_comparison.png)

*(Chart rendered at `2×` via `scripts/render_font_chart.py`; each card represents the `400 px` landscape RLCD width.)*

- **Why pre-rendered bitmap fonts:** Rasterizing TrueType (`.ttf`) outlines at small pixel sizes (`11–17 px`) via thresholding produces uneven stem weights (e.g., 2 px stems on some letters and 1 px on others). Pre-rendered bitmap fonts preserve exact, hand-tuned pixel stems with zero thresholding artifacts.
- **How glyphs are packed:**
  - Each ASCII glyph (`0x20`–`0x7E`) is copied bit-for-bit from the PSF/PCF cell without resampling.
  - Only empty outer margins are trimmed into a tight bounding box and packed row-major, **MSB-first** (`1` = ink pixel, `0` = background), padded to full bytes per row (`ceil(width / 8)`).
  - Metrics recorded per glyph in `rlcd_glyph_t`: `data_offset`, `width`, `height`, `x_offset` (`min_x`), `y_offset` (`min_y`), and `x_advance` (`cell_w`).

### 2. Font Descriptor & Registry (`components/board_rlcd42/include/rlcd_font.h`, `src/rlcd_font.c`)
- Each font is described by `rlcd_font_t` (`name`, `display_name`, `line_height`, `baseline`, `first_char`, `last_char`, `monospace`, `glyphs`, `bitmap`) and registered in `rlcd_fonts_init()`.
- The descriptor supports both fixed-width and proportional metrics so additional pre-rendered bitmap fonts (e.g., BDF or custom fonts loaded from LittleFS/MicroSD) can register into the same table and be switched at runtime via `display.list_fonts()`, `display.font()`, and `display.set_font(id)`.

### 3. Runtime Blitting & ST7305 Pixel Packing (`components/board_rlcd42/src/st7305_rlcd.c`)
- `rlcd_draw_text(font, x, y, text, black)` walks ASCII bytes (`'\t'` advances by `4 * space.x_advance`; out-of-range bytes fall back to `'?'`), placing each set bitmap bit `(col, row)` at `(cursor_x + g->x_offset + col, y + g->y_offset + row)` and advancing `cursor_x += g->x_advance`.
- `set_pixel_unchecked(x, y, black)` writes directly into the 15,000-byte ST7305 framebuffer (`0` = black pixel, `1` = white pixel) using the controller's **2 × 4 pixel block** layout:
  - **Landscape (`400 × 300`):** `inv_y = 299 - y`, `index = (x >> 1) * 75 + (inv_y >> 2)`, `bit = 7 - (((inv_y & 3) << 1) | (x & 1))`.
  - **Portrait (`300 × 400`):** `index = (y >> 1) * 75 + (x >> 2)`, `bit = 7 - (((x & 3) << 1) | (y & 1))`.
- `rlcd_flush()` transmits the full 15,000-byte buffer over SPI (`10 MHz`) with window `0x2A = [0x12, 0x2A]`, `0x2B = [0x00, 0xC7]`, using double-buffered DMA (`s_fbs[2]` + `on_color_trans_done`) synchronized to the ST7305 `TE` V-blank signal (`GPIO 6`).

### Diagnosing Display Issues
- **Font data (`scripts/gen_fonts.py`):** If straight UI lines/borders look crisp while specific glyphs appear misshapen, check the extracted PSF bitmap or `x_offset`/`y_offset` packing.
- **Renderer/driver (`st7305_rlcd.c`):** If horizontal/vertical lines, borders, or the cursor block itself show gaps, doubled columns, stair-stepping, or scrambled 2×4 blocks, check `set_pixel_unchecked()` or rotation bounds.

---

## BLE HID Keyboard Handling (`components/ble_hid`)

- **Direct NimBLE HOGP Client (`src/ble_hid_kbd.c`):** Implements a direct NimBLE GAP/GATTC HID-over-GATT host rather than ESP-IDF's `esp_hid` NimBLE wrapper (which does not initiate link encryption before reading HID descriptors and deadlocks on ATT `261` / Insufficient Authentication).
- **Pairing, Encryption & NVS Bonding:**
  - Scans for devices advertising HID Service (`0x1812`), Keyboard/HID appearance (`0x03C1` / `0x03C0`), or existing bonded peers.
  - Initiates link security (`ble_gap_security_initiate()`) immediately after `BLE_GAP_EVENT_CONNECT` and waits for `BLE_GAP_EVENT_ENC_CHANGE` before reading protected HID descriptors (`0x2A4B` Report Map, `0x2908` Report Reference) and enabling `0x2902` CCCD notifications.
  - Persists bonding keys in NVS (`CONFIG_BT_NIMBLE_NVS_PERSIST=y`, up to 4 bonds). Configures `BLE_HS_IO_DISPLAY_ONLY` so Just Works keyboards pair automatically and MITM keyboards can display `PIN: 123456 + Enter`.
- **Report Map Filtering & Key Translation (`src/hid_keymap.c`):** Uses `esp_hid_parse_report_map()` to subscribe specifically to keyboard Input reports (`0x2A4D` / `0x2A22`), diffing 6-key rollover reports and modifier bits into press/release events (`ble_hid_key_event_t`).
- **Idle-Sleep Auto-Reconnect:** When a paired keyboard enters power-save sleep and disconnects (`reason=531` / `BLE_ERR_REM_USER_CONN_TERM`), `ble_hid` automatically starts a quiet passive background scan (`CMD_AUTO_RECONNECT`) for bonded peers, cancels discovery the instant a bonded advertisement arrives, and reuses its in-RAM cached keyboard Report IDs (`s_cached_map`) to reconnect without re-reading the full Report Map.

---

## Project Goals & Roadmap

### Goal 1 — ESP-IDF Scaffold, Partition Layout & Web-Serial Packaging
- Create the ESP-IDF project structure (`ESP32-S3-WROOM-1-N16R8`, 16 MB Flash + 8 MB Octal PSRAM enabled).
- Define partition table (app, LittleFS working storage, config/NVS, OTA/factory if desired) and verify clean builds + Web-Serial-compatible merged binary generation.

### Goal 2 — Hardware Bring-Up & Embedded Lua 5.4 Runtime
- Bring up the **ST7305 RLCD** driver with rotation support (starting in **landscape `400 × 300`**, plus `300 × 400` portrait), **PCF85063 RTC**, **battery ADC**, and `KEY` button.
- Embed **Lua 5.4** and expose core display, filesystem, timer, and system bindings.
- Bring up **BLE HID** keyboard pairing, keycode/modifier translation, and automatic reconnect.

### Goal 3 — Novel-Scale Text Engine & Boot-to-Cursor Editor
- Implement the PSRAM-backed native text buffer (piece table / paged gap buffer), undo/redo log, and fast search API.
- Build the Lua editor with orientation-aware word wrap, fast scrolling, find/jump UI, and instant boot-to-last-file + cursor restoration.

### Goal 4 — Aggressive Persistence, MicroSD Mirroring & USB-C Drive Mode
- Implement crash-safe journaled autosaves and atomic commits on LittleFS.
- Implement RTC-timestamped rolling backups and project mirroring to **FAT32 MicroSD**.
- Integrate **TinyUSB MSC** over USB-C with safe mount/unmount locking and host-change reconciliation.

### Goal 5 — Wi-Fi HTTP PUT Sync, Power Management & Polish
- Implement configurable Wi-Fi + **HTTP PUT** upload to a target IP address (manual trigger + background/idle sync queue).
- Add device settings UI (Wi-Fi/IP config, BLE keyboard pairing, orientation toggle) and low-power sleep/wake with instant resume.

---

## Tearing Bug Analysis & Fix

### Symptom
During rapid typing, fast typers occasionally observed a momentary (`< 0.1 s`) visual artifact where a portion of the on-screen text appeared shifted upward, with different boundaries on each occurrence.

### Root Causes
1. **Single-Buffer CPU-vs-DMA Race (`st7305_rlcd.c`):**
   - `rlcd_flush()` originally queued an asynchronous 15,000-byte SPI DMA transfer via `esp_lcd_panel_io_tx_color()` (taking ~12 ms at 10 MHz) and returned immediately without waiting for `on_color_trans_done` or swapping buffers.
   - When a subsequent BLE HID keystroke arrived within `< 12 ms` (BLE connection intervals are typically `7.5–15 ms`), `draw_editor()` ran `display.clear(false)` (`memset(s_fb, 0xFF, 15000)`) and redrew lines top-to-bottom into the same `s_fb` buffer while SPI DMA was still actively clocking the previous frame out to the panel.
   - Because `s_fb` is laid out column-by-column in landscape (`index = (x >> 1) * 75 + ((299 - y) >> 2)`) while `draw_editor()` renders row-by-row, the DMA sweep intersected the CPU's clear/redraw at arbitrary boundaries until the next clean flush settled.
2. **Unsynchronized GRAM Writes (`RLCD_PIN_TE` Unused):**
   - Although `board_pins.h` defines `RLCD_PIN_TE` (`GPIO 6`) and `st7305_init_sequence()` enables ST7305 Tearing Effect output (`0x35 = {0x00}`), `rlcd_flush()` never waited for the `TE` V-blank pulse before writing GRAM (`0x2C`).
   - Rapid updates (especially across line wraps or vertical scrolling where text shifts up by `line_height`) could cross the ST7305's internal panel refresh scan mid-frame, momentarily displaying part of the unshifted frame alongside part of the shifted frame.

### Fix (`components/board_rlcd42/src/st7305_rlcd.c`)
- **Double-Buffered DMA + Completion Synchronization:** Allocated two 15,000-byte DMA-capable framebuffers (`s_fbs[2]`) and registered an `on_color_trans_done` ISR callback (`s_dma_done_sem`) so the CPU never clears or renders into a buffer currently owned by SPI DMA.
- **TE V-Blank Synchronization:** Configured `RLCD_PIN_TE` (`GPIO 6`) with a rising-edge interrupt (`s_te_sem`), auto-probed at init, so `rlcd_flush()` aligns GRAM writes to the ST7305 vertical blanking window (with a 35 ms safety timeout).

---

## MicroSD Storage & USB-C Transfer Architecture

### Why Implicit Two-Way Reconciliation Was Replaced
Previously, `/sdcard/projects/` acted both as an outbound mirror of internal LittleFS (`/lfs/projects/`) and as a host-editable sync target during USB-C Drive Mode (`storage_reconcile_trees()`). Because a USB Mass Storage block device only exposes raw sectors without filesystem-level intent:
- **Rename/move ambiguity:** Renaming a tracked folder or file on a host PC looks like a new path on exit, creating duplicate folders/files back in `/lfs/projects/` while the next outbound mirror re-creates the old name on SD.
- **Live state collisions:** Host edits to the active file force reloading `state.doc` from disk, risking conflict with in-memory PSRAM and WAL journal state.
- **Host noise & edge cases:** Unsupported file types, deeply nested directories, OS metadata files, or accidental bulk changes on the SD card can pollute or complicate live device state.

### Separating Concerns into Three One-Way Zones
Internal LittleFS (`/lfs`) remains the **Single Source of Truth** for all live editing. The MicroSD card is simplified into three single-purpose, one-way directories aligned with the two real user workflows (*primary:* getting finished writing off the device; *secondary:* bringing an external draft onto the device):

1. **Non-Destructive Backup (`/sdcard/backups/` & `/sdcard/mirror/`) — *Device → SD Only***
   - Treated as an outbound archive/replica from the device's perspective.
   - The device **never automatically reads back or reconciles** changes from these folders on USB-C disconnect.
   - Host renames, deletions, reorganization, or unsupported files placed here cannot corrupt or duplicate live manuscripts in `/lfs` or PSRAM. (Manual recovery from `/sdcard/backups/` remains available explicitly when needed.)

2. **File Export (`/sdcard/export/`) — *Device → SD Only***
   - Serves the primary use case cleanly with a dedicated **Export Project** command.
   - Concatenates the text files in the current project folder (in deterministic order with optional section dividers) into a single flat export file (e.g., `/sdcard/export/<project>_00000042.txt`) that users can move, rename, or delete freely on a PC.

3. **File Import (`/sdcard/import/`) — *SD → Device Only (Explicit User Action)***
   - Serves the secondary use case via a sandboxed intake folder and an explicit on-device **Import from SD** picker rather than silent post-USB sync.
   - Validates at the boundary: filters to supported extensions (`.txt`, `.md`, plus `.lua` for `_lua`), skips hidden/OS dotfiles (`.*`, `._*`), checks file size against free LittleFS/PSRAM before copying, sanitizes filenames, applies plain-ASCII/newline normalization, and handles collisions explicitly without altering unrelated live projects.

### Why a Monotonic Counter Replaced RTC Timestamps on SD
- **No dependency on clock state or coin cell:** The PCF85063 RTC requires the user to set the time (and loses it if both the 18650 and backup coin cell are disconnected). Without a valid RTC, falling back to `boot-<uptime>` reset to zero on every reboot—causing lexicographical pruning (`strcmp`) to sort newer backups *before* older ones from prior boots.
- **Zero-padded NVS sequence (`%08llu`):** `storage_sd.c` persists a 64-bit monotonic counter (`sd_seq` in NVS namespace `"deck"`) that increments only when a snapshot or export is actually written (after deduplication checks). Formatting as fixed-width 8-digit numbers (`00000001`, `00000002`, ...) guarantees strict chronological ASCII sorting across reboots and SD card swaps.
- **Collision / flash-erase resilience:** Before allocating the next sequence ID, `storage_sd.c` checks existing sequence numbers in the target `/sdcard/backups/<project>/` or `/sdcard/export/` directory and advances past any higher number on disk (preventing overwrites or mis-ordering even after `idf.py erase-flash`).

### Guiding Best Practices
- **Eliminate silent two-way sync** between a live embedded flash store and a host-mounted FAT32 block device.
- **Write a short `/sdcard/README.txt`** on format/init documenting `import/`, `export/`, and `backups/` so the folder contract is self-explanatory when mounted on any computer.
- **Fail gracefully on SD issues:** Because `/lfs` is authoritative, a missing, full, or host-modified SD card never compromises live writing.

---

## License

See [LICENSE](LICENSE).
