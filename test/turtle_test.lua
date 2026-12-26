-- turtle_test.lua: Graphics demonstration and performance benchmark for LuaWriterDeck.
-- Run from the Lua REPL with: run turtle_test

local t = turtle
local min_x, max_x, min_y, max_y, scr_w, scr_h = t.bounds()

local function rate(count, ms)
    if ms <= 0 then return count * 1000 end
    return math.floor((count * 1000) / ms + 0.5)
end

-- ==================== Slide 1: Visual Showcase ====================

t.reset()
t.ht()

-- Outer double border using pensize() and setpos()
local pad = 10
local bx0, bx1 = min_x + pad, max_x - pad
local by0, by1 = min_y + pad, max_y - pad

t.pensize(3)
t.pu(); t.setpos(bx0, by1); t.pd()
t.setpos(bx1, by1); t.setpos(bx1, by0); t.setpos(bx0, by0); t.setpos(bx0, by1)

t.pensize(1)
for _, pt in ipairs({ {bx0, by1}, {bx1, by1}, {bx1, by0}, {bx0, by0} }) do
    t.pu(); t.setpos(pt[1], pt[2]); t.dot(9)
end

-- Title & footer hint
t.pu()
t.setpos(bx0 + 10, by1 - 8)
t.write("Turtle Graphics Showcase", false, "mono-16b")

t.setpos(bx0 + 10, by0 + 22)
t.write("Press Space/Enter for benchmarks...", false, "mono-16")

-- Center rosette + star burst scaled to fit portrait or landscape
local radius = math.floor(math.min(scr_w, scr_h) * 0.28)
local petals = 18

t.pu(); t.home(); t.pd()
for i = 1, petals do
    t.circle(math.floor(radius * 0.45))
    t.rt(360 / petals)
end

-- 12-point star overlay around center
t.pu(); t.home(); t.pd()
local star_len = math.floor(radius * 1.45)
t.pu(); t.bk(math.floor(star_len * 0.5)); t.lt(15); t.pd()
for i = 1, 12 do
    t.fd(star_len)
    t.rt(150)
end

-- Show turtle cursor at a clean resting spot
t.pu()
t.setpos(bx1 - 24, by0 + 18)
t.seth(45)
t.st()
t.done()

-- ==================== Slide 2: Performance Benchmarks ====================

print("=== Turtle & Display Benchmarks (" .. scr_w .. "x" .. scr_h .. ") ===")

-- 1. Raw display.line() on offscreen canvas
local n_raw_lines = 2000
display.target("canvas")
display.clear(false)
local t0 = sys.uptime_ms()
for i = 1, n_raw_lines do
    local a = (i * 17) % scr_w
    local b = (i * 31) % scr_h
    display.line(a, b, scr_w - 1 - a, scr_h - 1 - b, true)
end
local dt_raw_lines = sys.uptime_ms() - t0
display.target("screen")

-- 2. Turtle fd/rt lines (includes Lua trig + turtle state + C line)
local n_turtle_lines = 600
t.reset()
t.ht()
t0 = sys.uptime_ms()
for i = 1, n_turtle_lines do
    t.fd(20 + (i % 80))
    t.rt(73)
end
local dt_turtle_lines = sys.uptime_ms() - t0

-- 3. Raw display.circle() outline + filled on offscreen canvas
local n_raw_circles = 400
display.target("canvas")
display.clear(false)
t0 = sys.uptime_ms()
for i = 1, n_raw_circles do
    local cx = (i * 29) % scr_w
    local cy = (i * 19) % scr_h
    local r = 5 + (i % 35)
    display.circle(cx, cy, r, true, (i % 4) == 0)
end
local dt_raw_circles = sys.uptime_ms() - t0
display.target("screen")

-- 4. Turtle circle() arcs (polygon approximation via turtle steps)
local n_turtle_circles = 60
t.reset()
t.ht()
t0 = sys.uptime_ms()
for i = 1, n_turtle_circles do
    t.circle(30 + (i % 25))
    t.rt(360 / n_turtle_circles)
end
local dt_turtle_circles = sys.uptime_ms() - t0

-- 5. Full-frame turtle.update() (canvas blit + SPI/TE flush)
local n_flushes = 10
t0 = sys.uptime_ms()
for i = 1, n_flushes do
    t.update()
end
local dt_flush = sys.uptime_ms() - t0

local r_raw_line    = rate(n_raw_lines, dt_raw_lines)
local r_trt_line    = rate(n_turtle_lines, dt_turtle_lines)
local r_raw_circ    = rate(n_raw_circles, dt_raw_circles)
local r_trt_circ    = rate(n_turtle_circles, dt_turtle_circles)
local avg_flush_ms  = dt_flush / n_flushes
local max_fps       = (dt_flush > 0) and ((n_flushes * 1000) / dt_flush) or 0

local results_log = {
    string.format("display.line   : %6d /s (%d in %dms)", r_raw_line, n_raw_lines, dt_raw_lines),
    string.format("turtle.fd line : %6d /s (%d in %dms)", r_trt_line, n_turtle_lines, dt_turtle_lines),
    string.format("display.circle : %6d /s (%d in %dms)", r_raw_circ, n_raw_circles, dt_raw_circles),
    string.format("turtle.circle  : %6d /s (%d in %dms)", r_trt_circ, n_turtle_circles, dt_turtle_circles),
    string.format("turtle.update  : %.1f ms (%.1f FPS)", avg_flush_ms, max_fps),
}

local results_card = {
    string.format("disp.line : %6d/s (%dms)", r_raw_line, dt_raw_lines),
    string.format("trtl.line : %6d/s (%dms)", r_trt_line, dt_turtle_lines),
    string.format("disp.circ : %6d/s (%dms)", r_raw_circ, dt_raw_circles),
    string.format("trtl.circ : %6d/s (%dms)", r_trt_circ, dt_turtle_circles),
    string.format("update()  : %.1fms (%.1f FPS)", avg_flush_ms, max_fps),
}

for _, line in ipairs(results_log) do
    print(line)
    sys.log(line)
end

-- Render clean benchmark summary card on canvas
t.reset()
t.ht()
t.pensize(2)
t.pu(); t.setpos(bx0, by1); t.pd()
t.setpos(bx1, by1); t.setpos(bx1, by0); t.setpos(bx0, by0); t.setpos(bx0, by1)
t.pensize(1)

local y_cur = by1 - 10
t.pu(); t.setpos(bx0 + 8, y_cur); t.write("Graphics Benchmarks", false, "mono-16b")
y_cur = y_cur - 22
t.pu(); t.setpos(bx0 + 8, y_cur); t.pd(); t.setpos(bx1 - 8, y_cur)
y_cur = y_cur - 12

for _, line in ipairs(results_card) do
    t.pu(); t.setpos(bx0 + 8, y_cur)
    t.write(line, false, "mono-16")
    y_cur = y_cur - 24
end

t.pu(); t.setpos(bx0 + 8, by0 + 22)
t.write("Space/Esc to return", false, "mono-16")
t.done()
