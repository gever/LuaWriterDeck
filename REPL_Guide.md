# LuaWriterDeck REPL Programmer's Guide

Welcome to the **LuaWriterDeck** Lua 5.4 programming environment. You can run interactive expressions, write standalone graphics or utility scripts in `/lfs/projects/_lua/`, and add your own shell-like `CMD_*.lua` commands directly on the device.

---

## 1. Quick Start in the REPL

Open the REPL from **`Ctrl+P` → `Lua REPL (Interactive Shell)`**.

- **Interactive Lua:** Type any Lua expression or statement (`1 + 2`, `for i=1,5 do print(i) end`). Multi-line blocks automatically prompt with `>> `.
- **Shell commands:** Type `help`, `ls`, `cd`, `cat`, `edit <file.lua>`, `run <file.lua>`, `clear`, `exit`.
- **Editing scripts on-device:** Run `edit spiral.lua` to open `/lfs/projects/_lua/spiral.lua` in the full text editor. Use **`Ctrl+P` → `Lua REPL`** to save and jump straight back to the REPL.
- **Built-in graphics benchmark:** Run `run turtle_test` in the REPL to view the pre-seeded graphics showcase and measure `display.line`, `turtle.fd`, `display.circle`, `turtle.circle`, and `turtle.update` throughput.
- **Interrupting running code:** Press **`Ctrl+C`** to abort a running script or loop cleanly.

### REPL & Canvas Keyboard Shortcuts

| Mode | Key | Action |
| :--- | :--- | :--- |
| **REPL** | `Enter` / `KP_Enter` | Evaluate expression, statement, or shell command |
| **REPL** | `Up` / `Down` | Browse command history (up to 32 entries) |
| **REPL** | `PageUp` / `PageDown` | Scroll output buffer |
| **REPL** | `Left` / `Right` / `Home` / `End` | Move cursor on input line (also `Ctrl+A` / `Ctrl+E`) |
| **REPL** | `F4` | Switch to **Canvas View** to inspect the persistent turtle canvas |
| **REPL** | `Ctrl+L` | Clear REPL output buffer |
| **REPL** | `Ctrl+C` | Clear current line / cancel multi-line block / abort running script |
| **REPL** | `Ctrl+D` | Exit REPL (when input line is empty) |
| **REPL** | `Ctrl+P` | Open Preferences menu and return to REPL |
| **Canvas** | `Esc` / `Enter` / `Space` / `F4` / `q` / `Backspace` / `KEY` | Return from Canvas View to REPL |

---

## 2. Turtle Graphics (Batch Mode)

LuaWriterDeck provides a built-in **`turtle`** module (available globally in the REPL and via `require("turtle")`) designed specifically for **Batch Mode** rendering on the reflective monochrome ST7305 display.

### Understanding Batch Mode & `turtle.update()`

On the ST7305 RLCD, every full-screen SPI refresh (`display.flush()`) waits for DMA and vertical sync (`TE`), which limits screen updates to roughly 30 refreshes per second. If every tiny 1-pixel or short segment flushed immediately, fractals and spirals would stutter and crawl.

Instead, **`turtle` operates in Batch Mode**:
1. **Offscreen Drawing:** All drawing operations (`fd`, `bk`, `setpos`, `circle`, `dot`, `write`, `clear`, `reset`) render at full C speed into a **persistent 15 KB offscreen canvas buffer** in PSRAM—nothing touches the physical screen yet.
2. **Explicit Flush with `turtle.update()`:** Call `turtle.update()` when your batch of strokes is ready to be shown. `turtle.update()` copies the offscreen canvas to the screen buffer, overlays the non-destructive turtle cursor triangle (if visible), and pushes the frame to the panel.
3. **Why the canvas persists:** Because the canvas lives in its own 15 KB buffer separate from the REPL text screen, you can switch back and forth between the REPL and Canvas View (`F4`)—or type commands one line at a time—without losing your drawing.

#### When to use `turtle.update()` vs `turtle.done()` vs `turtle.show()`

| Function | Behavior | When to Use |
| :--- | :--- | :--- |
| **`turtle.update()`** | Blits the offscreen canvas + turtle cursor and flushes to the screen immediately. | Use at the end of a drawing batch, or inside a loop when building multi-frame / interactive apps (`while true do ... turtle.update() ... input.poll(...) end`). If a REPL command or script calls `turtle.update()` and does not call `input.poll()` afterward, the REPL automatically holds the Canvas View on screen until you press a key. |
| **`turtle.done()`** *(alias `turtle.wait()`)* | Calls `turtle.update()` and blocks until you press a dismiss key (`Space`, `Enter`, `Esc`, `F4`, `q`, `Ctrl+C`, or onboard `KEY`). | Use at the end of standalone scripts—or between "slides" in a multi-page script—when you want execution to pause while the user views the artwork. |
| **`turtle.show()`** | Displays the current offscreen canvas in Canvas View without adding any new strokes. | Useful in the REPL (or press **`F4`**) to inspect your canvas after running incremental commands. |

