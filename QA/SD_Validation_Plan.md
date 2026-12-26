# MicroSD Storage & Format QA Validation Plan

This test plan validates the three-zone one-way MicroSD architecture (`/sdcard/mirror/`, `/sdcard/backups/`, `/sdcard/export/`, `/sdcard/import/`), USB-C Drive Mode host isolation, empty/freshly formatted drive handling, and on-device SD partitioning/formatting.

---

## 1. Empty / Freshly Formatted SD Card Initialization

### Test 1.1 — Cold boot with empty FAT32 card
1. Insert the freshly erased/reformatted 2 GB MicroSD card and power on the device.
2. Open **`Ctrl+P` → `SD: Mirror & Snapshot Now`** (or inspect `/sdcard` via **`Ctrl+P` → `Lua REPL`** using `ls /sdcard`).
3. **Expected:** Card mounts without errors, Preferences status line shows `SD:<N>Mfree`, and `/sdcard/` automatically contains `mirror/`, `backups/`, `export/`, `import/`, and `README.txt`.

### Test 1.2 — Empty `import/` folder
1. Before adding any files to `/sdcard/import/`, open **`Ctrl+P` → `SD: Import from /sdcard/import...`**.
2. **Expected:** Displays `(/sdcard/import is empty)` cleanly with no errors or crashes; pressing `Esc` returns to Preferences.

### Test 1.3 — Empty project export
1. Create an empty folder in `Ctrl+Q` (`Ctrl+N`), or switch to a folder with no files, then run **`Ctrl+P` → `SD: Export Project...`**.
2. **Expected:** Reports `Export err: No text files in project` and does **not** create an empty file in `/sdcard/export/`.

---

## 2. File Export (`Device → /sdcard/export/`)

### Test 2.1 — Single-file export
1. Open a project with 1 file (`MyNovel/chapter1.txt`), make an unsaved edit (without manually saving first), and run **`Ctrl+P` → `SD: Export [MyNovel]`**.
2. **Expected:** Status shows `Exported: MyNovel_<seq>.txt` (8-digit zero-padded sequence, e.g., `MyNovel_00000001.txt`). The dirty edit is flushed first, and `/sdcard/export/MyNovel_<seq>.txt` contains the full updated contents of `chapter1.txt`.

### Test 2.2 — Multi-file concatenation order & dividers
1. In a project folder, create multiple files (e.g., `01_intro.txt`, `02_middle.txt`, `03_end.md`), including at least one file that does *not* end with a trailing newline.
2. Run **`Ctrl+P` → `SD: Export [<project>]`**.
3. Enter USB-C Drive Mode (`Ctrl+U` or `KEY+BOOT`) and open `/sdcard/export/<project>_<seq>.txt` on a computer.
4. **Expected:** Files are concatenated in alphabetical order with `=== <filename> ===` dividers and clean blank-line separation between chapters (no merged lines).

### Test 2.3 — Export when no project is open
1. Open `Ctrl+P` before opening a document (when `state.project` is unset) and choose **`SD: Export Project...`**.
2. **Expected:** Opens a list of project folders (excluding `_lua`), and exports the selected folder cleanly.

---

## 3. Non-Destructive Backup & Mirror (`Device → /sdcard/mirror/` & `/sdcard/backups/`)

### Test 3.1 — Device edits & snapshots
1. Edit a document, save (`Ctrl+S`), wait >5 minutes (or trigger a `>= 64`-byte deletion / switch files).
2. Verify on SD that `/sdcard/mirror/<project>/<file>` updates and `/sdcard/backups/<project>/<file>.<seq>.bak` (e.g., `chapter1.txt.00000002.bak`) is created, and that sequence numbers stay strictly increasing across a reboot.

### Test 3.2 — Non-destructive on device delete/rename
1. Delete or rename a file or folder on internal flash (e.g., via Lua REPL `rm` / `mv`).
2. **Expected:** Existing copies in `/sdcard/mirror/` and `/sdcard/backups/` are **preserved** (not deleted).

---

## 4. Host Isolation & Messy SD Card Tests (USB-C Drive Mode)

### Test 4.1 — Host modifications inside `mirror/` and `backups/`
1. Open a file on the device and type a line (`"live flash edit"`).
2. Enter USB-C Drive Mode (`Ctrl+U` or `KEY+BOOT`).
3. On the computer:
   - Rename a folder inside `mirror/` (e.g., `MyNovel` → `MyNovel_Renamed`).
   - Edit or delete a file inside `mirror/` and `backups/`.
   - Drop unsupported files (`image.png`, `doc.pdf`) and deeply nested directories (`mirror/a/b/c/d/test.txt`) onto the SD card.
