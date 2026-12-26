# LuaWriterDeck User Guide

**LuaWriterDeck** is a distraction-free plain-text writerdeck running on the **Waveshare ESP32-S3-RLCD-4.2** (`400 × 300` landscape / `300 × 400` portrait reflective monochrome LCD). It pairs with a Bluetooth Low Energy (BLE HID) keyboard and saves your work to internal crash-safe LittleFS flash storage.

---

## Hardware Buttons

The Waveshare ESP32-S3-RLCD-4.2 has three onboard tactile buttons (left to right: `KEY`, `PWR`, and `BOOT`). For `KEY` and `BOOT`, short presses trigger on release (after a 30 ms debounce) and long presses trigger after holding for **700 ms**; `PWR` is the hardware power button.

| Button | GPIO | Short Press | Long Press |
| :--- | :--- | :--- | :--- |
| **`KEY`** | GPIO 18 | Cycle through the 9 built-in display fonts (or exit USB-C Drive Mode) | Toggle Light / Dark Mode *(≥ 700 ms)* |
| **`PWR`** | — | Turn on (power on the device) | Turn off (power off the device) *(~2 s)* |
| **`BOOT`** | GPIO 0 | Start a 6-second BLE HID keyboard scan & pair | Forget all bonded BLE keyboards from NVS *(≥ 700 ms)* |
| **`KEY + BOOT`** | GPIO 18 + 0 | Hold both together (~80 ms) to toggle **USB-C Drive Mode** | — |

> **Note:** Holding `BOOT` while pressing Reset (or plugging in USB while entering bootloader mode) puts the ESP32-S3 into ROM download mode for serial/Web-Serial firmware flashing. During normal operation after boot, `BOOT` acts as the BLE pairing/unpairing button above.

---

## Screen Layout & Status Indicators

### Top Header Bar (Black Bar, White Text)
- **Left:** `<folder>/<file>` (followed by `*` when there are unsaved edits), or `LuaWriterDeck 0.6` outside the editor (for example in the Folders browser).
- **Right:** `<words>w <battery>%` (live document word count and 18650 battery percentage; word count is omitted outside the editor).
- In **Dark Mode**, the top header stays black with white text and a 1 px white bottom rule separating it from the body.

### Bottom Footer Bar
- **Left (Editor Mode):** `L<current>/<total> <font_id>` showing your current visual line, total wrapped lines, and active font—or temporary status messages (e.g., `Saved`, `Match @12345 (18ms)`, `Font: mono-20b`).
- **Right (BLE Status):**
  - `KBD` — BLE keyboard connected and ready.
  - `PIN: 123456` — Keyboard requires MITM passkey entry; type the 6-digit PIN on the keyboard and press `Enter`.
  - `BLE:scanning` / `BLE:connecting` — Actively searching for or handshaking with a keyboard.
  - `BLE:sleep` — Paired keyboard disconnected (for example, after entering idle sleep); LuaWriterDeck passively listens in the background and reconnects automatically when you wake the keyboard.
  - `BOOT=pair` — No keyboard currently connected/paired; press `BOOT` to scan.

---

## Pairing a Bluetooth Keyboard

1. Put your BLE keyboard into pairing mode.
2. Short-press the hardware **`BOOT`** button (or open **`Ctrl+P`** and select **`BLE: Scan & Pair Keyboard`**).
3. Wait for the footer status to change from `BLE:scanning` / `BLE:connecting` to `KBD`.
   - If your keyboard uses passkey pairing, type the 6-digit code shown as `PIN: ...` in the footer and press `Enter`.
4. Pairing bonds persist in NVS flash (up to 4 devices) and reconnect automatically after reboot or keyboard sleep.
5. To clear all saved keyboard bonds, **long-press `BOOT`** or choose **`BLE: Forget Paired Keyboards`** in `Ctrl+P`.

---

## Keyboard Shortcuts

### Editor Mode