### Coordinate System & Angles

* **Origin `(0, 0)`:** Center of the screen (`200, 150` in landscape `400×300`; `150, 200` in portrait `300×400`).
* **Axes:** `+x` is right, `+y` is **up** (standard Cartesian / Logo convention).
* **Angles (`heading`):** `0°` points **Up (North)**, `90°` points **Right (East)**, `180°` points **Down (South)**, `270°` points **Left (West)**.
  * `rt(deg)` turns **clockwise**; `lt(deg)` turns **counterclockwise**.
* **Lua Keyword Note:** `goto` is a reserved keyword in Lua 5.4, so use **`turtle.setpos(x, y)`** or **`turtle.goto_xy(x, y)`** instead of `turtle.goto(...)`.

### Colors

The RLCD is 1-bit monochrome (`true` = black ink, `false` = white). `turtle.pencolor()` and `turtle.bgcolor()` also accept convenient strings and numbers:
* `true`, `"black"`, `"b"`, `"ink"`, `1` → Black pixel
* `false`, `"white"`, `"w"`, `0` → White pixel
* `"fg"` → Current theme foreground (`true` in Light Mode, `false` in Dark Mode)
* `"bg"` → Current theme background (`false` in Light Mode, `true` in Dark Mode)

`turtle.reset()` automatically uses the active Light/Dark theme (`"bg"` background, `"fg"` pen).

### `turtle` API Reference

#### Canvas & Batch Display
* `turtle.reset([bg_color])` — Clears canvas to `bg_color` (default theme `"bg"`), moves to `(0, 0)`, heading `0°`, pen down, size `1`, color `"fg"`, cursor visible.
* `turtle.clear([bg_color])` — Clears canvas without moving the turtle or changing pen state.
* `turtle.bgcolor([color])` — Gets or sets background color (passing a color also clears the canvas to that color).
* `turtle.update()` — Copies canvas + visible turtle cursor(s) to the screen and flushes to the RLCD.
* `turtle.done()` / `turtle.wait()` — Calls `turtle.update()` and waits for a dismiss key.
* `turtle.show()` — Presents the preserved canvas in Canvas View.
* `turtle.bounds()` — Returns `min_x, max_x, min_y, max_y, width, height` for the current screen orientation.

#### Movement & Heading
* `turtle.fd(dist)` / `turtle.forward(dist)` — Move forward by `dist` pixels.
* `turtle.bk(dist)` / `turtle.backward(dist)` / `turtle.back(dist)` — Move backward by `dist` pixels.
* `turtle.lt(deg)` / `turtle.left(deg)` — Turn counterclockwise by `deg` degrees.
* `turtle.rt(deg)` / `turtle.right(deg)` — Turn clockwise by `deg` degrees.
* `turtle.setpos(x, y)` / `turtle.setposition(x, y)` / `turtle.goto_xy(x, y)` — Move to `(x, y)` (drawing if pen is down).
* `turtle.setx(x)` / `turtle.sety(y)` — Move along one axis.
* `turtle.seth(deg)` / `turtle.setheading(deg)` — Set absolute heading (`0°` = Up).
* `turtle.home()` — Move to `(0, 0)` (respecting pen state) and set heading `0°`.

#### Pen, Shapes & Text
* `turtle.pu()` / `turtle.penup()` / `turtle.up()` — Lift pen (move without drawing).
* `turtle.pd()` / `turtle.pendown()` / `turtle.down()` — Lower pen (draw on move).
* `turtle.isdown()` — Returns `true` if pen is down.
* `turtle.pencolor([color])` — Gets or sets pen color (`true` = black, `false` = white).
* `turtle.pensize([w])` / `turtle.width([w])` — Gets or sets pen thickness (`1..16`, default `1`).
* `turtle.dot([diameter [, color]])` — Draws a filled circle at the current position (draws even when pen is up).
* `turtle.circle(radius [, extent [, steps]])` — Draws a circular arc of `extent` degrees (default `360`). Positive `radius` curves left (CCW); negative `radius` curves right (CW).
* `turtle.write(text [, move [, font_id]])` — Draws text at the current turtle position; if `move` is `true`, advances `x` by text width.

