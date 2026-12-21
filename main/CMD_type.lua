-- CMD_type.lua: Print a file's contents character-by-character with a slight delay.
-- Usage in Lua REPL: type <file> [delay_ms] [max_bytes]

local path, delay_str, max_str = ...
if not path or path == "" then
    print("usage: type <file> [delay_ms] [max_bytes]")
    return
end

local target = resolve and resolve(path) or path
if target:match("^/sdcard") and sd and not sd.mounted() then
    sd.mount()
end

local data = fs.read(target)
if not data then
    print("type: cannot read " .. target)
    return
end

local delay_ms = tonumber(delay_str) or 15
local max_bytes = tonumber(max_str) or 4096
local truncated = false
if #data > max_bytes then
    data = data:sub(1, max_bytes)
    truncated = true
end

for i = 1, #data do
    io.write(data:sub(i, i))
    if delay_ms > 0 then
        sys.sleep_ms(delay_ms)
    end
end
if #data == 0 or data:sub(-1) ~= "\n" then
    io.write("\n")
end
if truncated then
    print(string.format("... (%d bytes shown)", max_bytes))
end
