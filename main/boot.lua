-- LuaWriterDeck Goal 4: WAL, MicroSD Mirroring & USB-C Drive Mode
-- Shortcuts:
--   Ctrl+S       : Save now (auto-saves on 4s idle too; WAL logs every edit)
--   Ctrl+Z / Y   : Undo / Redo
--   Ctrl+F / F3  : Find / Find Next (Shift+F3 Prev)
--   Ctrl+G       : Goto line # or percentage (e.g. 420 or 50%)
--   Ctrl+O       : Project & File Browser (^N=New ^R/F2=Rename Del=Delete)
--   Ctrl+P       : Settings (Font, Rotation, BLE, SD, USB-C Drive, Storage)
--   Ctrl+U       : Toggle USB-C Drive Mode (also KEY+BOOT button chord)
--   KEY short    : Cycle built-in fonts
--   KEY long     : Toggle landscape (400x300) / portrait (300x400)
--   BOOT short   : Scan & pair BLE HID keyboard

local PROJECTS_ROOT = "/lfs/projects"
local SESSION_PATH  = "/lfs/.state/session.cfg"
local WAL_PATH      = "/lfs/.state/journal.wal"
local SNAPSHOT_INTERVAL_MS = 300000 -- 5 minutes
local SNAPSHOT_MAX_KEEP    = 20
local DELETE_SNAPSHOT_BYTES = 64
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
    dark_mode = false,
    doc = nil,

    mode = "edit", -- "edit" | "find" | "goto" | "browser" | "new_item" | "rename_item" | "confirm_delete" | "menu" | "usb_msc"
    status_msg = nil,
    status_until = 0,
    last_edit_ms = 0,
    last_snapshot_ms = 0,
    delete_burst_bytes = 0,
    delete_burst_snapped = false,
    session_dirty = false,
    usb_attached_last = false,

    -- Find / Goto state
    find_query = "",
    goto_query = "",
    match_pos = nil,
    match_len = 0,

    -- Browser state
    browser_level = "files", -- "projects" | "files"
    browser_project = "MyNovel",
    browser_items = {},
    browser_idx = 1,
    browser_top = 1,
    browser_target = nil,
    new_name = "",

    -- Menu state
    menu_items = {},
    menu_idx = 1,
    menu_top = 1,
    menu_return_mode = "edit",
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
        "dark_mode=" .. (state.dark_mode and "true" or "false"),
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

local function rtc_timestamp_str()
    local t = rtc.get()
    if t and t.valid then
        return string.format("%04d%02d%02d-%02d%02d%02d",
            t.year, t.month, t.day, t.hour, t.min, t.sec)
    end
    return string.format("boot-%08d", math.floor(sys.uptime_ms() / 1000))
end

local function maybe_snapshot_doc(doc, project, file, force)
    if not sd.mounted() or not doc then return end
    local now = sys.uptime_ms()
    if not force and (now - state.last_snapshot_ms < SNAPSHOT_INTERVAL_MS) then
        return
    end
    if sd.snapshot_doc(doc, project, file, rtc_timestamp_str(), SNAPSHOT_MAX_KEEP) then
        state.last_snapshot_ms = now
    end
end

local function save_current_doc(quiet, force_snap)
    if not state.doc then return end
    if state.doc:save(state.path) then
        save_session()
        state.delete_burst_bytes = 0
        state.delete_burst_snapped = false
        if sd.mounted() then
            sd.mirror_file(state.project, state.file)
            local now = sys.uptime_ms()
            if force_snap or (now - state.last_snapshot_ms >= SNAPSHOT_INTERVAL_MS) then
                if sd.snapshot_file(state.project, state.file, rtc_timestamp_str(), SNAPSHOT_MAX_KEEP) then
                    state.last_snapshot_ms = now
                end
            end
        end
        if not quiet then
            set_status("Saved (" .. tostring(state.doc:word_count()) .. "w)", 2000)
        end
    else
        set_status("Save failed!", 3000)
    end
end