#### File, Edit & System Commands
| Shortcut | Action |
| :--- | :--- |
| **`Ctrl+S`** | Save current file and session immediately (also auto-saves after 4 s idle) |
| **`Ctrl+Z`** | Undo last edit / word burst |
| **`Ctrl+Y`** | Redo |
| **`Ctrl+F`** | Open the **Find** bar at the bottom of the screen |
| **`F3`** | Find next match (repeats last query, wrapping around the document) |
| **`Shift+F3`** | Find previous match (wrapping around the document) |
| **`Ctrl+G`** | Open the **Goto** prompt (jump to visual line number or percentage) |
| **`Ctrl+Q`** | Exit editor to the **Folder & File Browser** |
| **`Ctrl+P`** | Toggle **Preferences** / status menu *(available in all modes)* |
| **`Ctrl+U`** | Enter / exit **USB-C Drive Mode** (MicroSD mass storage) |
| **`Enter`** / **`KP_Enter`** | Insert newline |
| **`Tab`** | Insert tab (rendered as 4 space widths) |
| **`Backspace`** | Delete character before cursor *(repeats when held)* |
| **`Delete`** | Delete character at cursor *(repeats when held)* |

#### Cursor & Scroll Navigation
| Shortcut | Action |
| :--- | :--- |
| **`Left`** / **`Right`** | Move cursor one character left / right *(repeats when held)* |
| **`Up`** / **`Down`** | Move cursor one visual line up / down, preserving horizontal pixel column *(repeats when held)* |
| **`Ctrl+Left`** / **`Ctrl+Right`** | Jump to previous / next word |
| **`Home`** / **`End`** | Jump to start / end of the current visual line |
| **`Ctrl+Home`** / **`Ctrl+End`** | Jump to start / end of the entire document |
| **`PageUp`** / **`PageDown`** | Scroll up / down by one screen page *(repeats when held)* |

---

### Find Mode (`Ctrl+F`)
Case-insensitive substring search with wrap-around; the active match is highlighted in reverse video.

| Key | Action |
| :--- | :--- |
| Printable keys | Append characters to search query |
| **`Backspace`** | Delete last character from search query *(repeats when held)* |
| **`Enter`** / **`KP_Enter`** / **`F3`** | Jump to next match |
| **`Shift+F3`** | Jump to previous match |
| **`Ctrl+F`** or **`Esc`** | Close Find bar and return to editor |

---

### Goto Mode (`Ctrl+G`)
Jump directly to a visual line or percentage offset in long manuscripts.

| Input / Key | Action |
| :--- | :--- |
| Digits (e.g., `420`) | Target visual line number (clamped to `1..total_lines`) |
| Digits + `%` (e.g., `50%`) | Target percentage through the document (`0%`–`100%`) |
| **`Backspace`** | Delete last character *(repeats when held)* |
| **`Enter`** / **`KP_Enter`** | Jump to target and return to editor |
| **`Ctrl+G`** or **`Esc`** | Cancel and return to editor |

---

### Folder & File Browser (`Ctrl+Q`)
Folders are stored under `/lfs/projects/<folder>/<file>`.

| Key | Action |
| :--- | :--- |
| **`Up`** / **`Down`** | Move selection *(repeats when held)* |
| **`Enter`** / **`KP_Enter`** | Open selected folder, open selected file, or go up (`..`) |
| **`Backspace`** | Go up from file list to All Folders list |
| **`Ctrl+N`** | Create a new folder (at Folders level) or new file (inside a folder) |
| **`Esc`** | Close browser and return to editor |

#### Creating (`Ctrl+N`)
- Type a name (up to 32 characters; sanitized to `A-Z`, `a-z`, `0-9`, `.`, `_`, `-`).
- For files without an extension, `.txt` is appended automatically.
- Press **`Enter`** to confirm or **`Esc`** to cancel.

---

### Preferences Menu (`Ctrl+P`)
Press **`Ctrl+P`** from any mode (Editor, Find, Goto, Folder & File Browser, prompts, or USB-C Drive Mode) to toggle the **Preferences** menu. Selecting **`Change Font [<current>]`** opens a subpage listing all 9 available fonts.

