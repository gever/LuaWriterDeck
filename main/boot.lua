-- LuaWriterDeck Goal 3: Novel-Scale Editor & Boot-to-Cursor Resume
-- Shortcuts:
--   Ctrl+S       : Save now (auto-saves on 5s idle too)
--   Ctrl+Z / Y   : Undo / Redo
--   Ctrl+F / F3  : Find / Find Next (Shift+F3 Prev)
--   Ctrl+O       : Project & File Browser (Ctrl+N = New Project/File)
--   Ctrl+P       : Settings (Font picker, Rotation, BLE, Storage info)
--   KEY short    : Cycle built-in fonts
--   KEY long     : Toggle landscape (400x300) / portrait (300x400)
--   BOOT short   : Scan & pair BLE HID keyboard

local PROJECTS_ROOT = "/lfs/projects"
local SESSION_PATH  = "/lfs/.state/session.cfg"
local HEADER_H = 22
local FOOTER_H = 22
local PAD_X    = 6
local PAD_Y    = 4

local fonts = display.list_fonts()
local state = {
    project = "MyNovel",
    file = "chapter1.txt",
    path = PROJECTS_ROOT .. "/MyNovel/chapter1.txt",
    cursor = 0,
    top_line = 1,
    goal_px = nil,
    font_id = display.font(),
    rotation = "landscape",
    doc = nil,

    mode = "edit", -- "edit" | "find" | "browser" | "new_item" | "menu"
    status_msg = nil,
    status_until = 0,
    last_edit_ms = 0,
    session_dirty = false,

    -- Find state
    find_query = "",
    match_pos = nil,
    match_len = 0,

    -- Browser state
    browser_level = "files", -- "projects" | "files"
    browser_project = "MyNovel",
    browser_items = {},
    browser_idx = 1,
    browser_top = 1,
    new_name = "",

    -- Menu state
    menu_items = {},
    menu_idx = 1,
    menu_top = 1,
}

local function set_status(msg, ms)
    state.status_msg = msg
    state.status_until = sys.uptime_ms() + (ms or 2500)
end

local function load_session()
    local raw = fs.read(SESSION_PATH)
    if not raw then return {} end
    local cfg = {}
    for line in raw:gmatch("[^\r\n]+") do
        local k, v = line:match("^([^=]+)=(.*)$")
        if k then cfg[k] = v end
    end
    return cfg
end

local function save_session()
    local lines = {
        "project=" .. (state.project or "MyNovel"),
        "file=" .. (state.file or "chapter1.txt"),
        "cursor=" .. tostring(math.floor(state.cursor or 0)),
        "top_line=" .. tostring(math.floor(state.top_line or 1)),
        "font=" .. (state.font_id or "mono-20b"),
        "rotation=" .. (state.rotation or "landscape"),
    }
    fs.write_atomic(SESSION_PATH, table.concat(lines, "\n") .. "\n")
    state.session_dirty = false
end

local function visible_rows()
    local _, _, line_h = display.font()
    local avail = display.height() - HEADER_H - FOOTER_H - PAD_Y * 2
    return math.max(1, math.floor(avail / line_h)), line_h
end

local function ensure_layout()
    if not state.doc then return 1, 1, 0, 0 end
    local total_lines = state.doc:layout(display.width() - PAD_X * 2)
    if state.cursor < 0 then state.cursor = 0 end
    local dlen = state.doc:len()
    if state.cursor > dlen then state.cursor = dlen end
    local cur_line, col_b, col_px = state.doc:pos_to_line_col(state.cursor)
    return total_lines, cur_line, col_b, col_px
end

local function keep_cursor_visible()
    local total_lines, cur_line = ensure_layout()
    local vis = visible_rows()
    if state.top_line < 1 then state.top_line = 1 end
    if cur_line < state.top_line then
        state.top_line = cur_line
    elseif cur_line >= state.top_line + vis then
        state.top_line = cur_line - vis + 1
    end
    local max_top = math.max(1, total_lines - vis + 1)
    if state.top_line > max_top then
        state.top_line = max_top
    end