4. Eject safely on the PC (or press `Esc` / `Ctrl+U` / `KEY`).
5. **Expected:** Status shows `USB Drive exited`. Internal `/lfs/projects/` and the active editor buffer (`"live flash edit"`) are **completely untouched**—no duplicate folders, no reloaded/overwritten file, and no errors from unsupported files or deep nesting.

### Test 4.2 — Host deletes everything on SD during USB-C Drive Mode
1. Enter USB-C Drive Mode, delete all folders and `README.txt` on the SD card from the PC, and exit USB-C Drive Mode.
2. **Expected:** Device remounts `/sdcard` and automatically recreates `mirror/`, `backups/`, `export/`, `import/`, and `README.txt` cleanly.

---

## 5. File Import (`/sdcard/import/ → Device`)

### Test 5.1 — Basic `.txt` / `.md` import & normalization
1. Via USB-C Drive Mode, place a `.txt` or `.md` file into `/sdcard/import/` containing UTF-8 smart quotes, em-dashes, CRLF (`\r\n`) line endings, and a filename with spaces (e.g., `My Draft 1.txt`).
2. Exit USB-C Drive Mode, open **`Ctrl+P` → `SD: Import from /sdcard/import...`**, and select `My Draft 1.txt`.
3. **Expected:** Imports atomically into `/lfs/projects/<active_project>/My_Draft_1.txt` (or `Imported/` if no project is open), opens in the editor with plain-ASCII text, mirrors to `/sdcard/mirror/`, and moves the source file to `/sdcard/import/imported/My Draft 1.txt`.

### Test 5.2 — Collision handling (`O` / `K` / `Esc`)
1. Place another copy of the same filename into `/sdcard/import/` and select it in **`SD: Import from /sdcard/import...`**.
2. Verify **`Esc`** cancels back to the import list without modifying `/lfs` or moving the source file.
3. Select it again and press **`K`** (*Keep both*). **Expected:** Saves as `<stem>_1.<ext>` alongside the original.
4. Repeat with **`O`** (*Overwrite*). **Expected:** Replaces the existing file cleanly.

### Test 5.3 — `.lua` script import
1. Drop `CMD_hello.lua` into `/sdcard/import/` and import it via Preferences.
2. **Expected:** Routes automatically to `/lfs/projects/_lua/CMD_hello.lua` (not the active writing project) and is runnable in the Lua REPL (`Ctrl+P` → `Lua REPL`).

### Test 5.4 — Filtering & guardrails
1. In `/sdcard/import/`, place: a hidden file (`.DS_Store` or `._draft.txt`), a subfolder (`nested/note.txt`), an unsupported file (`photo.jpg`), and (if testing size limits) a file > 4 MB.
2. Open **`SD: Import from /sdcard/import...`**.
3. **Expected:** Dotfiles are hidden; unsupported/nested items are excluded with a `[N unsupported item(s) skipped]` notice; selecting a > 4 MB file (or a file exceeding free LittleFS space) fails safely with `Import err: File exceeds 4 MB limit` / `Not enough flash space` without affecting `/lfs`.

---

## 6. On-Device SD Format UI (`Ctrl+P` → `SD: Format SD Card...`)

### Test 6.1 — Countdown abort ("any key to abort")
1. Select **`SD: Format SD Card...`** → **`Quick Format (MBR + FAT32)`** → press **`Y`** or **`Enter`** on the confirmation screen.
2. Verify releasing **`Y`/`Enter`** does *not* immediately abort.
3. During the 10-second countdown, press a keyboard key (repeat once with an onboard button such as `KEY` or `BOOT`).
4. **Expected:** Countdown aborts immediately with `SD format aborted`, and SD contents remain untouched.

### Test 6.2 — Erase toggle & Quick Format + Progress Bar
1. On the confirm screen, press **`E`** to verify Erase toggles between `OFF (Quick MBR + FAT32)` and `ON (Full wipe + FAT32)`.
2. Confirm Quick Format and let the 10-second countdown reach `0`.
3. **Expected:** Live progress bar advances smoothly with stage text and elapsed seconds, finishes with `SD card formatted`, and automatically initializes `mirror/`, `backups/`, `export/`, `import/`, and `README.txt` on the newly formatted card.

### Test 6.3 — Full Erase & Format
1. Repeat selecting **`Erase & Format (Full Wipe)`** and let it finish.
2. **Expected:** Erase progress steps through 0–100%, formats MBR + FAT32, mounts cleanly, and creates the empty 4-folder layout + `README.txt`.

### Test 6.4 — No card inserted
1. Remove the MicroSD card and select **`Quick Format`**, **`SD: Export`**, or **`SD: Import`**.
2. **Expected:** Reports `No MicroSD card detected` / `No MicroSD card` / `(No MicroSD card mounted)` cleanly without crashing.
