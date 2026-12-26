# LuaWriterDeck Quick Start

## 1. Hardware Keys (Top Edge, Left to Right)

Looking at the screen in default landscape orientation, the three buttons along the top edge are:

| Position | Label | Function |
| :--- | :--- | :--- |
| **Left** | **`KEY`** | Short press: cycle fonts (or exit USB-C Drive Mode). Long press (≥ 0.7 s): toggle landscape / portrait. |
| **Middle** | **`PWR`** | Short press: power on. Long press (~2 s): power off. |
| **Right** | **`BOOT`** | Short press: scan & pair BLE keyboard. Long press (≥ 0.7 s): forget paired keyboards. |

*(Hold **`KEY + BOOT`** together briefly to toggle USB-C Drive Mode.)*

## 2. Power On

- Short-press **`PWR`** (middle button on the top edge), or connect a **USB-C** cable.
  - *First time or after inserting an 18650 battery, plug in USB-C briefly if `PWR` alone does not wake the board.*
- On a fresh install, LuaWriterDeck starts on the **Folders** list. Once you open a file, future boots resume straight to your last folder, file, and cursor position.

## 3. Pair a Bluetooth Keyboard

1. Put your BLE keyboard into pairing mode.
2. Short-press **`BOOT`** (top-right button)—or press **`Ctrl+P`** and select **`BLE: Scan & Pair Keyboard`**.
3. Wait for the bottom-right footer to change from `BLE:scanning` / `BLE:connecting` to **`KBD`**.
   - If the footer shows **`PIN: 123456`**, type that 6-digit code on the keyboard and press **`Enter`**.
4. Paired keyboards are saved and reconnect automatically on reboot or wake.

## 4. Understand the Display

There are three important areas of the display:
1. Title Bar - the file name, the word count, and the battery percentage.
2. Middle - text editing areas.
3. Status Bar - the bottom line of the screen is for hints and prompts. For example if you hit <ctrl>-F to find something in your text, you are typing the search text into the status bar.

## 5. Open the Sample Folder

1. The currently selected folder is highlighted, hit <enter> to open that folder.

## 6. Open the Sample text file

1. The currently selected text file in the folder is highlighted, hit <enter> to open that file.

## 7. Working in, and exiting, the text editor

Like a typewriter, you kind of just type stuff and it goes into the document.
1. Arrow keys move you around line by line.
2. Backspace to delete stuff.
3. Home and End keys take you to the begining and end of the current line.
4. PgUp and PgDn jump by whole pages.
5. <ctrl>-F to find stuff.
6. To exit the editor and return to Folder view, hit <ctrl>-Q

## 8. Open a New Folder

1. Only when you are in Folder view
2. Press **`Ctrl+N`**, type a folder name, and press **`Enter`** to create and open the folder.

## 5. Open a New Text File

1. When you are in a Folder
2. Press **`Ctrl+N`**, enter a filename (`.txt` is added if omitted), and press **`Enter`** to start writing.

## 5. Open Preferences & Set Font

1. Press **`Ctrl+P`** to open the **Preferences** page.
2. Select **`Change Font [<current>]`** and press **`Enter`** to open the font list.
3. Use **`Up`** / **`Down`** to highlight a font (the current font is marked with `*`), then press **`Enter`** to apply it and return to your document.
   - *Shortcut: short-press **`KEY`** (top-left button) at any time to cycle through all 9 built-in fonts.*

---

For everything else, see the [USER_GUIDE.md](USER_GUIDE.md).