local function open_document(project, file, target_cursor, target_top_line)
    local t0 = sys.uptime_ms()
    if state.doc and state.doc:dirty() then
        save_current_doc(true, true)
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

    doc:set_wal(WAL_PATH, full)
    local wal_path_target, wal_recs = text.wal_inspect(WAL_PATH)
    local recovered_ops = 0
    local recovered_cursor = nil
    if wal_path_target == full and wal_recs and wal_recs > 0 then
        local ops, lcur = doc:wal_replay(WAL_PATH)
        if ops and ops > 0 then
            recovered_ops = ops
            recovered_cursor = lcur
        end
    end

    state.project = project
    state.file = file
    state.path = full
    state.doc = doc
    state.cursor = math.max(0, math.min(recovered_cursor or target_cursor or 0, doc:len()))
    state.top_line = target_top_line or 1
    state.goal_px = nil
    state.match_pos = nil
    state.match_len = 0
    state.delete_burst_bytes = 0
    state.delete_burst_snapped = false
    keep_cursor_visible()
    if recovered_ops > 0 then
        save_current_doc(true, true)
        set_status("WAL recovered " .. tostring(recovered_ops) .. " edit(s)", 3000)
    else
        save_session()
    end
    sys.log(string.format("Opened %s/%s (%d bytes) in %d ms", project, file, doc:len(), sys.uptime_ms() - t0))
    return true
end

local function enter_usb_drive_mode()
    if state.mode == "usb_msc" then return true end
    if not sd.mounted() and not sd.mount() then
        set_status("No MicroSD card", 2500)
        return false
    end
    set_status("Preparing USB Drive...", 5000)
    if state.doc and state.doc:dirty() then
        save_current_doc(true, true)
    else
        save_session()
    end
    sd.mirror_all()
    local ok, err = usb.msc_enter()
    if not ok then
        set_status("USB err: " .. tostring(err), 3000)
        return false
    end
    state.usb_attached_last = false
    state.mode = "usb_msc"
    return true
end

local function exit_usb_drive_mode()
    if not usb.msc_active() and state.mode ~= "usb_msc" then return false end
    local was_menu = (state.mode == "menu")
    local rel = state.project .. "/" .. state.file
    local ok, upd, add, active_chg = usb.msc_exit(rel)
    if not was_menu or state.menu_return_mode == "usb_msc" then
        state.mode = "edit"
    end
    state.menu_return_mode = "edit"
    if active_chg then
        state.doc = nil
        open_document(state.project, state.file, state.cursor, state.top_line)
    end
    if not ok then
        set_status("SD remount err", 3000)
    elseif (upd or 0) > 0 or (add or 0) > 0 then
        set_status(string.format("USB Sync: %d upd, %d new", upd or 0, add or 0), 3000)
    else
        set_status("USB Drive exited", 2000)
    end
    return true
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
    if state.mode ~= "menu" then
        state.menu_return_mode = state.mode
    end
    local msc_on = usb.msc_active() or state.mode == "usb_msc"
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
        label = "  Theme: " .. (state.dark_mode and "Switch to Light Mode" or "Switch to Dark Mode"),
        action = "dark_mode",
    }
    state.menu_items[#state.menu_items + 1] = {
        label = "  BLE: Scan & Pair Keyboard",
        action = "ble_scan",
    }
    state.menu_items[#state.menu_items + 1] = {
        label = "  BLE: Forget Paired Keyboards",
        action = "ble_forget",
    }
    if msc_on then
        state.menu_items[#state.menu_items + 1] = {
            label = "  USB-C Drive Mode: Exit & Sync",
            action = "usb_msc_exit",
        }
    else
        state.menu_items[#state.menu_items + 1] = {
            label = "  USB-C Drive Mode (SD Card)",
            action = "usb_msc",
        }
        if sd.mounted() then
            state.menu_items[#state.menu_items + 1] = {
                label = "  SD: Mirror & Snapshot Now",
                action = "sd_sync",
            }
        else
            state.menu_items[#state.menu_items + 1] = {
                label = "  SD: Mount MicroSD Card",
                action = "sd_mount",
            }
        end
    end
    local total_b, used_b = fs.info()
    local mem = sys.free_mem()
    local sd_str = "SD:none"
    if msc_on then
        sd_str = "SD:USB"
    elseif sd.mounted() then
        local sd_tot, sd_free = sd.info()
        if sd_tot and sd_free then
            sd_str = string.format("SD:%dMfree", math.floor(sd_free / (1024 * 1024)))
        else
            sd_str = "SD:ok"
        end
    end
    state.menu_items[#state.menu_items + 1] = {
        label = string.format("  LFS:%d/%dK | %s | PS:%dK",
            math.floor((used_b or 0) / 1024),
            math.floor((total_b or 0) / 1024),
            sd_str,
            math.floor((mem.psram or 0) / 1024)),
        action = "noop",
    }
    state.menu_idx = 1
    state.menu_top = 1
    state.mode = "menu"
