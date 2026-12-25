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
- LuaWriterDeck boots straight to your last open project, file, and cursor position.

## 3. Pair a Bluetooth Keyboard

1. Put your BLE keyboard into pairing mode.
2. Short-press **`BOOT`** (top-right button)—or press **`Ctrl+P`** and select **`BLE: Scan & Pair Keyboard`**.
3. Wait for the bottom-right footer to change from `BLE:scanning` / `BLE:connecting` to **`KBD`**.
   - If the footer shows **`PIN: 123456`**, type that 6-digit code on the keyboard and press **`Enter`**.
4. Paired keyboards are saved and reconnect automatically on reboot or wake.

## 4. Open a New Project

1. Press **`Ctrl+O`** to open the Project & File Browser.
2. Press **`Backspace`** (or select `.. (All Projects)` and press **`Enter`**) to go to the Projects list.
3. Press **`Ctrl+N`**, type a project name, and press **`Enter`** to create and open the project.
4. Press **`Ctrl+N`** again, enter a filename (`.txt` is added if omitted), and press **`Enter`** to start writing.

## 5. Open Preferences & Set Font

1. Press **`Ctrl+P`** to open the **Settings & Fonts** page.
2. Use **`Up`** / **`Down`** to highlight a **`Font:`** entry (the current font is marked with `*`).
3. Press **`Enter`** to apply the font and return to your document.
   - *Shortcut: short-press **`KEY`** (top-left button) at any time to cycle through all 9 built-in fonts.*

---

For everything else, see the [USER_GUIDE.md](USER_GUIDE.md).