#### State, Cursor & Helpers
* `turtle.pos()` / `turtle.position()` — Returns `x, y`.
* `turtle.xcor()`, `turtle.ycor()`, `turtle.heading()` — Query individual state values.
* `turtle.showturtle()` / `turtle.st()`, `turtle.hideturtle()` / `turtle.ht()`, `turtle.isvisible()` — Show/hide the non-destructive triangular cursor (visible only on screen, never burned into the canvas).
* `turtle.new()` — Creates an independent turtle instance sharing the same canvas (call methods with `:`, e.g., `local t = turtle.new(); t:fd(40)`).
* `turtle.globals([env])` — Imports short names (`fd`, `bk`, `lt`, `rt`, `pu`, `pd`, `setpos`, `home`, `reset`, `update`, `done`, `tclear`, etc.) into the REPL environment for rapid interactive typing without shadowing the REPL `clear` command.

### Examples

**1. Interactive line-by-line in the REPL:**
```lua
> turtle.globals()
> reset()
> for i = 1, 5 do fd(90); rt(144) end
> update()
```
*(Press `Space` or `Esc` to return to the REPL; press `F4` anytime to view your canvas again.)*

**2. Batch fractal script (`/lfs/projects/_lua/tree.lua`):**
```lua
local t = turtle
t.reset()
t.ht()

local function branch(len)
    if len < 5 then return end
    t.fd(len)
    t.lt(25)
    branch(len * 0.72)
    t.rt(50)
    branch(len * 0.72)
    t.lt(25)
    t.bk(len)
end

t.pu()
t.setpos(0, -120)
t.pd()
branch(65)
t.done()
```

**3. Multi-frame interactive app using `turtle.update()` + `input.poll()`:**
```lua
turtle.reset()
local angle = 0
while true do
    turtle.clear()
    turtle.pu(); turtle.home(); turtle.seth(angle); turtle.pd()
    for i = 1, 4 do
        turtle.fd(80)
        turtle.rt(90)
    end
    turtle.update()

    local ev = input.poll(40)
    if ev and ev.type == "key" and ev.pressed then
        if ev.key == "Escape" then break end
    end
    angle = (angle + 5) % 360
end
```

---

## 3. Low-Level Graphics API (`display`)

For pixel-exact UI, charts, or sprites, you can call `display.*` directly (coordinates use top-left `(0, 0)`):

| Function | Description |
| :--- | :--- |
| `display.width()`, `display.height()` | Panel dimensions (`400, 300` landscape; `300, 400` portrait) |
| `display.rotation()`, `display.set_rotation(rot)` | Get/set `"landscape"` or `"portrait"` |
| `display.clear([black])` | Fill active buffer (`false` = white, `true` = black) |
| `display.pixel(x, y [, black])` | Set pixel (`black` defaults to `true`) |
| `display.line(x0, y0, x1, y1 [, black])` | Clipped Bresenham line (`black` defaults to `true`) |
| `display.hline(x, y, w [, black])` | Fast horizontal line |
| `display.vline(x, y, h [, black])` | Fast vertical line |
| `display.rect(x, y, w, h [, black [, fill]])` | Outline or filled rectangle |
| `display.circle(cx, cy, r [, black [, fill]])` | Outline or filled circle (`black` defaults to `true`) |
| `display.text(x, y, str [, black])` | Draw text using active font; returns `x` advance in px |
| `display.measure(str)` | Returns `width_px, line_height_px` |
| `display.font()` | Returns `id, display_name, line_height` |
| `display.set_font(id)` | Set active font; returns `true` or `false, err` |
| `display.list_fonts()` | Array of `{id, name, line_height, monospace}` |
| `display.target([mode])` | Get/set draw target (`"screen"` or `"canvas"`) |
| `display.canvas_blit()` | Copy the 15 KB offscreen canvas to the active screen buffer |
| `display.flush()` | Push active screen buffer over SPI to the ST7305 panel |

---

## 4. Input, System, RTC & BLE APIs

### `input`
* `input.poll([timeout_ms])` — Polls input queue (`0` = non-blocking default, `-1` = wait indefinitely). Returns `nil` or an event table:
  * **Keyboard:** `{type="key", key=str, char=str|nil, code=int, pressed=bool, ctrl=bool, shift=bool, alt=bool}`
  * **Hardware Button:** `{type="button", button="key"|"boot"|"key_boot", long_press=bool}`
  * **BLE State:** `{type="ble", state="idle"|"scanning"|"connecting"|"connected"|"disconnected", name=str, addr=str}`

### `sys`
* `sys.battery()` — Returns `voltage, percent`
* `sys.uptime_ms()` — Milliseconds since boot
* `sys.free_mem()` — Returns `{internal=bytes, psram=bytes}`
* `sys.sleep_ms(ms)` — Delay in milliseconds (interruptible via `Ctrl+C` in REPL)
* `sys.log(msg)` — Write `[lua] <msg>` to ESP-IDF serial log

