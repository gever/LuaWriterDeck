-- LuaWriterDeck Goal 4: WAL, MicroSD Mirroring & USB-C Drive Mode
-- Shortcuts:
--   Ctrl+S       : Save now (auto-saves on 4s idle too; WAL logs every edit)
--   Ctrl+Z / Y   : Undo / Redo
--   Ctrl+F / F3  : Find / Find Next (Shift+F3 Prev)
--   Ctrl+G       : Goto line # or percentage (e.g. 420 or 50%)
--   Ctrl+Q       : Project & File Browser (^N=New)
--   Ctrl+P       : Settings (Font, Rotation, BLE, SD, USB-C Drive, Storage)
--   Ctrl+U       : Toggle USB-C Drive Mode (also KEY+BOOT button chord)
--   KEY short    : Cycle built-in fonts
--   KEY long     : Toggle Light / Dark Mode
--   BOOT short   : Scan & pair BLE HID keyboard

local APP_VERSION   = "0.6"
local PROJECTS_ROOT = "/lfs/projects"
local LUA_DIR       = PROJECTS_ROOT .. "/_lua"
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
    project = nil,
    file = nil,
    path = nil,
    cursor = 0,
    top_line = 1,
    goal_px = nil,
    font_id = display.font(),
    rotation = "landscape",
    dark_mode = false,
    doc = nil,

    mode = "edit", -- "edit" | "find" | "goto" | "browser" | "new_item" | "rename_item" | "confirm_delete" | "menu" | "sd_import_collision" | "sd_format_confirm" | "sd_format_countdown" | "sd_format_progress" | "usb_msc" | "repl" | "canvas"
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
    browser_level = "projects", -- "projects" | "files"
    browser_project = nil,
    browser_items = {},
    browser_idx = 1,
    browser_top = 1,
    browser_target = nil,
    new_name = "",

    -- Menu state
    menu_page = "root",
    menu_title = "Preferences",
    menu_stack = {},
    menu_items = {},
    menu_idx = 1,
    menu_top = 1,
    menu_return_mode = "edit",

    -- SD Format state
    sd_format_erase = false,
    sd_format_countdown_end = 0,
    sd_format_last_sec = 0,
    sd_format_disp_pct = 0,
    sd_format_creep_ms = 0,
    sd_format_start_ms = 0,
    sd_format_stage = "",

    -- SD Import state
    sd_import_file = nil,
    sd_import_proj = nil,

    -- REPL state
    repl = {
        cwd = "/lfs/projects",
        input = "",
        cursor = 0,
        multi = nil,
        lines = {},
        scroll = 0,
        history = {},
        hist_idx = 0,
        saved_input = "",
        env = nil,
        user_cmds = {},
        inline_open = false,
        last_live_flush_ms = 0,
        return_mode = "edit",
        gfx_flushed = false,
        canvas_ready = false,
        exec_depth = 0,
    },
}

local function set_status(msg, ms)
    state.status_msg = msg
    state.status_until = sys.uptime_ms() + (ms or 2500)
end

local function ensure_lua_dir()
    if not fs.is_dir(LUA_DIR) then
        fs.mkdir(LUA_DIR)
    end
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
        "project=" .. (state.project or ""),
        "file=" .. (state.file or ""),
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

local function maybe_snapshot_doc(doc, project, file, force)
    if not sd.mounted() or not doc then return end
    local now = sys.uptime_ms()
    if not force and (now - state.last_snapshot_ms < SNAPSHOT_INTERVAL_MS) then
        return
    end
    if sd.snapshot_doc(doc, project, file, SNAPSHOT_MAX_KEEP) then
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
                if sd.snapshot_file(state.project, state.file, SNAPSHOT_MAX_KEEP) then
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
    local ok = usb.msc_exit()
    if not was_menu or state.menu_return_mode == "usb_msc" then
        if state.doc then
            state.mode = "edit"
        else
            state.browser_level = "projects"
            state.browser_project = nil
            state.browser_idx = 1
            state.mode = "browser"
        end
    end
    state.menu_return_mode = state.doc and "edit" or "browser"
    if not ok then
        set_status("SD remount err", 3000)
    else
        set_status("USB Drive exited", 2000)
    end
    return true
end

-- ==================== Lua REPL Engine ====================

local REPL_MAX_LINES   = 200
local REPL_MAX_HISTORY = 32
local draw_repl_live = nil
local turtle_module = nil
local present_turtle_canvas = nil

local function theme_colors()
    return not state.dark_mode, state.dark_mode
end