end

-- ==================== Search & Goto Logic ====================

local function run_find(forward)
    if state.find_query == "" or not state.doc then return end
    local start = state.cursor
    if state.match_pos == state.cursor then
        start = forward and (state.cursor + 1) or (state.cursor > 0 and state.cursor - 1 or state.doc:len())
    elseif not forward and start > 0 then
        start = start - 1
    end
    local t0 = sys.uptime_ms()
    local pos = state.doc:find(state.find_query, start, forward, false)
    local elapsed = sys.uptime_ms() - t0
    if pos ~= nil then
        state.cursor = pos
        state.match_pos = pos
        state.match_len = #state.find_query
        state.goal_px = nil
        state.session_dirty = true
        keep_cursor_visible()
        set_status(string.format("Match @%d (%dms)", pos, elapsed), 1800)
    else
        state.match_pos = nil
        state.match_len = 0
        set_status("Not found: " .. state.find_query, 2200)
    end
end

local function run_goto()
    local q = (state.goto_query or ""):gsub("%s+", "")
    state.mode = "edit"
    if q == "" or not state.doc then return end

    local pct_str = q:match("^(%d+)%%$")
    if pct_str then
        local pct = math.max(0, math.min(100, tonumber(pct_str)))
        local dlen = state.doc:len()
        state.cursor = math.floor(dlen * pct / 100)
        state.goal_px = nil
        state.match_pos = nil
        state.session_dirty = true
        keep_cursor_visible()
        set_status(string.format("Goto %d%%", pct), 1500)
        return
    end

    local line_str = q:match("^(%d+)$")
    if line_str then
        local total_lines = ensure_layout()
        local target_line = math.max(1, math.min(total_lines, tonumber(line_str)))
        local _, lstart = state.doc:line(target_line)
        if lstart ~= nil then
            state.cursor = lstart
        end
        state.goal_px = nil
        state.match_pos = nil
        state.session_dirty = true
        keep_cursor_visible()
        set_status(string.format("Line %d/%d", target_line, total_lines), 1500)
        return
    end

    set_status("Enter line # or N%", 2000)
end

-- ==================== Rendering ====================

