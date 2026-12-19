# LuaWriterDeck User Guide

**LuaWriterDeck** is a distraction-free plain-text writerdeck running on the **Waveshare ESP32-S3-RLCD-4.2** (`400 × 300` landscape / `300 × 400` portrait reflective monochrome LCD). It pairs with a Bluetooth Low Energy (BLE HID) keyboard and saves your work to internal crash-safe LittleFS flash storage.

---

## Core Features

- **Instant Boot-to-Cursor Resume:** Automatically reopens your last project, file, cursor byte offset, scroll position, font, and screen orientation from `/lfs/.state/session.cfg`.
- **Novel-Scale PSRAM Text Engine:** Edits large plain-text manuscripts (such as the included 447 KB `Frankenstein.txt`) in 8 MB Octal PSRAM using a piece-table buffer, paragraph-local word-wrap cache, and fast native forward/backward search.
- **Word-Burst Undo / Redo:** Coalesces continuous forward typing (within 1.5 s, breaking on spaces/tabs/newlines) into word-like undo chunks, with up to 1,024 undo/redo steps.
- **Crash-Safe Saves & Idle Auto-Save:** Writes go through atomic temp-file + `fsync` + rename cycles. After **4 seconds of inactivity**, dirty documents and cursor/scroll session state auto-save automatically.
- **Clean Plain-ASCII Normalization:** When opening files, UTF-8 BOMs, smart quotes, em/en-dashes, ellipses, and common Latin-1 accented characters are reduced in-place to plain ASCII for consistent bitmap rendering.
- **Dual Orientation:** Switch between **Landscape (`400 × 300`)** (default) and **Portrait (`300 × 400`)** at any time.
- **Software Key Repeat:** Holding `Backspace`, `Delete`, arrow keys, or `PageUp`/`PageDown` repeats automatically (400 ms initial delay, 75 ms repeat interval) even on BLE keyboards that only transmit key-down/key-up transitions.

---

## Hardware Buttons

The Waveshare ESP32-S3-RLCD-4.2 has two onboard tactile buttons (`KEY` and `BOOT`). Short presses trigger on release (after a 30 ms debounce); long presses trigger after holding for **700 ms**.

| Button | GPIO | Short Press | Long Press (≥ 700 ms) |
| :--- | :--- | :--- | :--- |
| **`KEY`** | GPIO 18 | Cycle through the 9 built-in display fonts | Toggle screen orientation (`landscape` ↔ `portrait`) |
| **`BOOT`** | GPIO 0 | Start a 6-second BLE HID keyboard scan & pair | Forget all bonded BLE keyboards from NVS |

> **Note:** Holding `BOOT` while pressing Reset (or plugging in USB while entering bootloader mode) puts the ESP32-S3 into ROM download mode for serial/Web-Serial firmware flashing. During normal operation after boot, `BOOT` acts as the BLE pairing/unpairing button above.

---

## Screen Layout & Status Indicators

### Top Header Bar (Inverted)
- **Left:** `<project>/<file>` (followed by `*` when there are unsaved edits).
- **Right:** `<words>w <HH:MM> <battery>%` (live document word count, PCF85063 RTC time, and 18650 battery percentage).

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
| **`Ctrl+O`** | Open the **Project & File Browser** |
| **`Ctrl+P`** | Open **Settings & Fonts** menu |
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

### Project & File Browser (`Ctrl+O`)
Projects are stored as folders under `/lfs/projects/<project>/<file>`.

| Key | Action |
| :--- | :--- |
| **`Up`** / **`Down`** | Move selection *(repeats when held)* |
| **`Enter`** / **`KP_Enter`** | Open selected project folder, open selected file, or go up (`..`) |
| **`Backspace`** | Go up from file list to All Projects list |
| **`Ctrl+N`** | Create a new project (at project level) or new file (inside a project) |
| **`F2`** or **`Ctrl+R`** | Rename selected project or file |
| **`Delete`** or **`Ctrl+D`** | Delete selected project (recursive) or file (prompts for `y`/`n` confirmation) |
| **`Esc`** | Close browser and return to editor |

#### Creating or Renaming (`Ctrl+N` / `F2` / `Ctrl+R`)
- Type a name (up to 32 characters; sanitized to `A-Z`, `a-z`, `0-9`, `.`, `_`, `-`).
- For files without an extension, `.txt` is appended automatically.
- Press **`Enter`** to confirm or **`Esc`** to cancel.

#### Deleting (`Delete` / `Ctrl+D`)
- The footer prompts `Delete '<name>'? (y/n)`.
- Press **`y`** to permanently delete (if the currently open file or project is deleted, the editor falls back to another project/file automatically).
- Press **`n`** or **`Esc`** to cancel.

---

### Settings & Fonts Menu (`Ctrl+P`)

| Key | Action |
| :--- | :--- |
| **`Up`** / **`Down`** | Move selection *(repeats when held)* |
| **`Enter`** / **`KP_Enter`** | Apply selected font, toggle orientation, trigger BLE scan, or forget BLE bonds |
| **`Ctrl+P`** or **`Esc`** | Close menu and return to editor |

The menu also displays live **LittleFS storage usage (KB)** and **free PSRAM (KB)**.

---

## Built-In Display Fonts

LuaWriterDeck includes 9 pre-rendered bitmap fonts (chosen via `KEY` short press or `Ctrl+P`). The status bars always use `mono-16`.

![LuaWriterDeck Standard Fonts](docs/font_comparison.png)

| Font ID | Source Face | Cell Size | Line Height | Notes |
| :--- | :--- | :--- | :--- | :--- |
| `mono-16b` | `Lat15-TerminusBold16` | 8 × 16 px | 18 px | Compact bold |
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

On first boot, LittleFS is mounted at `/lfs` and seeded with:
- `/lfs/projects/MyNovel/chapter1.txt` — Starter document.
- `/lfs/projects/Frankenstein/Frankenstein.txt` — 447 KB plain-text test novel (Project Gutenberg #84).
- `/lfs/.state/session.cfg` — Saved session metadata (`project`, `file`, `cursor`, `top_line`, `font`, `rotation`).