| Key | Action |
| :--- | :--- |
| **`Up`** / **`Down`** | Move selection *(repeats when held)* |
| **`Enter`** / **`KP_Enter`** | Open subpage (`Change Font`, `SD: Export Project...`, `SD: Import from /sdcard/import...`, `SD: Format SD Card...`), apply selected font, toggle orientation, toggle **Dark/Light Mode**, trigger BLE scan/forget, export/import/mirror MicroSD, enter/exit USB-C Drive Mode, or launch **Lua REPL** |
| **`Backspace`** | Return to parent menu page (when inside a subpage) |
| **`Esc`** | Return to parent menu page, or close menu from the root page |
| **`Ctrl+P`** | Close menu and return to the previous mode |

The menu also displays live **LittleFS usage (KB)**, **MicroSD free space (MB)** (or `SD:USB` while attached to a host PC), and **free PSRAM (KB)**.

---

### USB-C Drive Mode (`Ctrl+U` or `KEY+BOOT`)
Flushes any unsaved edits, mirrors `/lfs/projects/` to `/sdcard/mirror/`, pauses live editing, and exposes the MicroSD card over USB-C as a removable drive.

| Input / Event | Action |
| :--- | :--- |
| Host PC **Eject** | Automatically exits USB-C Drive Mode and remounts `/sdcard` |
| **`Esc`**, **`Ctrl+U`**, **`KEY`**, or **`KEY+BOOT`** | Unmount USB drive, remount `/sdcard`, and ensure SD layout (`mirror/`, `backups/`, `export/`, `import/`) |

---

### Exporting & Importing via MicroSD (`Ctrl+P`)
* **Export Project (`SD: Export [<project>]` / `SD: Export Project...`):** Concatenates all text files in the selected project folder (in alphabetical order, with `=== <filename> ===` dividers when there are multiple files) and writes a single flat file to `/sdcard/export/<project>_<seq>.txt` (e.g., `MyNovel_00000001.txt`).
* **Import File (`SD: Import from /sdcard/import...`):** Lists `.txt`, `.md`, and `.lua` files placed in `/sdcard/import/` (skipping hidden dotfiles, subdirectories, and unsupported formats; 4 MB max and LittleFS free-space checked). `.txt`/`.md` files import into the active project (or `Imported/` if none is open) and open in the editor; `.lua` files import into `/lfs/projects/_lua/`. On name collisions, press **`O`** to overwrite, **`K`** to keep both (`_1`, `_2`, ...), or **`Esc`** to cancel. Imported source files are moved out of `/sdcard/import/` into `/sdcard/import/imported/`.

---

### Lua REPL (`Ctrl+P` → `Lua REPL`)
Saves any unsaved editor edits and opens an interactive Lua 5.4 shell rendered in `mono-16b`, displaying `REPL:<cwd>` in the header bar. Both Lua expressions/statements (including multi-line blocks with `>> `) and shell-style commands are supported.

#### Built-In REPL Commands & Helpers
- **Navigation & Inspection:** `pwd`, `cd [dir]`, `ls [dir]`, `cat <file>`, `df`, `help`, `clear` / `cls`
- **Filesystem Operations:** `mkdir <dir>`, `touch <file>`, `cp <src> <dst>`, `mv <src> <dst>`, `rm [-r] <path>` *(works across `/lfs` and `/sdcard` when mounted; `/lfs/.state`, `/lfs/projects/_lua`, and mount roots are protected from removal)*
- **Running & Editing Scripts:** `run <file.lua>` (or `dofile("<file.lua>")` / `loadfile(...)`) resolves relative paths against `cwd` (falling back to `/lfs/projects/_lua/`) and prints return values or stack traces; **`edit <file.lua>`** opens the script (creating it in `/lfs/projects/_lua/` if needed) in the full text editor (`Ctrl+P` → **Lua REPL** saves and returns to the REPL)
- **Custom `CMD_` Commands:** Any `/lfs/projects/_lua/CMD_<name>.lua` file is automatically discovered when the REPL starts and can be invoked directly as `<name> [args...]` (arguments arrive via `...`). Includes built-in **`CMD_type.lua`** (`type <file> [delay_ms] [max_bytes]`), which prints a file character-by-character with a typewriter delay while leaving Lua's `type(x)` function intact.
- **Turtle Graphics & Canvas View (`turtle` / `display`):** Includes a Batch Mode **`turtle`** graphics library (`turtle.reset`, `fd`, `bk`, `lt`, `rt`, `setpos`, `circle`, `dot`, `write`, `turtle.update`, `turtle.done`) backed by a persistent 15 KB offscreen canvas, plus `display.line()` and `display.circle()`. Press **`F4`** in the REPL to view the canvas anytime, or **`Esc`/`Space`/`Enter`/`F4`/`KEY`** to return from Canvas View to the REPL. Press **`Ctrl+C`** to interrupt running scripts, or run `run turtle_test` for a built-in showcase and benchmark. See [REPL_Guide.md](REPL_Guide.md) for the full programmer's reference.
- **Hidden Script Folder (`_lua`):** `/lfs/projects/_lua` is created automatically at boot and when opening the REPL; it is hidden from the `Ctrl+Q` Folders view, visible inside the REPL, pre-seeded with `CMD_type.lua` and `turtle_test.lua`, and backed up to `/sdcard/mirror/_lua` (or imported via `/sdcard/import/*.lua`)
- **Exit:** Type **`exit`** (or `exit()`, `quit`, `Ctrl+D` on an empty line) to return to the editor

