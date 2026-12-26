# Monotonic Sequence Counter QA Validation Plan

This validation plan verifies the NVS-backed 8-digit zero-padded monotonic counter (`sd_seq` in NVS namespace `"deck"`, formatted as `%08llu`) used for MicroSD backup snapshots and project exports instead of RTC timestamps.

*(See [SD_Validation_Plan.md](SD_Validation_Plan.md) for broader MicroSD layout, export, import, USB-C Drive Mode, and formatting tests.)*

---

## 1. Initial Sequence & Formatting

### Test 1.1 — First snapshot and export on a fresh device
1. Flash with `idf.py erase-flash` (or start with fresh NVS + formatted SD card).
2. Open `MyNovel/chapter1.txt`, make an edit, and trigger a snapshot (e.g., switch files or run `sd.snapshot_file("MyNovel", "chapter1.txt")` in **`Ctrl+P` → `Lua REPL`**).
3. Run **`Ctrl+P` → `SD: Export [MyNovel]`**.
4. Inspect `/sdcard/backups/MyNovel/` and `/sdcard/export/` via Lua REPL (`ls`) or USB-C Drive Mode.
5. **Expected:**
   - First snapshot is named `chapter1.txt.00000001.bak`.
   - Export file is named `MyNovel_00000002.txt`.
   - Sequence numbers are strictly 8-digit zero-padded (`%08llu`) and monotonically increasing across both backups and exports.

---

## 2. Deduplication (No Wasted Sequence Numbers)

### Test 2.1 — Identical file does not increment counter
1. Record the latest backup number in `/sdcard/backups/MyNovel/` (e.g., `00000002`).
2. Without editing `chapter1.txt`, trigger two no-op snapshots (for example, `sd.snapshot_file("MyNovel", "chapter1.txt")` twice in the Lua REPL, or switching files without editing).
3. Make one character edit to `chapter1.txt`, save (`Ctrl+S`), and trigger a new snapshot.
4. **Expected:**
   - No duplicate `.bak` files are created for the unchanged file.
   - The next snapshot after editing is `chapter1.txt.00000003.bak` (counter did **not** skip numbers during no-op checks).

---

## 3. Persistence Across Power Cycles & RTC Independence

### Test 3.1 — Reboot and power-off persistence (no RTC / no coin cell)
1. Ensure the RTC is unset or invalid (e.g., after power removal without a coin cell; `rtc.iso()` in Lua REPL shows `*` or 2000-01-01).
2. Trigger a snapshot or export and note its sequence number (`N`, e.g., `00000003`).
3. Power off the device completely (`PWR` long press ~2 s, or unplug USB-C and remove 18650 for 10 seconds), then power back on.
4. Make an edit and trigger a snapshot and an export.
5. **Expected:**
   - New files receive `N + 1` (`00000004`) and `N + 2` (`00000005`).
   - Sequence never resets to `00000001` or `boot-*`.

### Test 3.2 — Shared counter across projects and SD card swaps
1. Note the current highest sequence (`N`) on SD Card A.
2. Swap in a freshly formatted empty SD Card B, edit a different project (`ProjectB/notes.txt`), and trigger a snapshot + export.
3. **Expected:** Card B receives `N + 1` and `N + 2` (persisted in internal NVS), keeping IDs globally monotonic across cards.

---

## 4. Chronological Sorting & Snapshot Pruning (`max_keep = 20`)

### Test 4.1 — Pruning deletes oldest snapshots across reboots
1. Using the Lua REPL (or repeated edits + saves across multiple reboots), create 22 distinct snapshots of `MyNovel/chapter1.txt` (each with changed content so deduplication doesn't skip it, e.g., `00000001` through `00000022`).
2. Power-cycle midway (e.g., after snapshot 12) so half the snapshots come from Boot 1 and half from Boot 2.
3. List `/sdcard/backups/MyNovel/` (`ls /sdcard/backups/MyNovel`).
4. **Expected:**
   - Exactly **20** `.bak` files remain for `chapter1.txt` (`SNAPSHOT_MAX_KEEP = 20`).
   - The oldest two (`00000001` and `00000002`) were deleted; `00000003` through `00000022` remain in exact ascending order.

### Test 4.2 — Pre-large-delete snapshot uses monotonic counter
1. Open a document with >100 bytes, delete >= 64 bytes continuously (e.g., hold `Backspace`), and inspect `/sdcard/backups/<project>/`.
2. **Expected:** A pre-delete snapshot (`<file>.<seq>.bak`) is saved with the next monotonic sequence number before the deletion is persisted.

---

## 5. NVS Reset / `erase-flash` High-Water Recovery

### Test 5.1 — High-water recovery for backups after NVS wipe
1. Have an SD card containing existing backups up to e.g. `chapter1.txt.00000025.bak`.
2. Wipe internal flash (`idf.py erase-flash`) and reflash the firmware (resetting NVS `sd_seq` back to `0`).
3. Insert the SD card, edit `MyNovel/chapter1.txt`, and trigger a snapshot.
4. **Expected:** Firmware detects `00000025` as the existing high-water mark in `/sdcard/backups/MyNovel/` and writes `chapter1.txt.00000026.bak` (does **not** overwrite `00000001` or create `00000001` that would be pruned out of order).

### Test 5.2 — High-water recovery for exports after NVS wipe
1. With existing exports in `/sdcard/export/` up to e.g. `MyNovel_00000030.txt` and freshly erased NVS (`idf.py erase-flash` + reflash), export `MyNovel` via **`Ctrl+P` → `SD: Export [MyNovel]`**.
2. **Expected:** Firmware scans `/sdcard/export/` for `MyNovel_<digits>.txt`, advances past `00000030`, and writes `MyNovel_00000031.txt` without overwriting any prior export.

---

## 6. Empty / Missing SD Edge Cases

### Test 6.1 — Export fails cleanly without burning sequence ID
1. Remove the SD card (or select an empty project folder with 0 files) and trigger **`SD: Export`**.
2. Insert the SD card (or switch to a non-empty project) and export.
3. **Expected:** The failed export does not advance the NVS counter; the subsequent valid export receives the next expected sequential number.