local function truncate_to_width(s, max_w)
    if display.measure(s) <= max_w then
        return s
    end
    while #s > 3 and display.measure(s) > max_w do
        s = s:sub(1, #s - 4) .. "..."
    end
    return s
end

local function theme_colors()
    return not state.dark_mode, state.dark_mode
end

local function draw_footer_prompt(prefix, value, hint, show_cursor)
    local fg = theme_colors()
    local w = display.width()
    local h = display.height()
    local y = h - FOOTER_H + 3
    local cursor_ch = show_cursor and "_" or ""
    local max_w = w - PAD_X * 2
    local hw = hint and display.measure(hint) or 0
    local prompt_max_w = max_w

    if hint and hw > 0 then
        local full_w = display.measure(prefix .. value .. cursor_ch)
        if full_w + hw + 12 <= max_w then
            display.text(w - hw - PAD_X, y, hint, fg)
            prompt_max_w = max_w - hw - 12
        end
    end

    local text = prefix .. value .. cursor_ch
    if display.measure(text) > prompt_max_w then
        local v = value
        while #v > 1 and display.measure(prefix .. "..." .. v .. cursor_ch) > prompt_max_w do
            v = v:sub(2)
        end
        text = prefix .. "..." .. v .. cursor_ch
        if display.measure(text) > prompt_max_w then
            text = truncate_to_width(prefix .. value .. cursor_ch, prompt_max_w)
        end
    end
    display.text(PAD_X, y, text, fg)
end

local function draw_status_bars(total_lines, cur_line)
    local fg = theme_colors()
    local w = display.width()
    local h = display.height()
    local _, pct = sys.battery()
    local dt = rtc.iso()
    local hhmm = dt:sub(12, 16)
    local ble_st = ble.status()

    display.set_font("mono-16")

    -- Top bar (black background, white text; bottom rule separates it in Dark Mode)
    display.rect(0, 0, w, HEADER_H, true, true)
    if state.dark_mode then
        display.hline(0, HEADER_H - 1, w, fg)
    end
    local dirty_mark = (state.doc and state.doc:dirty()) and "*" or ""
    local wc = state.doc and state.doc:word_count() or 0
    local right_hdr = string.format("%dw %s %d%%", wc, hhmm, pct)
    local rw = display.measure(right_hdr)

    local left_hdr = truncate_to_width(state.project .. "/" .. state.file .. dirty_mark, w - rw - 18)
    display.text(PAD_X, 3, left_hdr, false)
    display.text(w - rw - PAD_X, 3, right_hdr, false)

    -- Bottom bar
    display.hline(0, h - FOOTER_H - 1, w, fg)
    if state.mode == "find" then
        draw_footer_prompt("Find: ", state.find_query, (w >= 360) and "Enter=Next ^F/Esc" or "Enter/Esc", true)
        return
    elseif state.mode == "goto" then
        draw_footer_prompt("Goto (line/%): ", state.goto_query, (w >= 360) and "Enter=Go Esc" or "Esc", true)
        return
    elseif state.mode == "new_item" then
        local kind = (state.browser_level == "projects") and "New Proj: " or "New File: "
        draw_footer_prompt(kind, state.new_name, nil, true)
        return
    elseif state.mode == "rename_item" then
        local kind = (state.browser_level == "projects") and "Rename Proj: " or "Rename: "
        draw_footer_prompt(kind, state.new_name, nil, true)
        return
    elseif state.mode == "confirm_delete" then
        local tname = state.browser_target and state.browser_target.name or ""
        draw_footer_prompt("Delete '" .. tname .. "'? ", "", "(y/n)", false)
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
        left_ftr = (w >= 360) and "Enter ^N=New ^R=Ren Del Esc" or "^N=New ^R=Ren Del Esc"
    elseif state.mode == "menu" then
        left_ftr = "Enter=Select Esc=Back"
    elseif state.mode == "usb_msc" then
        left_ftr = "Esc / Ctrl+U / KEY = Exit"
    else
        left_ftr = string.format("L%d/%d %s", cur_line, total_lines, state.font_id)
    end

    local bw = display.measure(ble_label)
    local max_ftr_w = w - PAD_X * 2
    local show_ble = display.measure(left_ftr) + bw + 12 <= max_ftr_w
    if show_ble then
        display.text(w - bw - PAD_X, h - FOOTER_H + 3, ble_label, fg)
        max_ftr_w = max_ftr_w - bw - 12
    end
    display.text(PAD_X, h - FOOTER_H + 3, truncate_to_width(left_ftr, max_ftr_w), fg)
end

local function draw_list_overlay(title, items, sel_idx, top_idx)
    local fg, bg = theme_colors()
    local w = display.width()
    local h = display.height()
    display.set_font("mono-16")
    local row_h = 20
    local y = HEADER_H + 4
    display.text(PAD_X, y, truncate_to_width(title, w - PAD_X * 2), fg)
    display.hline(PAD_X, y + 18, w - PAD_X * 2, fg)
    y = y + 22

    local max_rows = math.max(1, math.floor((h - FOOTER_H - y - 4) / row_h))
    if sel_idx < top_idx then top_idx = sel_idx end
    if sel_idx >= top_idx + max_rows then top_idx = sel_idx - max_rows + 1 end

    for i = top_idx, math.min(#items, top_idx + max_rows - 1) do
        local label = truncate_to_width(items[i].label, w - PAD_X * 2 - 8)
        if i == sel_idx then
            display.rect(PAD_X, y, w - PAD_X * 2, row_h - 1, fg, true)
            display.text(PAD_X + 4, y + 2, label, bg)
        else
            display.text(PAD_X + 4, y + 2, label, fg)
        end
        y = y + row_h
    end
    return top_idx
end

local function draw_editor()
    local fg, bg = theme_colors()
    display.clear(bg)

    if state.mode == "browser" or state.mode == "new_item" or
       state.mode == "rename_item" or state.mode == "confirm_delete" then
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
    elseif state.mode == "usb_msc" then
        draw_status_bars(1, 1)
        local w = display.width()
        display.set_font("mono-16")
        local st = usb.msc_status()
        local y = HEADER_H + 14
        display.text(PAD_X, y, "USB-C Drive Mode (MicroSD)", fg)
        display.hline(PAD_X, y + 18, w - PAD_X * 2, fg)
        y = y + 30
        local link_msg = st.attached and "Status: Host PC Connected" or "Status: Connect USB-C to PC"
        display.text(PAD_X, y, truncate_to_width(link_msg, w - PAD_X * 2), fg)
        y = y + 24
        display.text(PAD_X, y, truncate_to_width("Edits paused; SD exposed as drive.", w - PAD_X * 2), fg)
        y = y + 22
        display.text(PAD_X, y, truncate_to_width("Eject safely on PC, or press", w - PAD_X * 2), fg)
        y = y + 20
        display.text(PAD_X, y, truncate_to_width("Esc / Ctrl+U / KEY to sync & exit.", w - PAD_X * 2), fg)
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
            display.text(PAD_X, y, txt, fg)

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
                    display.rect(hx, y, hw, line_h - 1, fg, true)
                    display.text(hx, y, seg, bg)
                end
            end

            if ln_idx == cur_line then
                local cx = PAD_X + col_px
                if cx >= display.width() - 2 then cx = display.width() - 3 end
                display.rect(cx, y + 1, 2, line_h - 3, fg, true)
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

local function toggle_dark_mode()
    state.dark_mode = not state.dark_mode
    save_session()
    set_status("Theme: " .. (state.dark_mode and "Dark" or "Light"), 1800)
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
        elseif k == "g" then
            state.goto_query = ""
            state.mode = "goto"
            return true
        elseif k == "o" then
            open_browser()
            return true
        elseif k == "u" then
            enter_usb_drive_mode()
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
        state.delete_burst_bytes = 0
        state.delete_burst_snapped = false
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
        state.delete_burst_bytes = 0
        state.delete_burst_snapped = false
        state.last_edit_ms = sys.uptime_ms()
        state.session_dirty = true
        keep_cursor_visible()
    elseif k == "Tab" then
        state.doc:insert(state.cursor, "\t")
        state.cursor = state.cursor + 1
        state.goal_px = nil
        state.delete_burst_bytes = 0
        state.delete_burst_snapped = false
        state.last_edit_ms = sys.uptime_ms()
        state.session_dirty = true
        keep_cursor_visible()
    elseif k == "Backspace" then
        if state.cursor > 0 then
            state.delete_burst_bytes = state.delete_burst_bytes + 1
            if state.delete_burst_bytes >= DELETE_SNAPSHOT_BYTES and not state.delete_burst_snapped then
                maybe_snapshot_doc(state.doc, state.project, state.file, true)
                state.delete_burst_snapped = true
            end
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
            state.delete_burst_bytes = state.delete_burst_bytes + 1
            if state.delete_burst_bytes >= DELETE_SNAPSHOT_BYTES and not state.delete_burst_snapped then
                maybe_snapshot_doc(state.doc, state.project, state.file, true)
                state.delete_burst_snapped = true
            end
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

local function handle_goto_key(ev)
    if ev.key == "Escape" or (ev.ctrl and ev.key == "g") then
        state.mode = "edit"
        return true
    elseif ev.key == "Enter" or ev.key == "KP_Enter" then
        run_goto()
        return true
    elseif ev.key == "Backspace" then
        if #state.goto_query > 0 then
            state.goto_query = state.goto_query:sub(1, #state.goto_query - 1)
        end
        return true
    elseif ev.char ~= nil and not ev.ctrl and #state.goto_query < 12 then
        if ev.char:match("^[%d%%]$") then
            state.goto_query = state.goto_query .. ev.char
            return true
        end
    end
    return false
end

local function select_browser_item(name)
    for i, item in ipairs(state.browser_items) do
        if item.name == name then
            state.browser_idx = i
            return
        end
    end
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
    elseif k == "F2" or (ev.ctrl and k == "r") then
        local item = state.browser_items[state.browser_idx]
        if item and not item.is_up then
            state.browser_target = item
            state.new_name = item.name
            state.mode = "rename_item"
            return true
        end
        return false
    elseif k == "Delete" or (ev.ctrl and k == "d") then
        local item = state.browser_items[state.browser_idx]
        if item and not item.is_up then
            state.browser_target = item
            state.mode = "confirm_delete"
            return true
        end
        return false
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
        select_browser_item(state.browser_project)
        return true
    elseif k == "Enter" or k == "KP_Enter" then
        local item = state.browser_items[state.browser_idx]
        if not item then return true end
        if item.is_up then
            state.browser_level = "projects"
            state.browser_idx = 1
            refresh_browser()
            select_browser_item(state.browser_project)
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

local function handle_rename_item_key(ev)
    local k = ev.key
    local item = state.browser_target
    if k == "Escape" or not item then
        state.browser_target = nil
        state.mode = "browser"
        return true
    elseif k == "Backspace" then
        if #state.new_name > 0 then
            state.new_name = state.new_name:sub(1, #state.new_name - 1)
        end
        return true
    elseif k == "Enter" or k == "KP_Enter" then
        local name = state.new_name:gsub("[^%w%._%-]", "")
        if #name > 0 and name ~= item.name then
            if state.browser_level == "projects" then
                local old_p = PROJECTS_ROOT .. "/" .. item.name
                local new_p = PROJECTS_ROOT .. "/" .. name
                if fs.exists(new_p) then
                    set_status("Project already exists", 2200)
                elseif fs.rename(old_p, new_p) then
                    sd.sync_rename(item.name, name)
                    if state.project == item.name then
                        state.project = name
                        state.path = new_p .. "/" .. state.file
                        save_session()
                    end
                    if state.browser_project == item.name then
                        state.browser_project = name
                    end
                    refresh_browser()
                    select_browser_item(name)
                    set_status("Renamed project", 1800)
                else
                    set_status("Rename failed", 2200)
                end
            else
                if not name:match("%.%w+$") then name = name .. ".txt" end
                local dir = PROJECTS_ROOT .. "/" .. state.browser_project
                local old_p = dir .. "/" .. item.name
                local new_p = dir .. "/" .. name
                if fs.exists(new_p) then
                    set_status("File already exists", 2200)
                elseif fs.rename(old_p, new_p) then
                    sd.sync_rename(state.browser_project .. "/" .. item.name,
                                   state.browser_project .. "/" .. name)
                    if state.project == state.browser_project and state.file == item.name then
                        state.file = name
                        state.path = new_p
                        save_session()
                    end
                    refresh_browser()
                    select_browser_item(name)
                    set_status("Renamed file", 1800)
                else
                    set_status("Rename failed", 2200)
                end
            end
        end
        state.browser_target = nil
        state.mode = "browser"
        return true
    elseif ev.char ~= nil and not ev.ctrl and #state.new_name < 32 then
        state.new_name = state.new_name .. ev.char
        return true
    end
    return false
end

local function handle_confirm_delete_key(ev)
    local k = ev.key
    local item = state.browser_target
    if not item or k == "Escape" or k == "n" then
        state.browser_target = nil
        state.mode = "browser"
        return true
    elseif k == "y" then
        if state.browser_level == "projects" then
            local target_p = PROJECTS_ROOT .. "/" .. item.name
            if fs.remove(target_p, true) then
                sd.sync_delete(item.name, true)
                if state.project == item.name then
                    state.doc = nil
                    local fp, ff = find_fallback_doc()
                    open_document(fp, ff, 0, 1)
                end
                refresh_browser()
                set_status("Deleted project", 1800)
            else
                set_status("Delete failed", 2200)
            end
        else
            local target_p = PROJECTS_ROOT .. "/" .. state.browser_project .. "/" .. item.name
            if fs.remove(target_p, false) then
                sd.sync_delete(state.browser_project .. "/" .. item.name, false)
                if state.project == state.browser_project and state.file == item.name then
                    state.doc = nil
                    local fp, ff = find_fallback_doc()
                    open_document(fp, ff, 0, 1)
                end
                refresh_browser()
                set_status("Deleted file", 1800)
            else
                set_status("Delete failed", 2200)
            end
        end
        state.browser_target = nil
        state.mode = "browser"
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
    local ret_mode = state.menu_return_mode or "edit"
    if k == "Escape" then
        state.mode = ret_mode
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
            state.mode = ret_mode
        elseif item.action == "rotate" then
            toggle_rotation()
            state.mode = ret_mode
        elseif item.action == "dark_mode" then
            toggle_dark_mode()
            state.mode = ret_mode
        elseif item.action == "ble_scan" then
            ble.scan(6)
            state.mode = ret_mode
        elseif item.action == "ble_forget" then
            ble.forget()
            state.mode = ret_mode
        elseif item.action == "usb_msc" then
            if not enter_usb_drive_mode() then
                state.mode = ret_mode
            end
        elseif item.action == "usb_msc_exit" then
            exit_usb_drive_mode()
            state.mode = "edit"
        elseif item.action == "sd_sync" then
            save_current_doc(true, true)
            local copied = sd.mirror_all()
            state.mode = ret_mode
            set_status("SD synced (" .. tostring(copied or 0) .. " files)", 2200)
        elseif item.action == "sd_mount" then
            state.mode = ret_mode
            if sd.mount() then
                local copied = sd.mirror_all()
                set_status("SD mounted (" .. tostring(copied or 0) .. " synced)", 2200)
            else
                set_status("No MicroSD card", 2200)
            end
        end
        return true
    end
    return false
end

-- ==================== Boot & Event Loop ====================

local cfg = load_session()
state.dark_mode = (cfg.dark_mode == "true")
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
local wal_doc_path, wal_recs = text.wal_inspect(WAL_PATH)
if wal_doc_path and wal_recs and wal_recs > 0 and fs.exists(wal_doc_path) then
    local wp, wf = wal_doc_path:match("^/lfs/projects/([^/]+)/([^/]+)$")
    if wp and wf then
        init_proj = wp
        init_file = wf
    end
end
if not init_proj or not init_file or not fs.exists(PROJECTS_ROOT .. "/" .. init_proj .. "/" .. init_file) then
    init_proj, init_file = find_fallback_doc()
end
open_document(init_proj, init_file, tonumber(cfg.cursor) or 0, tonumber(cfg.top_line) or 1)
if sd.mounted() then
    sd.mirror_all()
end
sys.log(string.format("Resumed %s/%s cursor=%d len=%d", state.project, state.file, state.cursor, state.doc:len()))
draw_editor()

local REPEAT_DELAY_MS    = 400
local REPEAT_INTERVAL_MS = 75
local REPEATABLE_KEYS = {
    Backspace = true,
    Delete    = true,
    Left      = true,
    Right     = true,
    Up        = true,
    Down      = true,
    PageUp    = true,
    PageDown  = true,
}

local function dispatch_key(ev)
    if ev.ctrl and ev.key == "p" then
        if state.mode == "menu" then
            state.mode = state.menu_return_mode or "edit"
        else
            open_menu()
        end
        return true
    end
    if state.mode == "edit" then
        return handle_edit_key(ev)
    elseif state.mode == "find" then
        return handle_find_key(ev)
    elseif state.mode == "goto" then
        return handle_goto_key(ev)
    elseif state.mode == "browser" then
        return handle_browser_key(ev)
    elseif state.mode == "new_item" then
        return handle_new_item_key(ev)
    elseif state.mode == "rename_item" then
        return handle_rename_item_key(ev)
    elseif state.mode == "confirm_delete" then
        return handle_confirm_delete_key(ev)
    elseif state.mode == "menu" then
        return handle_menu_key(ev)
    elseif state.mode == "usb_msc" then
        if ev.key == "Escape" or (ev.ctrl and ev.key == "u") then
            exit_usb_drive_mode()
            return true
        end
        return false
    end
    return false
end

local last_clock_draw = sys.uptime_ms()
local held_key = nil
local held_next_ms = 0

while true do
    local poll_ms = 500
    if held_key ~= nil then
        local rem = held_next_ms - sys.uptime_ms()
        poll_ms = math.max(10, math.min(poll_ms, rem))
    end

    local ev = input.poll(poll_ms)
    local dirty_ui = false

    while ev ~= nil do
        if ev.type == "button" then
            if ev.button == "key_boot" then
                if usb.msc_active() or state.mode == "usb_msc" then
                    exit_usb_drive_mode()
                else
                    enter_usb_drive_mode()
                end
                dirty_ui = true
            elseif ev.button == "key" then
                if usb.msc_active() or state.mode == "usb_msc" then
                    exit_usb_drive_mode()
                elseif ev.long_press then
                    toggle_rotation()
                else
                    cycle_font()
                end
                dirty_ui = true
            elseif ev.button == "boot" then
                if not usb.msc_active() and state.mode ~= "usb_msc" then
                    if ev.long_press then
                        ble.forget()
                        set_status("BLE bonds cleared", 2000)
                    else
                        ble.scan(6)
                        set_status("Scanning BLE...", 2500)
                    end
                    dirty_ui = true
                end
            end
        elseif ev.type == "ble" then
            if ev.state ~= "connected" then
                held_key = nil
            end
            dirty_ui = true
        elseif ev.type == "key" then
            if ev.pressed then
                dirty_ui = dispatch_key(ev) or dirty_ui
                if REPEATABLE_KEYS[ev.key] and not ev.alt and state.mode ~= "confirm_delete" then
                    if held_key and held_key.key == ev.key and held_key.ctrl == ev.ctrl and held_key.shift == ev.shift then
                        held_next_ms = sys.uptime_ms() + REPEAT_INTERVAL_MS
                    else
                        held_key = {
                            type = "key",
                            key = ev.key,
                            char = ev.char,
                            code = ev.code,
                            pressed = true,
                            ctrl = ev.ctrl,
                            shift = ev.shift,
                            alt = ev.alt,
                        }
                        held_next_ms = sys.uptime_ms() + REPEAT_DELAY_MS
                    end
                else
                    held_key = nil
                end
            else
                if held_key ~= nil and (held_key.key == ev.key or held_key.code == ev.code) then
                    held_key = nil
                end
            end
        end
        ev = input.poll(0)
    end

    local now = sys.uptime_ms()
    if usb.msc_active() or state.mode == "usb_msc" then
        local st = usb.msc_status()
        if st.ejected then
            exit_usb_drive_mode()
            dirty_ui = true
        elseif st.attached ~= state.usb_attached_last then
            state.usb_attached_last = st.attached
            dirty_ui = true
        end
    end

    local repeated = false
    if held_key ~= nil and now >= held_next_ms then
        dirty_ui = dispatch_key(held_key) or dirty_ui
        repeated = true
    end

    if not usb.msc_active() and state.mode ~= "usb_msc" and state.doc and state.doc:dirty() and (now - state.last_edit_ms >= 500) then
        state.doc:wal_sync()
    end

    -- Idle auto-save + cursor/scroll checkpoint after 4s of inactivity
    if not usb.msc_active() and state.mode ~= "usb_msc" and state.doc and (state.doc:dirty() or state.session_dirty) and (now - state.last_edit_ms >= 4000) then
        if state.doc:dirty() then
            save_current_doc(true, false)
            dirty_ui = true
        else
            save_session()
        end
    end

    if dirty_ui or (now - last_clock_draw >= 15000) then
        draw_editor()
        last_clock_draw = sys.uptime_ms()
    end

    if repeated and held_key ~= nil then
        held_next_ms = sys.uptime_ms() + REPEAT_INTERVAL_MS
    end
end