#### REPL Keys
| Key | Action |
| :--- | :--- |
| **`Enter`** / **`KP_Enter`** | Run command or evaluate Lua expression/statement |
| **`Up`** / **`Down`** | Browse command history *(up to 32 entries; repeats when held)* |
| **`PageUp`** / **`PageDown`** | Scroll output buffer *(repeats when held)* |
| **`F4`** | Switch to **Canvas View** to inspect the persistent turtle canvas *(press `Esc`/`Space`/`Enter`/`F4`/`KEY` to return)* |
| **`Left`** / **`Right`** / **`Home`** / **`End`** | Move cursor on the input line *(or `Ctrl+A` / `Ctrl+E`)* |
| **`Ctrl+L`** | Clear REPL output buffer |
| **`Ctrl+C`** / **`Esc`** | Clear current line, cancel multi-line continuation, or interrupt a running script |
| **`Ctrl+D`** | Exit REPL when input line is empty |
| **`Ctrl+P`** | Open Settings menu (Theme / Rotation / BLE / Storage) and return to REPL |

---

## Built-In Display Fonts

LuaWriterDeck includes 9 pre-rendered bitmap fonts (chosen via `KEY` short press or `Ctrl+P`). The status bars always use `mono-16`.

![LuaWriterDeck Standard Fonts](docs/font_comparison.png)

| Font ID | Source Face | Cell Size | Line Height | Notes |
| :--- | :--- | :--- | :--- | :--- |
| `mono-16b` | `Lat15-TerminusBold16` | 8 × 16 px | 18 px | Compact bold (also used for Lua REPL) |
| `mono-16` | `Lat15-Terminus16` | 8 × 16 px | 18 px | Compact regular (also used for header/footer) |
| `fixed-18` | `Lat15-Fixed18` | 8 × 18 px | 20 px | Narrow 8 px fixed |
| `x11-9x18` | `9x18.pcf.gz` | 9 × 18 px | 20 px | Classic X11 9×18 |
| `mono-18` | `Lat15-Terminus18x10` | 10 × 18 px | 20 px | Medium Terminus |
| `mono-20b` | `Lat15-TerminusBold20x10` | 10 × 20 px | 22 px | **Default editor font** |
| `x11-10x20` | `10x20.pcf.gz` | 10 × 20 px | 22 px | Classic X11 10×20 |
| `mono-22` | `Lat15-Terminus22x11` | 11 × 22 px | 24 px | Large Terminus |
| `mono-22b` | `Lat15-TerminusBold22x11` | 11 × 22 px | 24 px | Large bold Terminus |

---

## Preloaded Files & Storage Layout