end

local function open_document(project, file, target_cursor, target_top_line)
    if state.doc and state.doc:dirty() then
        state.doc:save(state.path)
    end
    local dir = PROJECTS_ROOT .. "/" .. project
    if not fs.is_dir(dir) then
        fs.mkdir(dir)
    end
    local full = dir .. "/" .. file
    local doc, err = text.open(full)
    if not doc then
        set_status("Open err: " .. tostring(err), 3000)
        return false
    end
    state.project = project
    state.file = file
    state.path = full
    state.doc = doc
    state.cursor = math.max(0, math.min(target_cursor or 0, doc:len()))
    state.top_line = target_top_line or 1
    state.goal_px = nil
    state.match_pos = nil
    state.match_len = 0
    keep_cursor_visible()
    save_session()
    return true
end

local function save_current_doc(quiet)
    if not state.doc then return end
    if state.doc:save(state.path) then
        save_session()
        if not quiet then
            set_status("Saved (" .. tostring(state.doc:word_count()) .. "w)", 2000)
        end
    else
        set_status("Save failed!", 3000)
    end
end

local function find_fallback_doc()
    local projs = fs.list(PROJECTS_ROOT)
    for _, p in ipairs(projs) do
        if p.is_dir then
            local files = fs.list(PROJECTS_ROOT .. "/" .. p.name)
            for _, f in ipairs(files) do
                if not f.is_dir then
                    return p.name, f.name
                end
            end
            return p.name, "chapter1.txt"
        end
    end
    return "MyNovel", "chapter1.txt"
end

-- ==================== Browser & Menu Builders ====================

