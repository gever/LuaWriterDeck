-- LuaWriterDeck Goal 2 Bring-Up & Hardware Scratchpad
-- Controls:
--   KEY short press : cycle built-in fonts
--   KEY long press  : toggle landscape (400x300) / portrait (300x400)
--   BOOT short press: scan & pair BLE HID keyboard
--   BOOT long press : forget bonded BLE keyboards

local fonts = display.list_fonts()
local default_fid = display.font()
local font_idx = 1
for i, f in ipairs(fonts) do
    if f.id == default_fid then
        font_idx = i
        break
    end
end
local rotation = "landscape"

local lines = {
    "LuaWriterDeck Ready.",
    "Press BOOT to pair a BLE keyboard.",
    "Press KEY to switch font; hold KEY to rotate.",
    ""
}

local function wrap_append_char(ch)
    if ch == "\n" then
        lines[#lines + 1] = ""
        return
    elseif ch == "\b" then
        local cur = lines[#lines]
        if #cur > 0 then
            lines[#lines] = cur:sub(1, #cur - 1)
        elseif #lines > 1 then
            lines[#lines] = nil
        end
        return
    elseif ch == "\t" then
        ch = "    "
    end
    lines[#lines] = lines[#lines] .. ch
end

local function draw_ui()
    local w = display.width()
    local h = display.height()
    local fid, fname, line_h = display.font()
    local volts, pct = sys.battery()
    local ble_st = ble.status()
    local dt = rtc.iso()

    display.clear(false)

    -- Header and footer status bars use mono-16
    local saved_font = fid
    display.set_font("mono-16")
    local header_h = 22
    display.rect(0, 0, w, header_h, true, true)
    local title = string.format("LuaWriterDeck %s", dt:sub(12, 19))
    display.text(6, 3, title, false)

    local right_info = string.format("BAT:%d%%(%.2fV)", pct, volts)
    local rw = display.measure(right_info)
    display.text(w - rw - 6, 3, right_info, false)

    -- Status strip
    local ble_label
    if ble_st.connected then
        ble_label = "KBD:" .. (ble_st.name ~= "" and ble_st.name or "Connected")
    elseif ble_st.state == "connecting" and ble_st.name:sub(1, 4) == "PIN:" then
        ble_label = ble_st.name
    elseif ble_st.state == "scanning" or ble_st.state == "connecting" then
        ble_label = "BLE:" .. ble_st.state
    elseif ble_st.state == "disconnected" then
        ble_label = "BLE:asleep"
    else
        ble_label = "BOOT=pair"
    end

    local footer_h = 22
    display.hline(0, h - footer_h - 1, w, true)
    local footer_left = string.format("%s %dx%d", fid, w, h)
    display.text(6, h - footer_h + 3, footer_left, true)
    local bw = display.measure(ble_label)
    display.text(w - bw - 6, h - footer_h + 3, ble_label, true)

    -- Body text in user-selected font
    display.set_font(saved_font)
    local y = header_h + 6
    local max_y = h - footer_h - line_h - 2
    local max_text_w = w - 12

    -- Simple word/char wrapping for display preview
    local visual_lines = {}
    for _, raw in ipairs(lines) do
        if raw == "" then
            visual_lines[#visual_lines + 1] = ""
        else
            local cur = ""
            for i = 1, #raw do
                local c = raw:sub(i, i)
                local test = cur .. c
                if display.measure(test) > max_text_w and #cur > 0 then
                    visual_lines[#visual_lines + 1] = cur
                    cur = c
                else
                    cur = test
                end
            end
            visual_lines[#visual_lines + 1] = cur
        end
    end

    local visible_rows = math.max(1, math.floor((max_y - y) / line_h) + 1)
    local start_row = math.max(1, #visual_lines - visible_rows + 1)
    for idx = start_row, #visual_lines do
        local ln = visual_lines[idx]
        display.text(6, y, ln, true)
        if idx == #visual_lines then
            local cx = 6 + display.measure(ln) + 1
            display.rect(cx, y + 2, 2, line_h - 4, true, true)
        end
        y = y + line_h
    end

    display.flush()
end

sys.log("Lua boot.lua started; available fonts: " .. tostring(#fonts))
draw_ui()

local last_refresh = sys.uptime_ms()
while true do
    local ev = input.poll(500)
    local dirty = false

    while ev ~= nil do
        if ev.type == "button" then
            if ev.button == "key" then
                if ev.long_press then
                    rotation = (rotation == "landscape") and "portrait" or "landscape"
                    display.set_rotation(rotation)
                    sys.log("Rotation -> " .. rotation)
                else
                    font_idx = (font_idx % #fonts) + 1
                    display.set_font(fonts[font_idx].id)
                    sys.log("Font -> " .. fonts[font_idx].id)
                end
                dirty = true
            elseif ev.button == "boot" then
                if ev.long_press then
                    ble.forget()
                    sys.log("Cleared BLE bonds")
                else
                    ble.scan(6)
                    sys.log("Started BLE HID scan")
                end
                dirty = true
            end
        elseif ev.type == "ble" then
            sys.log("BLE state: " .. ev.state .. " " .. (ev.name or ""))
            dirty = true
        elseif ev.type == "key" and ev.pressed then
            if ev.char ~= nil then
                wrap_append_char(ev.char)
                dirty = true
            elseif ev.key == "Enter" or ev.key == "KP_Enter" then
                wrap_append_char("\n")
                dirty = true
            elseif ev.key == "Backspace" then
                wrap_append_char("\b")
                dirty = true
            elseif ev.key == "Tab" then
                wrap_append_char("\t")
                dirty = true
            end
        end
        ev = input.poll(0)
    end

    local now = sys.uptime_ms()
    if dirty or (now - last_refresh >= 10000) then
        draw_ui()
        last_refresh = now
    end
end