On first boot, LittleFS is mounted at `/lfs` (starting at the **Folders** browser) and seeded with:
- `/lfs/projects/MyNovel/chapter1.txt` — Starter document.
- `/lfs/projects/_lua/` — Hidden Lua script directory pre-seeded with `CMD_type.lua` and `turtle_test.lua` (hidden from Folders view, visible in Lua REPL, mirrored to `/sdcard/mirror/_lua/`).
- `/lfs/.state/session.cfg` — Saved session metadata (`project`, `file`, `cursor`, `top_line`, `font`, `rotation`, `dark_mode`).
- `/lfs/.state/journal.wal` — Write-ahead edit journal (created on unsaved edits, cleared after atomic save).
- `/sdcard/mirror/` — Non-destructive outbound mirror of `/lfs/projects/` (device → SD only).
- `/sdcard/backups/` — Monotonically numbered rolling `.bak` snapshots (device → SD only, e.g., `chapter1.txt.00000001.bak`).
- `/sdcard/export/` — Concatenated project exports created by **`SD: Export Project`**.
- `/sdcard/import/` — Drop `.txt`, `.md`, or `.lua` files here for explicit import via **`SD: Import from /sdcard/import...`** (imported files move to `/sdcard/import/imported/`).
- `/sdcard/README.txt` — Auto-created guide describing the SD folder layout.

---

## Preparing & Formatting a MicroSD Card

LuaWriterDeck mounts the MicroSD card read/write at `/sdcard` without auto-formatting (`do_not_format`), so a new or differently formatted card must be prepared on a computer first.

### Required Format & Partition Layout
- **Partition Table:** **MBR** (`msdos`) — avoid GPT so both FatFs and USB-C host mounts recognize the volume reliably.
- **Partition:** A **single primary partition** (type `0x0C` / W95 FAT32 LBA).
- **Filesystem:** **FAT32** (long filenames up to 255 characters are supported).
  - **exFAT, NTFS, APFS, and ext4 are not supported.** Cards ≥ 64 GB (SDXC) usually ship formatted as **exFAT** from the factory and must be reformatted to **FAT32**.
- **Allocation Unit (Cluster) Size:** Default or `16 KB` / `32 KB` (or `4096` bytes for smaller cards).

### Formatting Instructions

> **Warning:** Formatting erases all data on the MicroSD card. Double-check the target device/drive letter before running any command.

#### Linux (`lsblk` + `parted` + `mkfs.vfat`)
1. Identify your SD card device (for example `/dev/sdb` or `/dev/mmcblk0`) with `lsblk`.
2. Replace `/dev/sdX` below with your card's device name and create a single MBR FAT32 partition:
   ```bash
   sudo parted -s /dev/sdX mklabel msdos mkpart primary fat32 1MiB 100%
   sudo mkfs.vfat -F 32 -n WRITERDECK /dev/sdX1
   ```
   *(If your device is `/dev/mmcblk0`, the partition is `/dev/mmcblk0p1`.)*

#### macOS (`diskutil`)
1. Find your SD card identifier (for example `disk2`) with `diskutil list`.
2. Erase and partition as MBR + FAT32 (works for cards of any size, including ≥ 64 GB):
   ```bash
   diskutil eraseDisk FAT32 WRITERDECK MBRFormat /dev/diskN
   ```
   *(Alternatively, in **Disk Utility**, choose **View → Show All Devices**, select the physical card root, click **Erase**, and pick **Format: MS-DOS (FAT)** and **Scheme: Master Boot Record**.)*

#### Windows
- **Cards ≤ 32 GB:** Open **File Explorer**, right-click the SD card, choose **Format…**, select **FAT32** (Default allocation size), and click **Start**. (If the card currently uses GPT or has multiple partitions, clean it in `diskpart` first using `convert mbr` and `create partition primary`.)
- **Cards > 32 GB (64 GB+ SDXC):** Windows' built-in formatter only offers exFAT for volumes over 32 GB. Use a FAT32-capable tool such as **Rufus** (Boot selection: *Non bootable*, Partition scheme: *MBR*, File system: *Large FAT32*) or **GUIFormat / Ridgecrop FAT32 Format** after ensuring the card has an **MBR** partition table.

### Formatting a MicroSD Card On-Device (`Ctrl+P` → `SD: Format SD Card...`)
You can partition and format any MicroSD card directly on LuaWriterDeck (regardless of its existing partition table or filesystem, including exFAT, GPT, or unformatted cards):