local function refresh_browser()
    state.browser_items = {}
    if state.browser_level == "projects" then
        for _, ent in ipairs(fs.list(PROJECTS_ROOT)) do
            if ent.is_dir then
                state.browser_items[#state.browser_items + 1] = {
                    label = "[DIR] " .. ent.name,
                    name = ent.name,
                    is_dir = true,
                }
            end
        end
    else
        state.browser_items[#state.browser_items + 1] = {
            label = ".. (All Projects)",
            name = "..",
            is_up = true,
        }
        local dir = PROJECTS_ROOT .. "/" .. state.browser_project
        for _, ent in ipairs(fs.list(dir)) do
            if not ent.is_dir then
                local kb = math.max(1, math.floor((ent.size + 1023) / 1024))
                state.browser_items[#state.browser_items + 1] = {
                    label = string.format("%s (%dK)", ent.name, kb),
                    name = ent.name,
                    is_dir = false,
                }
            end
        end
    end
    if state.browser_idx < 1 then state.browser_idx = 1 end
    if state.browser_idx > #state.browser_items then
        state.browser_idx = math.max(1, #state.browser_items)
    end
    state.browser_top = 1
end

local function open_browser()
    state.browser_level = "files"
    state.browser_project = state.project
    state.browser_idx = 1
    refresh_browser()
    for i, item in ipairs(state.browser_items) do
        if item.name == state.file then
            state.browser_idx = i
            break
        end
    end
    state.mode = "browser"
end

local function open_menu()
    state.menu_items = {}
    for _, f in ipairs(fonts) do
        local mark = (f.id == state.font_id) and "* " or "  "
        state.menu_items[#state.menu_items + 1] = {
            label = mark .. "Font: " .. f.id .. " (" .. f.name .. ")",
            action = "font",
            value = f.id,
        }
    end
    state.menu_items[#state.menu_items + 1] = {
        label = "  Rotate: " .. (state.rotation == "landscape" and "Switch to Portrait" or "Switch to Landscape"),
        action = "rotate",
    }
    state.menu_items[#state.menu_items + 1] = {
        label = "  BLE: Scan & Pair Keyboard",
        action = "ble_scan",
    }
    state.menu_items[#state.menu_items + 1] = {
        label = "  BLE: Forget Paired Keyboards",
        action = "ble_forget",
    }
    local total_b, used_b = fs.info()
    local mem = sys.free_mem()
    state.menu_items[#state.menu_items + 1] = {
        label = string.format("  Storage: %d/%d KB | PSRAM: %d KB",
            math.floor((used_b or 0) / 1024),
            math.floor((total_b or 0) / 1024),
            math.floor((mem.psram or 0) / 1024)),
        action = "noop",
    }
    state.menu_idx = 1
    state.menu_top = 1
    state.mode = "menu"
end

-- ==================== Search Logic ====================

local function run_find(forward)
    if state.find_query == "" or not state.doc then return end
    local start = state.cursor
    if state.match_pos == state.cursor then
        start = forward and (state.cursor + 1) or (state.cursor > 0 and state.cursor - 1 or state.doc:len())
    elseif not forward and start > 0 then
        start = start - 1
    end
    local pos = state.doc:find(state.find_query, start, forward, false)
    if pos ~= nil then
        state.cursor = pos
        state.match_pos = pos
        state.match_len = #state.find_query
        state.goal_px = nil
        keep_cursor_visible()
        set_status("Match @" .. tostring(pos), 1800)
    else
        state.match_pos = nil
        state.match_len = 0
        set_status("Not found: " .. state.find_query, 2200)
    end
end

-- ==================== Rendering ====================

local function draw_status_bars(total_lines, cur_line)
    local w = display.width()
    local h = display.height()
    local _, pct = sys.battery()
    local dt = rtc.iso()
    local hhmm = dt:sub(12, 16)
    local ble_st = ble.status()

    display.set_font("mono-16")

    -- Top bar (black background, white text)
    display.rect(0, 0, w, HEADER_H, true, true)
    local dirty_mark = (state.doc and state.doc:dirty()) and "*" or ""
    local wc = state.doc and state.doc:word_count() or 0
    local right_hdr = string.format("%dw %s %d%%", wc, hhmm, pct)
    local rw = display.measure(right_hdr)

    local left_hdr = state.project .. "/" .. state.file .. dirty_mark
    local max_left_w = w - rw - 18
    while #left_hdr > 3 and display.measure(left_hdr) > max_left_w do
        left_hdr = left_hdr:sub(1, #left_hdr - 4) .. "..."
    end
    display.text(PAD_X, 3, left_hdr, false)
    display.text(w - rw - PAD_X, 3, right_hdr, false)

    -- Bottom bar
    display.hline(0, h - FOOTER_H - 1, w, true)
    if state.mode == "find" then
        local prompt = "Find: " .. state.find_query .. "_"
        local hint = "Enter=Next ^F/Esc"
        local hw = display.measure(hint)
        display.text(PAD_X, h - FOOTER_H + 3, prompt, true)
        if display.measure(prompt) + hw + 16 < w then
            display.text(w - hw - PAD_X, h - FOOTER_H + 3, hint, true)
        end
        return
    elseif state.mode == "new_item" then
        local kind = (state.browser_level == "projects") and "New Project: " or "New File: "
        display.text(PAD_X, h - FOOTER_H + 3, kind .. state.new_name .. "_", true)
        return
    end

    local ble_label
    if ble_st.connected then
        ble_label = "KBD"
    elseif ble_st.state == "connecting" and ble_st.name:sub(1, 4) == "PIN:" then
        ble_label = ble_st.name
    elseif ble_st.state == "scanning" or ble_st.state == "connecting" then
        ble_label = "BLE:" .. ble_st.state
    elseif ble_st.state == "disconnected" then
        ble_label = "BLE:sleep"
    else
        ble_label = "BOOT=pair"
    end

    local left_ftr
    if state.status_msg and sys.uptime_ms() < state.status_until then
        left_ftr = state.status_msg
    elseif state.mode == "browser" then
        left_ftr = "Enter=Open ^N=New Esc=Back"
    elseif state.mode == "menu" then
        left_ftr = "Enter=Select Esc=Back"
    else
        left_ftr = string.format("L%d/%d %s", cur_line, total_lines, state.font_id)
    end

    local bw = display.measure(ble_label)
    display.text(PAD_X, h - FOOTER_H + 3, left_ftr, true)
    if display.measure(left_ftr) + bw + 12 < w then
        display.text(w - bw - PAD_X, h - FOOTER_H + 3, ble_label, true)
    end
end

local function draw_list_overlay(title, items, sel_idx, top_idx)
    local w = display.width()
    local h = display.height()
    display.set_font("mono-16")
    local row_h = 20
    local y = HEADER_H + 4
    display.text(PAD_X, y, title, true)
    display.hline(PAD_X, y + 18, w - PAD_X * 2, true)
    y = y + 22

    local max_rows = math.max(1, math.floor((h - FOOTER_H - y - 4) / row_h))
    if sel_idx < top_idx then top_idx = sel_idx end
    if sel_idx >= top_idx + max_rows then top_idx = sel_idx - max_rows + 1 end

    for i = top_idx, math.min(#items, top_idx + max_rows - 1) do
        local label = items[i].label
        while #label > 3 and display.measure(label) > (w - PAD_X * 2 - 8) do
            label = label:sub(1, #label - 4) .. "..."
        end
        if i == sel_idx then
            display.rect(PAD_X, y, w - PAD_X * 2, row_h - 1, true, true)
            display.text(PAD_X + 4, y + 2, label, false)
        else
            display.text(PAD_X + 4, y + 2, label, true)
        end
        y = y + row_h
    end
    return top_idx
end

local function draw_editor()
    display.clear(false)

    if state.mode == "browser" then
        draw_status_bars(1, 1)
        local title = (state.browser_level == "projects")
            and "Projects (/lfs/projects)"
            or ("Project: " .. state.browser_project)
        state.browser_top = draw_list_overlay(title, state.browser_items, state.browser_idx, state.browser_top)
        display.flush()
        return
    elseif state.mode == "menu" then
        draw_status_bars(1, 1)
        state.menu_top = draw_list_overlay("Settings & Fonts", state.menu_items, state.menu_idx, state.menu_top)
        display.flush()
        return
    end

    display.set_font(state.font_id)
    local total_lines, cur_line, _, col_px = ensure_layout()
    local vis_rows, line_h = visible_rows()
    local y = HEADER_H + PAD_Y

    for row = 0, vis_rows - 1 do
        local ln_idx = state.top_line + row
        if ln_idx > total_lines then break end
        local txt, ln_start, ln_len = state.doc:line(ln_idx)
        if txt then
            display.text(PAD_X, y, txt, true)

            -- Highlight active search match if it intersects this line
            if state.match_pos ~= nil and state.match_len > 0 then
                local m_end = state.match_pos + state.match_len
                local l_end = ln_start + ln_len
                if m_end > ln_start and state.match_pos < l_end then
                    local s_off = math.max(state.match_pos, ln_start) - ln_start
                    local e_off = math.min(m_end, l_end) - ln_start
                    local prefix = txt:sub(1, s_off)
                    local seg = txt:sub(s_off + 1, e_off)
                    local hx = PAD_X + display.measure(prefix)
                    local hw = display.measure(seg)
                    display.rect(hx, y, hw, line_h - 1, true, true)
                    display.text(hx, y, seg, false)
                end
            end

            if ln_idx == cur_line then
                local cx = PAD_X + col_px
                if cx >= display.width() - 2 then cx = display.width() - 3 end
                display.rect(cx, y + 1, 2, line_h - 3, true, true)
            end
        end
        y = y + line_h
    end

    draw_status_bars(total_lines, cur_line)
    display.set_font(state.font_id)
    display.flush()
end

-- ==================== Input Handlers ====================

local function cycle_font()
    local idx = 1
    for i, f in ipairs(fonts) do
        if f.id == state.font_id then idx = i; break end
    end
    idx = (idx % #fonts) + 1
    state.font_id = fonts[idx].id
    display.set_font(state.font_id)
    state.goal_px = nil
    keep_cursor_visible()
    save_session()
    set_status("Font: " .. state.font_id, 1800)
end

local function toggle_rotation()
    state.rotation = (state.rotation == "landscape") and "portrait" or "landscape"
    display.set_rotation(state.rotation)
    state.goal_px = nil
    keep_cursor_visible()
    save_session()
    set_status("Rotation: " .. state.rotation, 1800)
end

local function move_vertical(delta)
    local total_lines, cur_line, _, col_px = ensure_layout()
    if state.goal_px == nil then state.goal_px = col_px end
    local target_line = math.max(1, math.min(total_lines, cur_line + delta))
    state.cursor = state.doc:line_px_to_pos(target_line, state.goal_px)
    keep_cursor_visible()
end

local function handle_edit_key(ev)
    if ev.ctrl then
        local k = ev.key
        if k == "s" then
            save_current_doc(false)
            return true
        elseif k == "z" then
            local c = state.doc:undo()
            if c ~= nil then
                state.cursor = c
                state.goal_px = nil
                state.last_edit_ms = sys.uptime_ms()
                keep_cursor_visible()
            end
            return true
        elseif k == "y" then
            local c = state.doc:redo()
            if c ~= nil then
                state.cursor = c
                state.goal_px = nil
                state.last_edit_ms = sys.uptime_ms()
                keep_cursor_visible()
            end
            return true
        elseif k == "f" then
            state.mode = "find"
            return true
        elseif k == "o" then
            open_browser()
            return true
        elseif k == "p" then
            open_menu()
            return true
        elseif k == "Left" then
            state.cursor = state.doc:prev_word(state.cursor)
            state.goal_px = nil
            keep_cursor_visible()
            return true
        elseif k == "Right" then
            state.cursor = state.doc:next_word(state.cursor)
            state.goal_px = nil
            keep_cursor_visible()
            return true
        elseif k == "Home" then
            state.cursor = 0
            state.goal_px = nil
            keep_cursor_visible()
            return true
        elseif k == "End" then
            state.cursor = state.doc:len()
            state.goal_px = nil
            keep_cursor_visible()
            return true
        end
        return false
    end

    if ev.char ~= nil then
        state.doc:insert(state.cursor, ev.char)
        state.cursor = state.cursor + 1
        state.goal_px = nil
        state.match_pos = nil
        state.last_edit_ms = sys.uptime_ms()
        state.session_dirty = true
        keep_cursor_visible()
        return true
    end

    local k = ev.key
    if k == "Enter" or k == "KP_Enter" then
        state.doc:insert(state.cursor, "\n")
        state.cursor = state.cursor + 1
        state.goal_px = nil
        state.last_edit_ms = sys.uptime_ms()
        state.session_dirty = true
        keep_cursor_visible()
    elseif k == "Tab" then
        state.doc:insert(state.cursor, "\t")
        state.cursor = state.cursor + 1
        state.goal_px = nil
        state.last_edit_ms = sys.uptime_ms()
        state.session_dirty = true
        keep_cursor_visible()
    elseif k == "Backspace" then
        if state.cursor > 0 then
            state.doc:delete(state.cursor - 1, 1)
            state.cursor = state.cursor - 1
            state.goal_px = nil
            state.match_pos = nil
            state.last_edit_ms = sys.uptime_ms()
            state.session_dirty = true
            keep_cursor_visible()
        end
    elseif k == "Delete" then
        if state.cursor < state.doc:len() then
            state.doc:delete(state.cursor, 1)
            state.goal_px = nil
            state.match_pos = nil
            state.last_edit_ms = sys.uptime_ms()
            state.session_dirty = true
            keep_cursor_visible()
        end
    elseif k == "Left" then
        if state.cursor > 0 then state.cursor = state.cursor - 1 end
        state.goal_px = nil
        state.session_dirty = true
        keep_cursor_visible()
    elseif k == "Right" then
        if state.cursor < state.doc:len() then state.cursor = state.cursor + 1 end
        state.goal_px = nil
        state.session_dirty = true
        keep_cursor_visible()
    elseif k == "Up" then
        move_vertical(-1)
        state.session_dirty = true
    elseif k == "Down" then
        move_vertical(1)
        state.session_dirty = true
    elseif k == "PageUp" then
        local vis = visible_rows()
        move_vertical(-math.max(1, vis - 1))
        state.session_dirty = true
    elseif k == "PageDown" then
        local vis = visible_rows()
        move_vertical(math.max(1, vis - 1))
        state.session_dirty = true
    elseif k == "Home" then
        local _, cur_line = ensure_layout()
        local _, lstart = state.doc:line(cur_line)
        if lstart ~= nil then state.cursor = lstart end
        state.goal_px = nil
        state.session_dirty = true
        keep_cursor_visible()
    elseif k == "End" then
        local _, cur_line = ensure_layout()
        local _, lstart, llen = state.doc:line(cur_line)
        if lstart ~= nil then state.cursor = lstart + llen end
        state.goal_px = nil
        state.session_dirty = true
        keep_cursor_visible()
    elseif k == "F3" then
        run_find(not ev.shift)
    else
        return false
    end
    return true
end

local function handle_find_key(ev)
    if ev.key == "Escape" or (ev.ctrl and ev.key == "f") then
        state.mode = "edit"
        return true
    elseif ev.key == "Enter" or ev.key == "KP_Enter" or ev.key == "F3" then
        run_find(not ev.shift)
        return true
    elseif ev.key == "Backspace" then
        if #state.find_query > 0 then
            state.find_query = state.find_query:sub(1, #state.find_query - 1)
        end
        return true
    elseif ev.char ~= nil and not ev.ctrl then
        state.find_query = state.find_query .. ev.char
        return true
    end
    return false
end

local function handle_browser_key(ev)
    local k = ev.key
    if k == "Escape" then
        state.mode = "edit"
        return true
    elseif ev.ctrl and k == "n" then
        state.new_name = ""
        state.mode = "new_item"
        return true
    elseif k == "Up" then
        if state.browser_idx > 1 then state.browser_idx = state.browser_idx - 1 end
        return true
    elseif k == "Down" then
        if state.browser_idx < #state.browser_items then state.browser_idx = state.browser_idx + 1 end
        return true
    elseif k == "Backspace" and state.browser_level == "files" then
        state.browser_level = "projects"
        state.browser_idx = 1
        refresh_browser()
        return true
    elseif k == "Enter" or k == "KP_Enter" then
        local item = state.browser_items[state.browser_idx]
        if not item then return true end
        if item.is_up then
            state.browser_level = "projects"
            state.browser_idx = 1
            refresh_browser()
        elseif item.is_dir then
            state.browser_level = "files"
            state.browser_project = item.name
            state.browser_idx = 1
            refresh_browser()
        else
            open_document(state.browser_project, item.name, 0, 1)
            state.mode = "edit"
        end
        return true
    end
    return false
end

local function handle_new_item_key(ev)
    local k = ev.key
    if k == "Escape" then
        state.mode = "browser"
        return true
    elseif k == "Backspace" then
        if #state.new_name > 0 then
            state.new_name = state.new_name:sub(1, #state.new_name - 1)
        end
        return true
    elseif k == "Enter" or k == "KP_Enter" then
        local name = state.new_name:gsub("[^%w%._%-]", "")
        if #name > 0 then
            if state.browser_level == "projects" then
                fs.mkdir(PROJECTS_ROOT .. "/" .. name)
                state.browser_project = name
                state.browser_level = "files"
                refresh_browser()
            else
                if not name:match("%.%w+$") then name = name .. ".txt" end
                local full = PROJECTS_ROOT .. "/" .. state.browser_project .. "/" .. name
                if not fs.exists(full) then
                    fs.write_atomic(full, "")
                end
                open_document(state.browser_project, name, 0, 1)
                state.mode = "edit"
                return true
            end
        end
        state.mode = "browser"
        return true
    elseif ev.char ~= nil and not ev.ctrl and #state.new_name < 32 then
        state.new_name = state.new_name .. ev.char
        return true
    end
    return false
end

local function handle_menu_key(ev)
    local k = ev.key
    if k == "Escape" or (ev.ctrl and k == "p") then
        state.mode = "edit"
        return true
    elseif k == "Up" then
        if state.menu_idx > 1 then state.menu_idx = state.menu_idx - 1 end
        return true
    elseif k == "Down" then
        if state.menu_idx < #state.menu_items then state.menu_idx = state.menu_idx + 1 end
        return true
    elseif k == "Enter" or k == "KP_Enter" then
        local item = state.menu_items[state.menu_idx]
        if not item then return true end
        if item.action == "font" then
            state.font_id = item.value
            display.set_font(state.font_id)
            state.goal_px = nil
            keep_cursor_visible()
            save_session()
            state.mode = "edit"
        elseif item.action == "rotate" then
            toggle_rotation()
            state.mode = "edit"
        elseif item.action == "ble_scan" then
            ble.scan(6)
            state.mode = "edit"
        elseif item.action == "ble_forget" then
            ble.forget()
            state.mode = "edit"
        end
        return true
    end
    return false
end

-- ==================== Boot & Event Loop ====================

local cfg = load_session()
if cfg.rotation == "portrait" or cfg.rotation == "landscape" then
    state.rotation = cfg.rotation
    display.set_rotation(state.rotation)
end
if cfg.font and display.set_font(cfg.font) then
    state.font_id = cfg.font
else
    state.font_id = display.font()
end

local init_proj = cfg.project
local init_file = cfg.file
if not init_proj or not init_file or not fs.exists(PROJECTS_ROOT .. "/" .. init_proj .. "/" .. init_file) then
    init_proj, init_file = find_fallback_doc()
end
open_document(init_proj, init_file, tonumber(cfg.cursor) or 0, tonumber(cfg.top_line) or 1)
sys.log(string.format("Resumed %s/%s cursor=%d len=%d", state.project, state.file, state.cursor, state.doc:len()))
draw_editor()

local last_clock_draw = sys.uptime_ms()
while true do
    local ev = input.poll(500)
    local dirty_ui = false

    while ev ~= nil do
        if ev.type == "button" then
            if ev.button == "key" then
                if ev.long_press then
                    toggle_rotation()
                else
                    cycle_font()
                end
                dirty_ui = true
            elseif ev.button == "boot" then
                if ev.long_press then
                    ble.forget()
                    set_status("BLE bonds cleared", 2000)
                else
                    ble.scan(6)
                    set_status("Scanning BLE...", 2500)
                end
                dirty_ui = true
            end
        elseif ev.type == "ble" then
            dirty_ui = true
        elseif ev.type == "key" and ev.pressed then
            if state.mode == "edit" then
                dirty_ui = handle_edit_key(ev) or dirty_ui
            elseif state.mode == "find" then
                dirty_ui = handle_find_key(ev) or dirty_ui
            elseif state.mode == "browser" then
                dirty_ui = handle_browser_key(ev) or dirty_ui
            elseif state.mode == "new_item" then
                dirty_ui = handle_new_item_key(ev) or dirty_ui
            elseif state.mode == "menu" then
                dirty_ui = handle_menu_key(ev) or dirty_ui
            end
        end
        ev = input.poll(0)
    end

    local now = sys.uptime_ms()
    -- Idle auto-save + cursor/scroll checkpoint after 4s of inactivity
    if state.doc and (state.doc:dirty() or state.session_dirty) and (now - state.last_edit_ms >= 4000) then
        if state.doc:dirty() then
            save_current_doc(true)
            dirty_ui = true
        else
            save_session()
        end
    end

    if dirty_ui or (now - last_clock_draw >= 15000) then
        draw_editor()
        last_clock_draw = now
    end
end