local function repl_log(msg)
    local r = state.repl
    r.inline_open = false
    local s = tostring(msg or "")
    s = s:gsub("\r\n", "\n"):gsub("\r", "\n"):gsub("\t", "    ")
    local start = 1
    while true do
        local nl = s:find("\n", start, true)
        local line = nl and s:sub(start, nl - 1) or s:sub(start)
        line = line:gsub("[%c]", "")
        r.lines[#r.lines + 1] = line
        if not nl then break end
        start = nl + 1
    end
    while #r.lines > REPL_MAX_LINES do
        table.remove(r.lines, 1)
    end
    r.scroll = 0
end

local function repl_append_inline(msg)
    local r = state.repl
    local s = tostring(msg or ""):gsub("\r\n", "\n"):gsub("\r", "\n"):gsub("\t", "    ")
    local start = 1
    while true do
        local nl = s:find("\n", start, true)
        local seg = (nl and s:sub(start, nl - 1) or s:sub(start)):gsub("[%c]", "")
        if #seg > 0 or not nl then
            if not r.inline_open then
                r.lines[#r.lines + 1] = ""
                r.inline_open = true
                while #r.lines > REPL_MAX_LINES do
                    table.remove(r.lines, 1)
                end
            end
            r.lines[#r.lines] = r.lines[#r.lines] .. seg
        end
        if not nl then break end
        r.inline_open = false
        start = nl + 1
    end
    r.scroll = 0
end

local function repl_resolve(p)
    local r = state.repl
    if p == nil or p == "" then
        return r.cwd
    end
    if p == "~" then
        return PROJECTS_ROOT
    end
    local parts = {}
    if p:sub(1, 1) ~= "/" then
        for seg in r.cwd:gmatch("[^/]+") do
            parts[#parts + 1] = seg
        end
    end
    for seg in p:gmatch("[^/]+") do
        if seg == ".." then
            if #parts > 0 then table.remove(parts) end
        elseif seg ~= "." and seg ~= "" then
            parts[#parts + 1] = seg
        end
    end
    if #parts == 0 then return "/" end
    return "/" .. table.concat(parts, "/")
end

local function repl_basename(p)
    local b = p:match("([^/]+)$")
    return b or p
end

local function repl_scan_cmds()
    local r = state.repl
    r.user_cmds = {}
    if not fs.is_dir(LUA_DIR) then return end
    for _, ent in ipairs(fs.list(LUA_DIR)) do
        if not ent.is_dir then
            local name = ent.name:match("^CMD_(.+)%.lua$")
            if name and #name > 0 then
                r.user_cmds[name] = LUA_DIR .. "/" .. ent.name
            end
        end
    end
end

local function exit_repl()
    local target = state.repl.return_mode or (state.doc and "edit" or "browser")
    if target == "repl" or target == "canvas" or target == "menu" or target == "usb_msc" or (target == "edit" and not state.doc) then
        target = state.doc and "edit" or "browser"
    end
    state.repl.multi = nil
    state.mode = target
    set_status("Exited REPL", 1500)
end

local function repl_call_user(fn, ...)
    local r = state.repl
    local top_level = (r.exec_depth == 0)
    if top_level then
        r.gfx_flushed = false
        sys.repl_exec(true)
    end
    r.exec_depth = r.exec_depth + 1
    local args = table.pack(...)
    local res = table.pack(xpcall(function()
        return fn(table.unpack(args, 1, args.n))
    end, debug.traceback))
    r.exec_depth = r.exec_depth - 1
    if top_level then
        sys.repl_exec(false)
        display.target("screen")
        if r.gfx_flushed and state.mode == "repl" then
            state.mode = "canvas"
            r.gfx_flushed = false
        end
    end
    return res
end

local function repl_init_env()
    local r = state.repl
    if r.env then return r.env end

    local env
    local function repl_print(...)
        local n = select("#", ...)
        local out = {}
        for i = 1, n do
            out[i] = tostring(select(i, ...))
        end
        repl_log(table.concat(out, "  "))
    end

    local function ensure_sd_if_needed(path)
        if path:match("^/sdcard") and not sd.mounted() then
            sd.mount()
        end
    end

    local function cmd_pwd()
        repl_log(r.cwd)
        return r.cwd
    end

    local function cmd_cd(p)
        if p == nil or p == "" then
            r.cwd = PROJECTS_ROOT
            return r.cwd
        end
        local target = repl_resolve(p)
        if target == "/" then
            r.cwd = "/"
            return r.cwd
        end
        ensure_sd_if_needed(target)
        if target == "/sdcard" and not sd.mounted() then
            repl_log("cd: MicroSD not mounted")
            return nil
        end
        if fs.is_dir(target) then
            r.cwd = target
            return r.cwd
        end
        repl_log("cd: not a directory: " .. target)
        return nil
    end

    local function cmd_ls(p)
        local target = repl_resolve(p)
        if target == "/" then
            repl_log("[DIR] lfs")
            if sd.mounted() or sd.mount() then
                repl_log("[DIR] sdcard")
            end
            return
        end
        ensure_sd_if_needed(target)
        if not fs.is_dir(target) then
            if fs.exists(target) then
                repl_log(target)
            else
                repl_log("ls: not found: " .. target)
            end
            return
        end
        local items = fs.list(target)
        if #items == 0 then
            repl_log("(empty)")
            return
        end
        for _, ent in ipairs(items) do
            if ent.is_dir then
                repl_log("[DIR] " .. ent.name)
            else
                repl_log(string.format("%6d %s", ent.size or 0, ent.name))
            end
        end
    end

    local function cmd_cat(p, max_bytes)
        if not p or p == "" then
            repl_log("usage: cat <file>")
            return nil
        end
        local target = repl_resolve(p)
        ensure_sd_if_needed(target)
        local data = fs.read(target)
        if not data then
            repl_log("cat: cannot read " .. target)
            return nil
        end
        local cap = max_bytes or 4096
        if #data > cap then
            repl_log(data:sub(1, cap))
            repl_log(string.format("... (%d/%d bytes shown)", cap, #data))
        else
            repl_log(data)
        end
        return data
    end

    local function cmd_mkdir(p)
        if not p or p == "" then repl_log("usage: mkdir <dir>"); return false end
        local target = repl_resolve(p)
        ensure_sd_if_needed(target)
        if fs.mkdir(target) then
            repl_log("mkdir: " .. target)
            return true
        end
        repl_log("mkdir failed: " .. target)
        return false
    end

    local function cmd_touch(p)
        if not p or p == "" then repl_log("usage: touch <file>"); return false end
        local target = repl_resolve(p)
        ensure_sd_if_needed(target)
        if fs.exists(target) then
            repl_log("exists: " .. target)
            return true
        end
        if fs.write_atomic(target, "") then
            repl_log("created: " .. target)
            return true
        end
        repl_log("touch failed: " .. target)
        return false
    end

    local function cmd_cp(src, dst)
        if not src or not dst or src == "" or dst == "" then
            repl_log("usage: cp <src> <dst>")
            return false
        end
        local s_path = repl_resolve(src)
        local d_path = repl_resolve(dst)
        ensure_sd_if_needed(s_path)
        ensure_sd_if_needed(d_path)
        if fs.is_dir(d_path) then
            d_path = (d_path == "/" and "" or d_path) .. "/" .. repl_basename(s_path)
        end
        local data = fs.read(s_path)
        if not data then
            repl_log("cp: cannot read " .. s_path)
            return false
        end
        if fs.write_atomic(d_path, data) then
            repl_log("copied -> " .. d_path)
            return true
        end
        repl_log("cp failed -> " .. d_path)
        return false
    end

    local function cmd_mv(src, dst)
        if not src or not dst or src == "" or dst == "" then
            repl_log("usage: mv <src> <dst>")
            return false
        end
        local s_path = repl_resolve(src)
        local d_path = repl_resolve(dst)
        ensure_sd_if_needed(s_path)
        ensure_sd_if_needed(d_path)
        if fs.is_dir(d_path) then
            d_path = (d_path == "/" and "" or d_path) .. "/" .. repl_basename(s_path)
        end
        if fs.rename(s_path, d_path) then
            repl_log("moved -> " .. d_path)
            return true
        end
        repl_log("mv failed: " .. s_path)
        return false
    end

    local function cmd_rm(p, rec)
        if not p or p == "" then repl_log("usage: rm [-r] <path>"); return false end
        local target = repl_resolve(p)
        if target == "/" or target == "/lfs" or target == "/lfs/.state" or
           target == PROJECTS_ROOT or target == LUA_DIR or target == "/sdcard" then
            repl_log("rm: protected path: " .. target)
            return false
        end
        ensure_sd_if_needed(target)
        if not fs.exists(target) then
            repl_log("rm: not found: " .. target)
            return false
        end
        if fs.remove(target, rec == true) then
            repl_log("removed: " .. target)
            return true
        end
        repl_log("rm failed (dir needs -r): " .. target)
        return false
    end

    local function cmd_df()
        local tot, used = fs.info()
        local mem = sys.free_mem()
        repl_log(string.format("LFS : %d / %d KB used", math.floor((used or 0) / 1024), math.floor((tot or 0) / 1024)))
        if sd.mounted() or sd.mount() then
            local stot, sfree = sd.info()
            repl_log(string.format("SD  : %d / %d MB free", math.floor((sfree or 0) / (1024 * 1024)), math.floor((stot or 0) / (1024 * 1024))))
        else
            repl_log("SD  : not mounted")
        end
        repl_log(string.format("MEM : PSRAM %dK | SRAM %dK", math.floor((mem.psram or 0) / 1024), math.floor((mem.internal or 0) / 1024)))
    end

    local function cmd_loadfile(p, mode, lenv)
        if not p or p == "" then return nil, "missing filename" end
        local target = repl_resolve(p)
        ensure_sd_if_needed(target)
        if not fs.exists(target) and not p:match("%.%w+$") then
            local with_ext = repl_resolve(p .. ".lua")
            if fs.exists(with_ext) then target = with_ext end
        end
        if not fs.exists(target) and not p:find("/", 1, true) then
            local lua_cand = LUA_DIR .. "/" .. p
            if fs.exists(lua_cand) then
                target = lua_cand
            elseif not p:match("%.%w+$") and fs.exists(lua_cand .. ".lua") then
                target = lua_cand .. ".lua"
            end
        end
        local src = fs.read(target)
        if not src then
            return nil, "cannot open " .. target
        end
        return load(src, "@" .. target, mode or "t", lenv or env)
    end

    local function cmd_run(p, ...)
        if not p or p == "" then
            repl_log("usage: run <file.lua>")
            return nil
        end
        local fn, lerr = cmd_loadfile(p, "t", env)
        if not fn then
            repl_log("run error: " .. tostring(lerr))
            return nil
        end
        local res = repl_call_user(fn, ...)
        if not res[1] then
            repl_log(tostring(res[2]))
            return nil
        end
        if res.n > 1 then
            local out = {}
            for i = 2, res.n do
                out[#out + 1] = tostring(res[i])
            end
            repl_log(table.concat(out, "\t"))
        end
        return table.unpack(res, 2, res.n)
    end

    local function cmd_cls()
        r.lines = {}
        r.scroll = 0
    end

    local function cmd_edit(p)
        if not p or p == "" then
            repl_log("usage: edit <file.lua>")
            return false
        end
        local bare = not p:find("/", 1, true) and not r.cwd:match("^/lfs/projects/[^/]+$")
        local target = bare and (LUA_DIR .. "/" .. p) or repl_resolve(p)
        if not fs.exists(target) and not repl_basename(p):match("%.%w+$") then
            target = target .. ".lua"
        end
        local proj, file = target:match("^/lfs/projects/([^/]+)/([^/]+)$")
        if not proj or not file then
            repl_log("edit: path must be under /lfs/projects/<dir>/ (or _lua)")
            return false
        end
        if fs.is_dir(target) then
            repl_log("edit: is a directory: " .. target)
            return false
        end
        if proj == "_lua" then
            ensure_lua_dir()
        end
        if not fs.exists(target) then
            fs.write_atomic(target, "")
        end
        if open_document(proj, file, 0, 1) then
            state.mode = "edit"
            set_status("Editing " .. proj .. "/" .. file, 2200)
            return true
        end
        return false
    end

    local function cmd_help()
        repl_scan_cmds()
        repl_log("FS: pwd, cd [d], ls [d], cat <f>, mkdir <d>, touch <f>, cp <s> <d>, mv <s> <d>, rm [-r] <p>, df")
        repl_log("Lua: run <file.lua>, edit <file.lua>, dofile, loadfile, clear, exit")
        repl_log("Gfx: turtle (fd/bk/lt/rt/update/done), display.line/circle, F4=Canvas")
        local ucmds = {}
        for name in pairs(r.user_cmds) do ucmds[#ucmds + 1] = name end
        table.sort(ucmds)
        if #ucmds > 0 then
            repl_log("User (_lua/CMD_*): " .. table.concat(ucmds, ", "))
        end
        repl_log("Keys: Up/Dn Hist, PgUp/Dn Scroll, F4 Gfx, ^L Clr, ^C Cancel, ^P Menu")
    end

    local repl_display = setmetatable({
        flush = function()
            display.flush()
            r.gfx_flushed = true
        end,
    }, { __index = display })

    local repl_input = setmetatable({
        poll = function(ms)
            r.gfx_flushed = false
            return input.poll(ms)
        end,
    }, { __index = input })

    env = {
        print = repl_print,
        resolve = repl_resolve,
        pwd = cmd_pwd,
        cd = cmd_cd,
        ls = cmd_ls,
        cat = cmd_cat,
        mkdir = cmd_mkdir,
        touch = cmd_touch,
        cp = cmd_cp,
        mv = cmd_mv,
        rm = cmd_rm,
        df = cmd_df,
        run = cmd_run,
        edit = cmd_edit,
        dofile = function(p) return assert(cmd_loadfile(p, "t", env))() end,
        loadfile = cmd_loadfile,
        clear = cmd_cls,
        cls = cmd_cls,
        help = cmd_help,
        exit = exit_repl,
        quit = exit_repl,
        display = repl_display,
        input = repl_input,
        turtle = turtle_module,
        io = setmetatable({
            write = function(...)
                local out = {}
                for i = 1, select("#", ...) do
                    out[i] = tostring(select(i, ...))
                end
                repl_append_inline(table.concat(out))
                if draw_repl_live and (sys.uptime_ms() - r.last_live_flush_ms >= 5) then
                    draw_repl_live()
                    r.last_live_flush_ms = sys.uptime_ms()
                end
            end,
        }, { __index = io }),
        os = setmetatable({
            exit = exit_repl,
        }, { __index = os }),
    }
    setmetatable(env, { __index = _G })
    r.env = env
    return env
end

local function repl_split_args(rest)
    local args = {}
    local i = 1
    local n = #rest
    while i <= n do
        while i <= n and rest:sub(i, i):match("%s") do i = i + 1 end
        if i > n then break end
        local q = rest:sub(i, i)
        if q == '"' or q == "'" then
            i = i + 1
            local s = i
            while i <= n and rest:sub(i, i) ~= q do i = i + 1 end
            args[#args + 1] = rest:sub(s, i - 1)
            if i <= n then i = i + 1 end
        else
            local s = i
            while i <= n and not rest:sub(i, i):match("%s") do i = i + 1 end
            args[#args + 1] = rest:sub(s, i - 1)
        end
    end
    return args
end

local REPL_SHELL_CMDS = {
    exit = true, quit = true, help = true, clear = true, cls = true,
    pwd = true, df = true, ls = true, cd = true, cat = true,
    mkdir = true, touch = true, cp = true, mv = true, rm = true, run = true,
    edit = true,
}

local function repl_eval_line(raw_line)
    local r = state.repl
    local env = repl_init_env()
    local trimmed = raw_line:match("^%s*(.-)%s*$")

    if r.multi and (trimmed == "exit" or trimmed == "quit") then
        repl_log(">> " .. raw_line)
        exit_repl()
        return
    end

    if not r.multi then
        repl_log("> " .. raw_line)
        if trimmed == "" then return end
        if r.history[#r.history] ~= raw_line then
            r.history[#r.history + 1] = raw_line
            if #r.history > REPL_MAX_HISTORY then
                table.remove(r.history, 1)
            end
        end
        r.hist_idx = 0

        local cmd, rest = trimmed:match("^([%a_][%w_%-]*)%s*(.*)$")
        if cmd then
            if not REPL_SHELL_CMDS[cmd] and not r.user_cmds[cmd] then
                repl_scan_cmds()
            end
            if REPL_SHELL_CMDS[cmd] or r.user_cmds[cmd] then
                local next_ch = trimmed:sub(#cmd + 1, #cmd + 1)
                local r1 = rest:sub(1, 1)
                local is_shell = (next_ch == "") or (
                    next_ch:match("%s") and
                    r1 ~= "=" and r1 ~= "(" and r1 ~= "[" and r1 ~= "{" and
                    r1 ~= "," and r1 ~= "+" and r1 ~= "*" and
                    not rest:match("^==") and not rest:match("^~=")
                )
                if is_shell then
                    local args = repl_split_args(rest)
                    if REPL_SHELL_CMDS[cmd] then
                        if cmd == "rm" then
                            local rec = false
                            local targets = {}
                            for _, a in ipairs(args) do
                                if a == "-r" or a == "-rf" or a == "-fr" then
                                    rec = true
                                else
                                    targets[#targets + 1] = a
                                end
                            end
                            env.rm(targets[1], rec)
                        else
                            env[cmd](table.unpack(args))
                        end
                    else
                        env.run(r.user_cmds[cmd], table.unpack(args))
                    end
                    return
                end
            end
        end
    else
        repl_log(">> " .. raw_line)
    end

    local src = r.multi and (r.multi .. "\n" .. raw_line) or raw_line
    local is_expr = false
    local fn, err = nil, nil
    if not r.multi then
        fn, err = load("return " .. src, "=repl", "t", env)
        if fn then
            is_expr = true
        end
    end
    if not fn then
        fn, err = load(src, "=repl", "t", env)
    end
    if not fn then
        if err and err:sub(-5) == "<eof>" then
            r.multi = src
            return
        end
        r.multi = nil
        repl_log("syntax: " .. tostring(err))
        return
    end

    r.multi = nil
    local res = repl_call_user(fn)
    if not res[1] then
        repl_log(tostring(res[2]))
    elseif is_expr and res.n > 1 then
        local out = {}
        for i = 2, res.n do
            out[#out + 1] = tostring(res[i])
        end
        repl_log(table.concat(out, "\t"))
    end
end

local function enter_repl()
    if usb.msc_active() or state.mode == "usb_msc" then
        exit_usb_drive_mode()
    end
    if state.doc and state.doc:dirty() then
        save_current_doc(true, true)
    else
        save_session()
    end
    ensure_lua_dir()
    local r = state.repl
    repl_init_env()
    repl_scan_cmds()
    if #r.lines == 0 then
        repl_log("Lua " .. _VERSION:gsub("^Lua ", "") .. " REPL ('help', 'run', 'edit', 'exit')")
    end
    local prev = (state.mode == "menu") and (state.menu_return_mode or "edit") or state.mode
    if prev ~= "repl" then
        if prev == "usb_msc" or prev == "menu" or prev == "canvas" then
            prev = state.doc and "edit" or "browser"
        end
        r.return_mode = prev
    end
    r.input = ""
    r.cursor = 0
    r.multi = nil
    r.scroll = 0
    state.mode = "repl"
end

local function find_fallback_doc()
    local projs = fs.list(PROJECTS_ROOT)
    for _, p in ipairs(projs) do
        if p.is_dir and p.name ~= "_lua" then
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
            if ent.is_dir and ent.name ~= "_lua" then
                state.browser_items[#state.browser_items + 1] = {
                    label = "[DIR] " .. ent.name,
                    name = ent.name,
                    is_dir = true,
                }
            end
        end
    else
        state.browser_items[#state.browser_items + 1] = {
            label = ".. (All Folders)",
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
    if state.project and fs.is_dir(PROJECTS_ROOT .. "/" .. state.project) then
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
    else
        state.browser_level = "projects"
        state.browser_project = nil
        state.browser_idx = 1
        refresh_browser()
    end
    state.mode = "browser"
end

local function open_projects_browser()
    state.browser_level = "projects"
    state.browser_project = state.project
    state.browser_idx = 1
    refresh_browser()
    if state.project then
        for i, item in ipairs(state.browser_items) do
            if item.name == state.project then
                state.browser_idx = i
                break
            end
        end
    end
    state.mode = "browser"
end

local function build_menu_root()
    local msc_on = usb.msc_active() or state.mode == "usb_msc"
    local items = {}
    items[#items + 1] = {
        label = "  Change Font [" .. state.font_id .. "]",
        action = "submenu",
        value = "fonts",
    }
    items[#items + 1] = {
        label = "  Rotate: " .. (state.rotation == "landscape" and "Switch to Portrait" or "Switch to Landscape"),
        action = "rotate",
    }
    items[#items + 1] = {
        label = "  Theme: " .. (state.dark_mode and "Switch to Light Mode" or "Switch to Dark Mode"),
        action = "dark_mode",
    }
    if state.mode == "repl" or (state.mode == "menu" and state.menu_return_mode == "repl") then
        items[#items + 1] = {
            label = "  Lua REPL: Exit to Editor",
            action = "repl_exit",
        }
    else
        items[#items + 1] = {
            label = "  Lua REPL (Interactive Shell)",
            action = "repl",
        }
    end
    items[#items + 1] = {
        label = "  BLE: Scan & Pair Keyboard",
        action = "ble_scan",
    }
    items[#items + 1] = {
        label = "  BLE: Forget Paired Keyboards",
        action = "ble_forget",
    }
    if msc_on then
        items[#items + 1] = {
            label = "  USB-C Drive Mode: Exit",
            action = "usb_msc_exit",
        }
    else
        items[#items + 1] = {
            label = "  USB-C Drive Mode (SD Card)",
            action = "usb_msc",
        }
        if state.project then
            items[#items + 1] = {
                label = "  SD: Export [" .. state.project .. "]",
                action = "sd_export",
                value = state.project,
            }
        else
            items[#items + 1] = {
                label = "  SD: Export Project...",
                action = "submenu",
                value = "sd_export_proj",
            }
        end
        items[#items + 1] = {
            label = "  SD: Import from /sdcard/import...",
            action = "submenu",
            value = "sd_import",
        }
        if sd.mounted() then
            items[#items + 1] = {
                label = "  SD: Mirror & Snapshot Now",
                action = "sd_sync",
            }
        else
            items[#items + 1] = {
                label = "  SD: Mount MicroSD Card",
                action = "sd_mount",
            }
        end
        items[#items + 1] = {
            label = "  SD: Format SD Card...",
            action = "submenu",
            value = "sd_format",
        }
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
    items[#items + 1] = {
        label = string.format("  LFS:%d/%dK | %s | PS:%dK",
            math.floor((used_b or 0) / 1024),
            math.floor((total_b or 0) / 1024),
            sd_str,
            math.floor((mem.psram or 0) / 1024)),
        action = "noop",
    }
    return "Preferences", items, 1
end

local function build_menu_fonts()
    local items = {
        { label = ".. (Back)", action = "back" },
    }
    local sel_idx = 1
    for _, f in ipairs(fonts) do
        local mark = (f.id == state.font_id) and "* " or "  "
        items[#items + 1] = {
            label = mark .. f.id .. " (" .. f.name .. ")",
            action = "font",
            value = f.id,
        }
        if f.id == state.font_id then
            sel_idx = #items
        end
    end
    return "Change Font", items, sel_idx
end

local function build_menu_sd_format()
    local items = {
        { label = ".. (Back)", action = "back" },
        { label = "  Quick Format (MBR + FAT32)", action = "sd_format_opt", value = false },
        { label = "  Erase & Format (Full Wipe)", action = "sd_format_opt", value = true },
    }
    return "Format SD Card", items, 1
end

local function build_menu_sd_export_proj()
    local items = {
        { label = ".. (Back)", action = "back" },
    }
    for _, ent in ipairs(fs.list(PROJECTS_ROOT)) do
        if ent.is_dir and ent.name ~= "_lua" then
            items[#items + 1] = {
                label = "  Export: " .. ent.name,
                action = "sd_export",
                value = ent.name,
            }
        end
    end
    if #items == 1 then
        items[#items + 1] = { label = "  (No project folders)", action = "noop" }
    end
    return "Export Project to SD", items, 1
end

local function build_menu_sd_import()
    local items = {
        { label = ".. (Back)", action = "back" },
    }
    if not sd.mounted() then
        sd.mount()
    end
    local res, err = sd.list_import()
    if not res then
        items[#items + 1] = { label = "  (No MicroSD card mounted)", action = "noop" }
        return "Import to " .. (state.project or "Imported"), items, 1
    end
    if #res.files == 0 then
        items[#items + 1] = { label = "  (/sdcard/import is empty)", action = "noop" }
    else
        for _, f in ipairs(res.files) do
            local kb = math.max(1, math.floor((f.size + 1023) / 1024))
            items[#items + 1] = {
                label = string.format("  %s (%dK)", f.name, kb),
                action = "sd_import_pick",
                value = f.name,
            }
        end
    end
    if (res.skipped or 0) > 0 then
        items[#items + 1] = {
            label = string.format("  [%d unsupported item(s) skipped]", res.skipped),
            action = "noop",
        }
    end
    return "Import to " .. (state.project or "Imported"), items, 1
end

local MENU_PAGES = {
    root = build_menu_root,
    fonts = build_menu_fonts,
    sd_format = build_menu_sd_format,
    sd_export_proj = build_menu_sd_export_proj,
    sd_import = build_menu_sd_import,
}

local function load_menu_page(page_id, keep_idx, keep_top)
    local builder = MENU_PAGES[page_id] or build_menu_root
    local title, items, default_idx = builder()
    state.menu_page = MENU_PAGES[page_id] and page_id or "root"
    state.menu_title = title
    state.menu_items = items
    state.menu_idx = math.max(1, math.min(#items, keep_idx or default_idx or 1))
    state.menu_top = keep_top or 1
end

local function push_menu_page(page_id)
    state.menu_stack[#state.menu_stack + 1] = {
        page = state.menu_page,
        idx = state.menu_idx,
        top = state.menu_top,
    }
    load_menu_page(page_id)
end

local function pop_menu_page()
    local prev = table.remove(state.menu_stack)
    if prev then
        load_menu_page(prev.page, prev.idx, prev.top)
        return true
    end
    return false
end

local function close_menu(next_mode)
    state.menu_stack = {}
    state.menu_page = "root"
    if next_mode == "canvas" then
        if state.repl.canvas_ready and present_turtle_canvas then
            state.mode = "canvas"
            present_turtle_canvas()
            return
        end
        next_mode = "repl"
    end
    state.mode = next_mode
end

local function open_menu()
    if state.mode ~= "menu" then
        state.menu_return_mode = state.mode
    end
    state.menu_stack = {}
    load_menu_page("root", 1, 1)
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

-- ==================== Turtle Graphics (Batch Mode) ====================

do
    local active_turtles = setmetatable({}, { __mode = "k" })
    local canvas_bg = nil

    local d_line   = display.line
    local d_circle = display.circle
    local d_clear  = display.clear
    local d_text   = display.text
    local d_target = display.target
    local d_blit   = display.canvas_blit
    local d_flush  = display.flush
    local d_width  = display.width
    local d_height = display.height
    local d_font   = display.font
    local d_set_font = display.set_font
    local m_sin    = math.sin
    local m_cos    = math.cos
    local m_floor  = math.floor
    local m_abs    = math.abs
    local m_max    = math.max
    local m_min    = math.min
    local m_ceil   = math.ceil
    local m_pi     = math.pi
    local RAD_PER_DEG = m_pi / 180.0

    local function parse_color(c, default_val)
        local fg, bg = theme_colors()
        if c == nil then return default_val end
        if type(c) == "boolean" then return c end
        if type(c) == "number" then return c ~= 0 end
        if type(c) == "string" then
            local lc = c:lower()
            if lc == "black" or lc == "b" or lc == "ink" or lc == "1" then return true end
            if lc == "white" or lc == "w" or lc == "0" then return false end
            if lc == "fg" then return fg end
            if lc == "bg" then return bg end
        end
        return default_val
    end

    local function init_canvas()
        local _, bg = theme_colors()
        canvas_bg = bg
        d_target("canvas")
        d_clear(canvas_bg)
        d_target("screen")
        state.repl.canvas_ready = true
    end

    local function ensure_canvas()
        if not state.repl.canvas_ready then
            init_canvas()
        end
    end

    local function draw_thick_segment(px0, py0, px1, py1, size, col)
        d_line(px0, py0, px1, py1, col)
        if size <= 1 then return end
        local r = m_max(1, m_floor(size * 0.5))
        local dx = px1 - px0
        local dy = py1 - py0
        local steps = m_max(m_abs(dx), m_abs(dy))
        if steps == 0 then
            d_circle(px0, py0, r, col, true)
            return
        end
        local stride = m_max(1, m_floor(r * 0.6))
        for i = 0, steps, stride do
            local ix = m_floor(px0 + (dx * i) / steps + 0.5)
            local iy = m_floor(py0 + (dy * i) / steps + 0.5)
            d_circle(ix, iy, r, col, true)
        end
        d_circle(px1, py1, r, col, true)
    end

    local function draw_turtle_cursor(t)
        if not t._visible then return end
        local cx = d_width() * 0.5
        local cy = d_height() * 0.5
        local px = m_floor(cx + t._x + 0.5)
        local py = m_floor(cy - t._y + 0.5)
        local rad = t._heading * RAD_PER_DEG
        local fx = m_sin(rad)
        local fy = -m_cos(rad)
        local rx = -fy
        local ry = fx
        local col = t._pencolor
        if col == nil then
            col = theme_colors()
        end
        local tx = m_floor(px + fx * 7 + 0.5)
        local ty = m_floor(py + fy * 7 + 0.5)
        local lx = m_floor(px - fx * 4 - rx * 4 + 0.5)
        local ly = m_floor(py - fy * 4 - ry * 4 + 0.5)
        local rrx = m_floor(px - fx * 4 + rx * 4 + 0.5)
        local rry = m_floor(py - fy * 4 + ry * 4 + 0.5)
        d_line(tx, ty, lx, ly, col)
        d_line(lx, ly, rrx, rry, col)
        d_line(rrx, rry, tx, ty, col)
    end

    present_turtle_canvas = function()
        ensure_canvas()
        d_target("screen")
        d_blit()
        for t in pairs(active_turtles) do
            draw_turtle_cursor(t)
        end
        d_flush()
    end

    local Turtle = {}
    Turtle.__index = Turtle

    local function new_turtle_obj()
        local fg = theme_colors()
        local t = setmetatable({
            _x = 0.0,
            _y = 0.0,
            _heading = 0.0,
            _down = true,
            _pencolor = fg,
            _pensize = 1,
            _visible = true,
        }, Turtle)
        active_turtles[t] = true
        return t
    end

    local function draw_to(t, nx, ny)
        if t._down then
            if not state.repl.canvas_ready then init_canvas() end
            local cx = d_width() * 0.5
            local cy = d_height() * 0.5
            local px0 = m_floor(cx + t._x + 0.5)
            local py0 = m_floor(cy - t._y + 0.5)
            local px1 = m_floor(cx + nx + 0.5)
            local py1 = m_floor(cy - ny + 0.5)
            d_target("canvas")
            if t._pensize <= 1 then
                d_line(px0, py0, px1, py1, t._pencolor)
            else
                draw_thick_segment(px0, py0, px1, py1, t._pensize, t._pencolor)
            end
            d_target("screen")
        end
        t._x = nx
        t._y = ny
    end

    function Turtle:setpos(x, y)
        draw_to(self, tonumber(x) or self._x, tonumber(y) or self._y)
    end
    Turtle.setposition = Turtle.setpos
    Turtle.goto_xy = Turtle.setpos

    function Turtle:setx(x)
        draw_to(self, tonumber(x) or self._x, self._y)
    end

    function Turtle:sety(y)
        draw_to(self, self._x, tonumber(y) or self._y)
    end

    function Turtle:forward(dist)
        local d = tonumber(dist) or 0
        local rad = self._heading * RAD_PER_DEG
        draw_to(self, self._x + d * m_sin(rad), self._y + d * m_cos(rad))
    end
    Turtle.fd = Turtle.forward

    function Turtle:backward(dist)
        self:forward(-(tonumber(dist) or 0))
    end
    Turtle.bk = Turtle.backward
    Turtle.back = Turtle.backward

    function Turtle:right(deg)
        self._heading = (self._heading + (tonumber(deg) or 0)) % 360
    end
    Turtle.rt = Turtle.right

    function Turtle:left(deg)
        self._heading = (self._heading - (tonumber(deg) or 0)) % 360
    end
    Turtle.lt = Turtle.left

    function Turtle:setheading(deg)
        self._heading = (tonumber(deg) or 0) % 360
    end
    Turtle.seth = Turtle.setheading

    function Turtle:home()
        self:setpos(0, 0)
        self._heading = 0.0
    end

    function Turtle:penup()
        self._down = false
    end
    Turtle.pu = Turtle.penup
    Turtle.up = Turtle.penup

    function Turtle:pendown()
        self._down = true
    end
    Turtle.pd = Turtle.pendown
    Turtle.down = Turtle.pendown

    function Turtle:isdown()
        return self._down
    end

    function Turtle:pencolor(c)
        if c == nil then return self._pencolor end
        self._pencolor = parse_color(c, self._pencolor)
        return self._pencolor
    end

    function Turtle:pensize(w)
        if w == nil then return self._pensize end
        local n = m_floor(tonumber(w) or 1)
        self._pensize = m_max(1, m_min(16, n))
        return self._pensize
    end
    Turtle.width = Turtle.pensize

    function Turtle:dot(diameter, color)
        local d = tonumber(diameter)
        if d == nil then
            d = m_max(self._pensize + 4, self._pensize * 2)
        end
        local r = m_max(0, m_floor(d * 0.5))
        local col = parse_color(color, self._pencolor)
        if not state.repl.canvas_ready then init_canvas() end
        local px = m_floor(d_width() * 0.5 + self._x + 0.5)
        local py = m_floor(d_height() * 0.5 - self._y + 0.5)
        d_target("canvas")
        d_circle(px, py, r, col, true)
        d_target("screen")
    end

    function Turtle:circle(radius, extent, steps)
        local r = tonumber(radius) or 0
        local ext = (extent == nil) and 360 or (tonumber(extent) or 0)
        if r == 0 or ext == 0 then return end
        local abs_r = m_abs(r)

        if steps == nil and m_abs(ext) == 360 and self._pensize <= 1 then
            if self._down then
                if not state.repl.canvas_ready then init_canvas() end
                local rad = self._heading * RAD_PER_DEG
                local cx_t = self._x - r * m_cos(rad)
                local cy_t = self._y + r * m_sin(rad)
                local cpx = m_floor(d_width() * 0.5 + cx_t + 0.5)
                local cpy = m_floor(d_height() * 0.5 - cy_t + 0.5)
                d_target("canvas")
                d_circle(cpx, cpy, m_floor(abs_r + 0.5), self._pencolor, false)
                d_target("screen")
            end
            return
        end

        local n = steps and m_max(3, m_floor(tonumber(steps))) or nil
        if not n then
            local arc_len = 2 * m_pi * abs_r * (m_abs(ext) / 360)
            n = m_max(12, m_min(180, m_ceil(arc_len / 4)))
        end
        local dir = (r >= 0) and -1 or 1
        local sign_ext = (ext >= 0) and 1 or -1
        local step_ang = (ext / n) * dir
        local step_len = sign_ext * 2 * abs_r * m_sin((m_abs(ext) / (2 * n)) * RAD_PER_DEG)

        local h = (self._heading + step_ang * 0.5) % 360
        local x = self._x
        local y = self._y
        if self._down then
            if not state.repl.canvas_ready then init_canvas() end
            local cx = d_width() * 0.5
            local cy = d_height() * 0.5
            local size = self._pensize
            local col = self._pencolor
            d_target("canvas")
            for i = 1, n do
                local rad = h * RAD_PER_DEG
                local nx = x + step_len * m_sin(rad)
                local ny = y + step_len * m_cos(rad)
                local px0 = m_floor(cx + x + 0.5)
                local py0 = m_floor(cy - y + 0.5)
                local px1 = m_floor(cx + nx + 0.5)
                local py1 = m_floor(cy - ny + 0.5)
                if size <= 1 then
                    d_line(px0, py0, px1, py1, col)
                else
                    draw_thick_segment(px0, py0, px1, py1, size, col)
                end
                x = nx
                y = ny
                if i < n then
                    h = (h + step_ang) % 360
                end
            end
            d_target("screen")
        else
            for i = 1, n do
                local rad = h * RAD_PER_DEG
                x = x + step_len * m_sin(rad)
                y = y + step_len * m_cos(rad)
                if i < n then
                    h = (h + step_ang) % 360
                end
            end
        end
        self._x = x
        self._y = y
        self._heading = (h + step_ang * 0.5) % 360
    end

    function Turtle:write(text, move, font_id)
        local s = tostring(text or "")
        if not state.repl.canvas_ready then init_canvas() end
        local px = m_floor(d_width() * 0.5 + self._x + 0.5)
        local py = m_floor(d_height() * 0.5 - self._y + 0.5)
        local prev_font = d_font()
        local col = self._pencolor
        d_target("canvas")
        if font_id then d_set_font(font_id) end
        local adv = d_text(px, py, s, col)
        if font_id and prev_font then d_set_font(prev_font) end
        d_target("screen")
        if move then
            self._x = self._x + adv
        end
    end

    function Turtle:pos()
        return self._x, self._y
    end
    Turtle.position = Turtle.pos

    function Turtle:xcor()
        return self._x
    end

    function Turtle:ycor()
        return self._y
    end

    function Turtle:heading()
        return self._heading
    end

    function Turtle:showturtle()
        self._visible = true
    end
    Turtle.st = Turtle.showturtle

    function Turtle:hideturtle()
        self._visible = false
    end
    Turtle.ht = Turtle.hideturtle

    function Turtle:isvisible()
        return self._visible
    end

    local default_turtle = new_turtle_obj()

    local M = {
        new = new_turtle_obj,
    }

    for k, fn in pairs(Turtle) do
        if type(fn) == "function" then
            M[k] = function(a, b, c)
                return fn(default_turtle, a, b, c)
            end
        end
    end

    function M.bgcolor(c)
        local _, bg = theme_colors()
        if canvas_bg == nil then canvas_bg = bg end
        if c == nil then return canvas_bg end
        canvas_bg = parse_color(c, canvas_bg)
        d_target("canvas")
        d_clear(canvas_bg)
        d_target("screen")
        state.repl.canvas_ready = true
        return canvas_bg
    end

    function M.clear(bg_c)
        local _, bg = theme_colors()
        if bg_c ~= nil then
            canvas_bg = parse_color(bg_c, bg)
        elseif canvas_bg == nil then
            canvas_bg = bg
        end
        d_target("canvas")
        d_clear(canvas_bg)
        d_target("screen")
        state.repl.canvas_ready = true
    end

    function M.reset(bg_c)
        local fg, bg = theme_colors()
        canvas_bg = parse_color(bg_c, bg)
        display.target("canvas")
        display.clear(canvas_bg)
        display.target("screen")
        state.repl.canvas_ready = true
        default_turtle._x = 0.0
        default_turtle._y = 0.0
        default_turtle._heading = 0.0
        default_turtle._down = true
        default_turtle._pencolor = fg
        default_turtle._pensize = 1
        default_turtle._visible = true
    end

    function M.bounds()
        local w = display.width()
        local h = display.height()
        local hx = math.floor(w / 2)
        local hy = math.floor(h / 2)
        return -hx, w - hx - 1, -(h - hy - 1), hy, w, h
    end

    function M.update()
        present_turtle_canvas()
        state.repl.gfx_flushed = true
    end

    function M.show()
        present_turtle_canvas()
        state.mode = "canvas"
        state.repl.gfx_flushed = false
    end

    function M.done()
        present_turtle_canvas()
        state.repl.gfx_flushed = false
        while true do
            local ev = input.poll(50)
            if ev ~= nil then
                if ev.type == "button" then
                    if ev.button == "key" or ev.button == "key_boot" then
                        break
                    end
                elseif ev.type == "key" and ev.pressed then
                    local k = ev.key
                    if k == "Escape" or k == "Enter" or k == "KP_Enter" or
                       k == "Space" or k == "F4" or k == "q" or k == "Q" or
                       (ev.ctrl and k == "c") then
                        break
                    end
                end
            end
        end
    end
    M.wait = M.done

    function M.globals(target)
        local dst = target or (state.repl and state.repl.env) or _G
        local names = {
            "fd", "forward", "bk", "backward", "back",
            "lt", "left", "rt", "right",
            "setpos", "setposition", "goto_xy", "setx", "sety",
            "seth", "setheading", "home",
            "pu", "penup", "up", "pd", "pendown", "down", "isdown",
            "pencolor", "bgcolor", "pensize", "width",
            "dot", "circle", "write", "reset",
            "pos", "position", "xcor", "ycor", "heading", "bounds",
            "showturtle", "st", "hideturtle", "ht", "isvisible",
            "update", "show", "done", "wait",
        }
        for _, name in ipairs(names) do
            dst[name] = M[name]
        end
        dst.tclear = M.clear
        return M
    end

    turtle_module = M
    _G.turtle = M
    package.preload["turtle"] = function() return M end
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
    local ble_st = ble.status()

    display.set_font("mono-16")

    -- Top bar (black background, white text; bottom rule separates it in Dark Mode)
    display.rect(0, 0, w, HEADER_H, true, true)
    if state.dark_mode then
        display.hline(0, HEADER_H - 1, w, fg)
    end
    local dirty_mark = (state.doc and state.doc:dirty()) and "*" or ""
    local wc = state.doc and state.doc:word_count() or 0
    local in_editor = state.doc ~= nil and state.project ~= nil and state.file ~= nil and (
        state.mode == "edit" or state.mode == "find" or state.mode == "goto" or
        (state.mode == "menu" and (state.menu_return_mode == "edit" or
         state.menu_return_mode == "find" or state.menu_return_mode == "goto"))
    )
    local right_hdr = in_editor
        and string.format("%dw %d%%", wc, pct)
        or string.format("%d%%", pct)
    local rw = display.measure(right_hdr)

    local left_src = (state.mode == "repl")
        and ("REPL:" .. state.repl.cwd)
        or (in_editor and (state.project .. "/" .. state.file .. dirty_mark) or ("LuaWriterDeck " .. APP_VERSION))
    local left_hdr = truncate_to_width(left_src, w - rw - 18)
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
        local kind = (state.browser_level == "projects") and "New Folder: " or "New File: "
        draw_footer_prompt(kind, state.new_name, nil, true)
        return
    elseif state.mode == "rename_item" then
        local kind = (state.browser_level == "projects") and "Rename Folder: " or "Rename: "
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
        left_ftr = (w >= 360) and "Enter ^N=New Esc" or "^N=New Esc"
    elseif state.mode == "menu" then
        left_ftr = "Enter=Select Esc=Back"
    elseif state.mode == "sd_import_collision" then
        left_ftr = (w >= 360) and "O=Overwrite K=Keep Both Esc=Cancel" or "O=Over K=Keep Esc"
    elseif state.mode == "sd_format_confirm" then
        left_ftr = (w >= 360) and "Y/Enter=Confirm E=Erase N/Esc=Cancel" or "Enter=Go E=Erase Esc=Back"
    elseif state.mode == "sd_format_countdown" then
        left_ftr = "Any key / button = Abort"
    elseif state.mode == "sd_format_progress" then
        left_ftr = "Formatting... Do not power off"
    elseif state.mode == "usb_msc" then
        left_ftr = "Esc / Ctrl+U / KEY = Exit"
    elseif state.mode == "repl" then
        left_ftr = (w >= 360) and "PgUp/Dn F4=Gfx ^L=Clr ^P=Menu exit" or "F4=Gfx ^L=Clr ^P=Menu exit"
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

local function wrap_repl_line(raw, cols, out)
    if #raw <= cols then
        out[#out + 1] = raw
        return
    end
    local pos = 1
    while pos <= #raw do
        if #raw - pos + 1 <= cols then
            out[#out + 1] = raw:sub(pos)
            break
        end
        local chunk = raw:sub(pos, pos + cols - 1)
        if raw:sub(pos + cols, pos + cols) == " " then
            out[#out + 1] = chunk
            pos = pos + cols + 1
        else
            local sp = chunk:match(".*()%s")
            if sp and sp > math.floor(cols / 3) then
                out[#out + 1] = raw:sub(pos, pos + sp - 2)
                pos = pos + sp
            else
                out[#out + 1] = chunk
                pos = pos + cols
            end
        end
    end
end

local function draw_repl()
    local fg = theme_colors()
    local r = state.repl
    local w = display.width()
    local h = display.height()

    display.set_font("mono-16b")
    local _, _, line_h = display.font()
    local char_w = math.max(1, (display.measure("M")))
    local cols = math.max(10, math.floor((w - PAD_X * 2) / char_w))

    local vis_lines = {}
    for _, raw in ipairs(r.lines) do
        wrap_repl_line(raw, cols, vis_lines)
    end

    local y_top = HEADER_H + 3
    local y_bot = h - FOOTER_H - 2
    local total_rows = math.max(2, math.floor((y_bot - y_top) / line_h))
    local out_rows = total_rows - 1
    local max_scroll = math.max(0, #vis_lines - out_rows)
    if r.scroll > max_scroll then r.scroll = max_scroll end
    if r.scroll < 0 then r.scroll = 0 end

    local first_vis = math.max(1, #vis_lines - out_rows - r.scroll + 1)
    local last_vis = math.min(#vis_lines, first_vis + out_rows - 1)

    local y = y_top
    for i = first_vis, last_vis do
        display.text(PAD_X, y, vis_lines[i], fg)
        y = y + line_h
    end

    local prompt = r.multi and ">> " or "> "
    local avail_cols = math.max(4, cols - #prompt - 1)
    local view_start = 1
    if r.cursor >= avail_cols then
        view_start = r.cursor - avail_cols + 2
    end
    local slice = r.input:sub(view_start, view_start + avail_cols - 1)
    display.text(PAD_X, y, prompt .. slice, fg)

    local cx = PAD_X + (#prompt + (r.cursor - (view_start - 1))) * char_w
    if cx >= w - 2 then cx = w - 3 end
    display.rect(cx, y + 1, 2, line_h - 3, fg, true)
end

local function draw_editor()
    local fg, bg = theme_colors()
    display.clear(bg)

    if state.mode == "edit" and not state.doc then
        open_projects_browser()
    end

    if state.mode == "browser" or state.mode == "new_item" or
       state.mode == "rename_item" or state.mode == "confirm_delete" then
        draw_status_bars(1, 1)
        local title = (state.browser_level == "projects")
            and "Folders"
            or ("Folder: " .. state.browser_project)
        state.browser_top = draw_list_overlay(title, state.browser_items, state.browser_idx, state.browser_top)
        display.flush()
        return
    elseif state.mode == "menu" then
        draw_status_bars(1, 1)
        state.menu_top = draw_list_overlay(state.menu_title or "Preferences", state.menu_items, state.menu_idx, state.menu_top)
        display.flush()
        return
    elseif state.mode == "sd_import_collision" then
        draw_status_bars(1, 1)
        local w = display.width()
        display.set_font("mono-16")
        local y = HEADER_H + 14
        display.text(PAD_X, y, "File Already Exists", fg)
        display.hline(PAD_X, y + 18, w - PAD_X * 2, fg)
        y = y + 28
        local target_dir = (state.sd_import_file and state.sd_import_file:lower():match("%.lua$"))
            and "_lua" or (state.sd_import_proj or "Imported")
        local target_str = target_dir .. "/" .. (state.sd_import_file or "")
        display.text(PAD_X, y, truncate_to_width("File: " .. target_str, w - PAD_X * 2), fg)
        y = y + 26
        display.text(PAD_X, y, truncate_to_width("O   : Overwrite existing file", w - PAD_X * 2), fg)
        y = y + 20
        display.text(PAD_X, y, truncate_to_width("K   : Keep both (auto-rename)", w - PAD_X * 2), fg)
        y = y + 20
        display.text(PAD_X, y, truncate_to_width("Esc : Cancel", w - PAD_X * 2), fg)
        display.flush()
        return
    elseif state.mode == "sd_format_confirm" then
        draw_status_bars(1, 1)
        local w = display.width()
        display.set_font("mono-16")
        local y = HEADER_H + 14
        display.text(PAD_X, y, "Confirm MicroSD Format", fg)
        display.hline(PAD_X, y + 18, w - PAD_X * 2, fg)
        y = y + 28
        display.text(PAD_X, y, truncate_to_width("ALL DATA on the MicroSD card", w - PAD_X * 2), fg)
        y = y + 20
        display.text(PAD_X, y, truncate_to_width("will be permanently lost!", w - PAD_X * 2), fg)
        y = y + 26
        local mode_txt = state.sd_format_erase
            and "Erase: ON (Full wipe + FAT32)"
            or  "Erase: OFF (Quick MBR + FAT32)"
        display.text(PAD_X, y, truncate_to_width(mode_txt, w - PAD_X * 2), fg)
        y = y + 26
        display.text(PAD_X, y, truncate_to_width("Y / Enter : Start 10s countdown", w - PAD_X * 2), fg)
        y = y + 20
        display.text(PAD_X, y, truncate_to_width("E         : Toggle Erase option", w - PAD_X * 2), fg)
        y = y + 20
        display.text(PAD_X, y, truncate_to_width("N / Esc   : Cancel", w - PAD_X * 2), fg)
        display.flush()
        return
    elseif state.mode == "sd_format_countdown" then
        draw_status_bars(1, 1)
        local w = display.width()
        local rem_ms = math.max(0, (state.sd_format_countdown_end or 0) - sys.uptime_ms())
        local secs = math.max(0, math.ceil(rem_ms / 1000))
        display.set_font("mono-16")
        local y = HEADER_H + 14
        display.text(PAD_X, y, "MicroSD Format Countdown", fg)
        display.hline(PAD_X, y + 18, w - PAD_X * 2, fg)
        y = y + 30
        local mode_txt = state.sd_format_erase
            and "Mode: Erase & Format (Full Wipe)"
            or  "Mode: Quick Format (MBR + FAT32)"
        display.text(PAD_X, y, truncate_to_width(mode_txt, w - PAD_X * 2), fg)
        y = y + 28
        display.text(PAD_X, y, string.format("Starting in %d second%s...", secs, secs == 1 and "" or "s"), fg)
        y = y + 24
        local bar_x = PAD_X * 2
        local bar_w = w - PAD_X * 4
        local bar_h = 18
        display.rect(bar_x, y, bar_w, bar_h, fg, false)
        local fill_w = math.floor((bar_w - 4) * math.min(10000, rem_ms) / 10000)
        if fill_w > 0 then
            display.rect(bar_x + 2, y + 2, fill_w, bar_h - 4, fg, true)
        end
        y = y + 32
        display.text(PAD_X, y, truncate_to_width("Press any key to abort", w - PAD_X * 2), fg)
        display.flush()
        return
    elseif state.mode == "sd_format_progress" then
        draw_status_bars(1, 1)
        local w = display.width()
        display.set_font("mono-16")
        local y = HEADER_H + 14
        display.text(PAD_X, y, "Formatting MicroSD Card", fg)
        display.hline(PAD_X, y + 18, w - PAD_X * 2, fg)
        y = y + 30
        local mode_txt = state.sd_format_erase
            and "Mode: Erase & Format (Full Wipe)"
            or  "Mode: Quick Format (MBR + FAT32)"
        display.text(PAD_X, y, truncate_to_width(mode_txt, w - PAD_X * 2), fg)
        y = y + 26
        local stage_txt = (state.sd_format_stage and state.sd_format_stage ~= "")
            and state.sd_format_stage
            or "Preparing..."
        display.text(PAD_X, y, truncate_to_width(stage_txt, w - PAD_X * 2), fg)
        y = y + 24
        local pct = math.max(0, math.min(100, state.sd_format_disp_pct or 0))
        local bar_x = PAD_X * 2
        local bar_w = w - PAD_X * 4
        local bar_h = 20
        display.rect(bar_x, y, bar_w, bar_h, fg, false)
        local fill_w = math.floor((bar_w - 4) * pct / 100)
        if fill_w > 0 then
            display.rect(bar_x + 2, y + 2, fill_w, bar_h - 4, fg, true)
        end
        y = y + 28
        local elapsed_s = math.max(0, math.floor((sys.uptime_ms() - (state.sd_format_start_ms or sys.uptime_ms())) / 1000))
        display.text(PAD_X, y, string.format("%d%%   Elapsed: %ds", pct, elapsed_s), fg)
        y = y + 26
        display.text(PAD_X, y, truncate_to_width("Do not remove card or power off.", w - PAD_X * 2), fg)
        display.flush()
        return
    elseif state.mode == "canvas" then
        return
    elseif state.mode == "repl" then
        draw_status_bars(1, 1)
        draw_repl()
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
        display.text(PAD_X, y, truncate_to_width("Esc / Ctrl+U / KEY to exit.", w - PAD_X * 2), fg)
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

draw_repl_live = function()
    if state.mode == "repl" then
        draw_editor()
    end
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
        elseif k == "q" then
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
        if state.doc then
            state.mode = "edit"
        elseif state.browser_level == "files" then
            state.browser_level = "projects"
            state.browser_idx = 1
            refresh_browser()
            if state.browser_project then
                select_browser_item(state.browser_project)
            end
        else
            set_status("Open a file or ^N=New", 1800)
        end
        return true
    elseif ev.ctrl and k == "n" then
        state.new_name = ""
        state.mode = "new_item"
        return true
    -- Rename (F2/Ctrl+R) and delete (Delete/Ctrl+D) intentionally disconnected for now.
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
                if name == "_lua" or fs.exists(new_p) then
                    set_status(name == "_lua" and "Reserved name" or "Folder already exists", 2200)
                elseif fs.rename(old_p, new_p) then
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
                    set_status("Renamed folder", 1800)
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
                if state.project == item.name then
                    state.doc = nil
                    local fp, ff = find_fallback_doc()
                    open_document(fp, ff, 0, 1)
                end
                refresh_browser()
                set_status("Deleted folder", 1800)
            else
                set_status("Delete failed", 2200)
            end
        else
            local target_p = PROJECTS_ROOT .. "/" .. state.browser_project .. "/" .. item.name
            if fs.remove(target_p, false) then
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
                if name == "_lua" then
                    set_status("Reserved name", 2200)
                else
                    fs.mkdir(PROJECTS_ROOT .. "/" .. name)
                    state.browser_project = name
                    state.browser_level = "files"
                    refresh_browser()
                end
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
        if not pop_menu_page() then
            close_menu(ret_mode)
        end
        return true
    elseif k == "Backspace" then
        return pop_menu_page()
    elseif k == "Up" then
        if state.menu_idx > 1 then state.menu_idx = state.menu_idx - 1 end
        return true
    elseif k == "Down" then
        if state.menu_idx < #state.menu_items then state.menu_idx = state.menu_idx + 1 end
        return true
    elseif k == "Enter" or k == "KP_Enter" then
        local item = state.menu_items[state.menu_idx]
        if not item then return true end
        if item.action == "submenu" then
            push_menu_page(item.value)
        elseif item.action == "back" then
            if not pop_menu_page() then
                close_menu(ret_mode)
            end
        elseif item.action == "font" then
            state.font_id = item.value
            display.set_font(state.font_id)
            state.goal_px = nil
            keep_cursor_visible()
            save_session()
            close_menu(ret_mode)
        elseif item.action == "rotate" then
            toggle_rotation()
            close_menu(ret_mode)
        elseif item.action == "dark_mode" then
            toggle_dark_mode()
            close_menu(ret_mode)
        elseif item.action == "repl" then
            state.menu_stack = {}
            state.menu_page = "root"
            enter_repl()
        elseif item.action == "repl_exit" then
            state.menu_stack = {}
            state.menu_page = "root"
            exit_repl()
        elseif item.action == "ble_scan" then
            ble.scan(6)
            close_menu(ret_mode)
        elseif item.action == "ble_forget" then
            ble.forget()
            close_menu(ret_mode)
        elseif item.action == "usb_msc" then
            state.menu_stack = {}
            state.menu_page = "root"
            if not enter_usb_drive_mode() then
                state.mode = ret_mode
            end
        elseif item.action == "usb_msc_exit" then
            exit_usb_drive_mode()
            close_menu("edit")
        elseif item.action == "sd_export" then
            if not sd.mounted() and not sd.mount() then
                set_status("No MicroSD card", 2200)
                return true
            end
            local proj = item.value or state.project
            if not proj then
                set_status("No project selected", 2200)
                return true
            end
            if state.doc and state.doc:dirty() and proj == state.project then
                save_current_doc(true, true)
            end
            local exp_name, err = sd.export_project(proj)
            if exp_name then
                close_menu(ret_mode)
                set_status("Exported: " .. exp_name, 3000)
            else
                set_status("Export err: " .. tostring(err), 2500)
            end
        elseif item.action == "sd_import_pick" then
            local fname = item.value
            local target_proj = state.project or "Imported"
            local ok, p1, p2 = sd.import_file(fname, target_proj, 0)
            if ok then
                if p1 ~= "_lua" then
                    open_document(p1, p2, 0, 1)
                    close_menu("edit")
                else
                    close_menu(ret_mode)
                end
                set_status("Imported " .. p1 .. "/" .. p2, 2500)
            elseif p1 == "exists" then
                state.sd_import_file = fname
                state.sd_import_proj = target_proj
                state.mode = "sd_import_collision"
            else
                set_status("Import err: " .. tostring(p2 or p1), 2500)
            end
        elseif item.action == "sd_sync" then
            save_current_doc(true, true)
            local copied = sd.mirror_all()
            close_menu(ret_mode)
            set_status("SD synced (" .. tostring(copied or 0) .. " files)", 2200)
        elseif item.action == "sd_mount" then
            close_menu(ret_mode)
            if sd.mount() then
                local copied = sd.mirror_all()
                set_status("SD mounted (" .. tostring(copied or 0) .. " synced)", 2200)
            else
                set_status("No MicroSD card", 2200)
            end
        elseif item.action == "sd_format_opt" then
            if not sd.card_present() then
                set_status("No MicroSD card detected", 2200)
            else
                state.sd_format_erase = (item.value == true)
                state.mode = "sd_format_confirm"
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

local init_proj = (cfg.project and cfg.project ~= "") and cfg.project or nil
local init_file = (cfg.file and cfg.file ~= "") and cfg.file or nil
local wal_doc_path, wal_recs = text.wal_inspect(WAL_PATH)
if wal_doc_path and wal_recs and wal_recs > 0 and fs.exists(wal_doc_path) then
    local wp, wf = wal_doc_path:match("^/lfs/projects/([^/]+)/([^/]+)$")
    if wp and wf then
        init_proj = wp
        init_file = wf
    end
end
ensure_lua_dir()
if init_proj and init_file and fs.exists(PROJECTS_ROOT .. "/" .. init_proj .. "/" .. init_file) then
    open_document(init_proj, init_file, tonumber(cfg.cursor) or 0, tonumber(cfg.top_line) or 1)
    sys.log(string.format("Resumed %s/%s cursor=%d len=%d", state.project, state.file, state.cursor, state.doc:len()))
else
    open_projects_browser()
    sys.log("Started at Projects browser")
end
if sd.mounted() then
    sd.mirror_all()
end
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

local function handle_repl_key(ev)
    local r = state.repl
    local k = ev.key

    if ev.ctrl then
        if k == "l" then
            r.lines = {}
            r.scroll = 0
            return true
        elseif k == "c" then
            r.input = ""
            r.cursor = 0
            r.multi = nil
            r.hist_idx = 0
            repl_log("^C")
            return true
        elseif k == "d" and #r.input == 0 and not r.multi then
            exit_repl()
            return true
        elseif k == "Home" or k == "a" then
            r.cursor = 0
            return true
        elseif k == "End" or k == "e" then
            r.cursor = #r.input
            return true
        end
        return false
    end

    if ev.char ~= nil then
        r.input = r.input:sub(1, r.cursor) .. ev.char .. r.input:sub(r.cursor + 1)
        r.cursor = r.cursor + #ev.char
        r.hist_idx = 0
        return true
    end

    if k == "Enter" or k == "KP_Enter" then
        local line = r.input
        r.input = ""
        r.cursor = 0
        repl_eval_line(line)
        return true
    elseif k == "Backspace" then
        if r.cursor > 0 then
            r.input = r.input:sub(1, r.cursor - 1) .. r.input:sub(r.cursor + 1)
            r.cursor = r.cursor - 1
            r.hist_idx = 0
        end
        return true
    elseif k == "Delete" then
        if r.cursor < #r.input then
            r.input = r.input:sub(1, r.cursor) .. r.input:sub(r.cursor + 2)
            r.hist_idx = 0
        end
        return true
    elseif k == "Left" then
        if r.cursor > 0 then r.cursor = r.cursor - 1 end
        return true
    elseif k == "Right" then
        if r.cursor < #r.input then r.cursor = r.cursor + 1 end
        return true
    elseif k == "Home" then
        r.cursor = 0
        return true
    elseif k == "End" then
        r.cursor = #r.input
        return true
    elseif k == "Up" then
        if #r.history > 0 then
            if r.hist_idx == 0 then
                r.saved_input = r.input
                r.hist_idx = #r.history
            elseif r.hist_idx > 1 then
                r.hist_idx = r.hist_idx - 1
            end
            r.input = r.history[r.hist_idx]
            r.cursor = #r.input
        end
        return true
    elseif k == "Down" then
        if r.hist_idx > 0 then
            if r.hist_idx < #r.history then
                r.hist_idx = r.hist_idx + 1
                r.input = r.history[r.hist_idx]
            else
                r.hist_idx = 0
                r.input = r.saved_input or ""
            end
            r.cursor = #r.input
        end
        return true
    elseif k == "PageUp" then
        r.scroll = r.scroll + 6
        return true
    elseif k == "PageDown" then
        r.scroll = math.max(0, r.scroll - 6)
        return true
    elseif k == "F4" then
        present_turtle_canvas()
        state.mode = "canvas"
        return true
    elseif k == "Escape" then
        if #r.input > 0 or r.multi then
            r.input = ""
            r.cursor = 0
            r.multi = nil
            return true
        end
        return false
    end
    return false
end

local function handle_sd_import_collision_key(ev)
    local k = ev.key
    local ret_mode = state.menu_return_mode or "edit"
    local mode = nil
    if k == "o" or k == "O" then
        mode = 1
    elseif k == "k" or k == "K" then
        mode = 2
    elseif k == "Escape" or k == "Backspace" or k == "n" or k == "N" then
        load_menu_page("sd_import")
        state.mode = "menu"
        return true
    else
        return false
    end
    local ok, p1, p2 = sd.import_file(state.sd_import_file, state.sd_import_proj, mode)
    if ok then
        if p1 ~= "_lua" then
            open_document(p1, p2, 0, 1)
            close_menu("edit")
        else
            close_menu(ret_mode)
        end
        set_status("Imported " .. p1 .. "/" .. p2, 2500)
    else
        load_menu_page("sd_import")
        state.mode = "menu"
        set_status("Import err: " .. tostring(p2 or p1), 2500)
    end
    return true
end

local function handle_sd_format_confirm_key(ev)
    local k = ev.key
    if k == "e" or k == "E" then
        state.sd_format_erase = not state.sd_format_erase
        return true
    elseif k == "y" or k == "Y" or k == "Enter" or k == "KP_Enter" then
        state.sd_format_countdown_end = sys.uptime_ms() + 10000
        state.sd_format_last_sec = 10
        state.mode = "sd_format_countdown"
        return true
    elseif k == "n" or k == "N" or k == "Escape" or k == "Backspace" then
        state.mode = "menu"
        return true
    end
    return false
end

local function dispatch_key(ev)
    if state.mode == "sd_format_progress" then
        return false
    elseif state.mode == "sd_format_countdown" then
        state.mode = "menu"
        set_status("SD format aborted", 2200)
        return true
    end
    if ev.ctrl and ev.key == "p" then
        if state.mode == "menu" or state.mode == "sd_format_confirm" or state.mode == "sd_import_collision" then
            close_menu(state.menu_return_mode or "edit")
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
    elseif state.mode == "sd_import_collision" then
        return handle_sd_import_collision_key(ev)
    elseif state.mode == "sd_format_confirm" then
        return handle_sd_format_confirm_key(ev)
    elseif state.mode == "repl" then
        return handle_repl_key(ev)
    elseif state.mode == "canvas" then
        local k = ev.key
        if k == "Escape" or k == "Enter" or k == "KP_Enter" or
           k == "Space" or k == "F4" or k == "Backspace" or
           k == "q" or k == "Q" or (ev.ctrl and k == "c") then
            state.mode = "repl"
            return true
        end
        return false
    elseif state.mode == "usb_msc" then
        if ev.key == "Escape" or (ev.ctrl and ev.key == "u") then
            exit_usb_drive_mode()
            return true
        end
        return false
    end
    return false
end

local last_status_draw = sys.uptime_ms()
local held_key = nil
local held_next_ms = 0

while true do
    local poll_ms = 500
    if state.mode == "sd_format_countdown" or state.mode == "sd_format_progress" then
        poll_ms = math.min(poll_ms, 100)
    end
    if held_key ~= nil then
        local rem = held_next_ms - sys.uptime_ms()
        poll_ms = math.max(10, math.min(poll_ms, rem))
    end

    local ev = input.poll(poll_ms)
    local dirty_ui = false

    while ev ~= nil do
        if ev.type == "button" then
            if state.mode == "sd_format_progress" then
                -- Ignore hardware buttons while formatting is underway
            elseif state.mode == "sd_format_countdown" then
                state.mode = "menu"
                set_status("SD format aborted", 2200)
                dirty_ui = true
            elseif ev.button == "key_boot" then
                if usb.msc_active() or state.mode == "usb_msc" then
                    exit_usb_drive_mode()
                else
                    enter_usb_drive_mode()
                end
                dirty_ui = true
            elseif ev.button == "key" then
                if usb.msc_active() or state.mode == "usb_msc" then
                    exit_usb_drive_mode()
                elseif state.mode == "canvas" then
                    if ev.long_press then
                        toggle_dark_mode()
                        present_turtle_canvas()
                    else
                        state.mode = "repl"
                    end
                elseif ev.long_press then
                    toggle_dark_mode()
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
                if state.mode ~= "sd_format_countdown" and state.mode ~= "sd_format_progress" and
                   REPEATABLE_KEYS[ev.key] and not ev.alt and state.mode ~= "confirm_delete" then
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
    if state.mode == "sd_format_countdown" then
        local rem_ms = (state.sd_format_countdown_end or 0) - now
        if rem_ms <= 0 then
            if state.doc and state.doc:dirty() then
                save_current_doc(true, false)
            end
            state.sd_format_disp_pct = 0
            state.sd_format_creep_ms = now
            state.sd_format_start_ms = now
            state.sd_format_last_sec = 0
            state.sd_format_stage = "Starting..."
            local ok, err = sd.format_start(state.sd_format_erase)
            if ok then
                state.mode = "sd_format_progress"
            else
                state.mode = "menu"
                set_status("Format err: " .. tostring(err), 2500)
            end
            dirty_ui = true
        else
            local sec = math.ceil(rem_ms / 1000)
            if sec ~= state.sd_format_last_sec then
                state.sd_format_last_sec = sec
                dirty_ui = true
            end
        end
    elseif state.mode == "sd_format_progress" then
        local fst = sd.format_status()
        state.sd_format_stage = fst.stage or ""
        if fst.done then
            state.sd_format_disp_pct = fst.percent or 100
            load_menu_page("root", 1, 1)
            state.mode = "menu"
            if fst.ok then
                set_status(state.sd_format_erase and "SD erased & formatted" or "SD card formatted", 3000)
            else
                local emsg = (fst.error and fst.error ~= "") and fst.error or "error"
                set_status("Format failed: " .. emsg, 3500)
            end
            dirty_ui = true
        else
            local pct = fst.percent or 0
            local el_s = math.floor((now - (state.sd_format_start_ms or now)) / 1000)
            if pct > state.sd_format_disp_pct then
                state.sd_format_disp_pct = pct
                state.sd_format_creep_ms = now
                state.sd_format_last_sec = el_s
                dirty_ui = true
            elseif fst.active and pct >= 35 and state.sd_format_disp_pct < 92 and (now - state.sd_format_creep_ms >= 250) then
                state.sd_format_disp_pct = state.sd_format_disp_pct + 1
                state.sd_format_creep_ms = now
                state.sd_format_last_sec = el_s
                dirty_ui = true
            elseif el_s ~= state.sd_format_last_sec then
                state.sd_format_last_sec = el_s
                dirty_ui = true
            end
        end
    end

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

    if dirty_ui or (now - last_status_draw >= 15000) then
        draw_editor()
        last_status_draw = sys.uptime_ms()
    end

    if repeated and held_key ~= nil then
        held_next_ms = sys.uptime_ms() + REPEAT_INTERVAL_MS
    end
end