### `rtc`
* `rtc.get()` — Returns `{year, month, day, hour, min, sec, weekday, valid}` or `nil`
* `rtc.set({year=..., month=..., day=..., hour=..., min=..., [sec=0, weekday=0]})` — Returns `bool`
* `rtc.iso()` — Returns `"YYYY-MM-DD HH:MM:SS"` (suffixed with `*` if clock invalid)

### `ble`
* `ble.status()` — Returns `{state, connected, name, addr}`
* `ble.scan([seconds])` — Start BLE HID scan (default `5` s); returns `bool`
* `ble.forget()` — Clear bonded keyboards from NVS; returns `bool`

---

## 5. Filesystem, Text Engine, MicroSD & USB APIs

### `fs` (LittleFS `/lfs` and FatFs `/sdcard`)
* `fs.exists(path)`, `fs.is_dir(path)`, `fs.mkdir(path)`
* `fs.list(dir)` — Returns array of `{name, is_dir, size}`
* `fs.read(path)` — Returns file contents as a string, or `nil`
* `fs.write_atomic(path, data)` — Atomic temp-write + `fsync` + rename; returns `bool`
* `fs.remove(path [, recursive])` — Remove file or directory; returns `bool`
* `fs.rename(old_path, new_path)` — Rename/move; returns `bool`
* `fs.info()` — Returns `total_bytes, used_bytes` for `/lfs`

### `text` & `TextDoc` (PSRAM Piece-Table Editor Engine)
* `text.new()`, `text.open(path)` -> `doc` (or `nil, err`), `text.wal_inspect(wal_path)` -> `doc_path, rec_count`
* `doc:load(path)`, `doc:save(path)`, `doc:close()`
* `doc:len()`, `doc:dirty()`, `doc:word_count()`, `doc:sub(pos, len)`
* `doc:insert(pos, str)`, `doc:delete(pos, len)`, `doc:undo()`, `doc:redo()`
* `doc:prev_word(pos)`, `doc:next_word(pos)`
* `doc:layout(max_width_px)`, `doc:line_count()`, `doc:line(line_1)` -> `txt, start, len`
* `doc:pos_to_line_col(pos)` -> `line_1, col_bytes, col_px`
* `doc:line_px_to_pos(line_1, target_px)` -> `pos`
* `doc:find(query [, start_pos [, forward [, case_sensitive]]])` -> `pos` or `nil`
* `doc:set_wal(wal_path, doc_path)`, `doc:wal_sync()`, `doc:wal_clear()`, `doc:wal_replay(wal_path)`

### `sd` & `usb`
* `sd.mounted()`, `sd.card_present()`, `sd.mount()`, `sd.unmount()`, `sd.info()` -> `total_bytes, free_bytes`
* `sd.mirror_file(project, filename)`, `sd.mirror_all()` -> `copied_count`
* `sd.export_project(project)` -> `filename` (or `nil, err`)
* `sd.list_import()` -> `{files={{name, size}, ...}, skipped=n}`
* `sd.import_file(sd_filename [, target_proj [, mode]])` (`mode`: `0` fail if exists, `1` overwrite, `2` keep both)
* `sd.snapshot_file(project, filename [, max_keep])`, `sd.snapshot_doc(doc, project, filename [, max_keep])`
* `sd.format_start(erase)` -> `ok [, err]`, `sd.format_status()` -> `{active, done, ok, percent, stage, error}`
* `usb.msc_enter()`, `usb.msc_exit()`, `usb.msc_active()`, `usb.msc_status()` -> `{active, attached, ejected}`

---

## 6. REPL Shell Commands & Custom `CMD_*.lua` Scripts

### Built-in REPL Shell Helpers
* **Navigation & Files:** `pwd`, `cd [dir]`, `ls [dir]`, `cat <file>`, `mkdir <dir>`, `touch <file>`, `cp <src> <dst>`, `mv <src> <dst>`, `rm [-r] <path>`, `df`
* **Scripts & Control:** `run <file.lua>`, `edit <file.lua>`, `dofile(path)`, `loadfile(path)`, `clear` / `cls`, `help`, `exit` / `quit`, `resolve(path)`

### Writing Custom `CMD_*.lua` Commands
Any file named `/lfs/projects/_lua/CMD_<name>.lua` is automatically discovered when entering the REPL (or running `help`) and can be invoked directly as `<name> [args...]`. Arguments arrive as strings via Lua's vararg `...` (see `/lfs/projects/_lua/CMD_type.lua` for an example).