1. Open **Preferences** (`Ctrl+P`) and select **`SD: Format SD Card...`**.
2. Choose **`Quick Format (MBR + FAT32)`** (replaces partition table and filesystem metadata) or **`Erase & Format (Full Wipe)`** (erases card sectors before writing a fresh MBR + FAT32 filesystem).
3. On the confirmation screen, press **`E`** to toggle the Erase option, **`Y`** or **`Enter`** to confirm, or **`N`** / **`Esc`** to cancel.
4. Confirming starts a **10-second countdown** (`Press any key to abort` — any keyboard key press or onboard button cancels cleanly).
5. Once the countdown reaches 0, a live progress bar displays the current stage, percentage, and elapsed time until the card is formatted and mounted at `/sdcard`.

### First Use on LuaWriterDeck
1. Insert the FAT32 MicroSD card into the TF slot (either before powering on, or afterwards and choose **`SD: Mount MicroSD Card`** in **`Ctrl+P`**).
2. On mount, LuaWriterDeck automatically initializes `/sdcard/mirror/`, `/sdcard/backups/`, `/sdcard/export/`, `/sdcard/import/`, and `/sdcard/README.txt` (even on a completely empty/reformatted card) and mirrors your existing LittleFS manuscripts onto `/sdcard/mirror/`.

---

## List of Core Features

- **Instant Boot-to-Cursor Resume:** On a fresh install, boots into the **Folders** browser so you can open a sample or create a new folder (`Ctrl+N`). Once a file has been opened, subsequent boots automatically reopen your last folder, file, cursor byte offset, scroll position, font, screen orientation, and Dark/Light theme from `/lfs/.state/session.cfg`.
- **Novel-Scale PSRAM Text Engine:** Edits large plain-text manuscripts in 8 MB Octal PSRAM using a piece-table buffer, paragraph-local word-wrap cache, and fast native forward/backward search.
- **Word-Burst Undo / Redo:** Coalesces continuous forward typing (within 1.5 s, breaking on spaces/tabs/newlines) into word-like undo chunks, with up to 1,024 undo/redo steps.
- **Crash-Safe Saves, Write-Ahead Journal (WAL) & Idle Auto-Save:** Active edits are logged incrementally to `/lfs/.state/journal.wal` (`fsync`ed every 8 edits or 500 ms) so unsaved keystrokes between saves replay automatically on boot. Full saves go through atomic temp-file + `fsync` + rename cycles, and after **4 seconds of inactivity**, dirty documents and session state auto-save automatically.
- **MicroSD Mirroring, Export, Import & Rolling Snapshots:** When a FAT32 MicroSD card is inserted, saved projects mirror one-way to `/sdcard/mirror/` and monotonically numbered backups save to `/sdcard/backups/<project>/` (up to 20 per file, triggered every 5 minutes on save, on file switches, and before large ≥64-byte deletions). You can also concatenate an entire project to `/sdcard/export/` or explicitly import `.txt`/`.md`/`.lua` files from `/sdcard/import/` via `Ctrl+P`.
- **USB-C Drive Mode:** Exposes the FAT32 MicroSD card to a host PC as a standard USB Mass Storage drive (`Ctrl+U`, `Ctrl+P`, or `KEY+BOOT` hardware chord). Host edits inside `mirror/` or `backups/` never overwrite internal LittleFS; use `/sdcard/import/` to bring files onto the device safely.
- **Clean Plain-ASCII Normalization:** When opening files, UTF-8 BOMs, smart quotes, em/en-dashes, ellipses, and common Latin-1 accented characters are reduced in-place to plain ASCII for consistent bitmap rendering.
- **Dual Orientation & Dark Mode:** Switch between **Landscape (`400 × 300`)** (default) and **Portrait (`300 × 400`)** via `Ctrl+P`, or toggle **Dark Mode** (white text on a black canvas with a black top header bar separated by a crisp rule) at any time via `KEY` long press or `Ctrl+P`.
- **Interactive Lua REPL:** Built-in Lua 5.4 shell launched from **`Ctrl+P`**, rendered in crisp `mono-16b`, with filesystem helpers (`ls`, `cd`, `cat`, `cp`, `mv`, `rm`, `mkdir`, `df`), `.lua` script execution (`run` / `dofile`), command history, and scrollback.
- **Software Key Repeat:** Holding `Backspace`, `Delete`, arrow keys, or `PageUp`/`PageDown` repeats automatically (400 ms initial delay, 75 ms repeat interval) even on BLE keyboards that only transmit key-down/key-up transitions.

