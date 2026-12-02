-- C4Access <-> C4Trainer.exe file IPC (all files live in the mod folder).
--   commands.txt  (trainer -> mod)  lines "<seq>|<command> <arg>"; the mod runs each seq once.
--   status.txt    (mod -> trainer)  "key=value" lines, rewritten ~4x/s; "tick" proves the mod is alive.
local M = {}

M.dir = nil              -- set by main.lua
M.handlers = {}          -- command name -> function(arg string)
local lastSeq = nil      -- nil until the first read: existing commands at startup are skipped
local tick = 0

local function readFile(p)
    local f = io.open(p, "r")
    if not f then return nil end
    local s = f:read("a")
    f:close()
    return s
end

function M.pollCommands()
    local text = readFile(M.dir .. "commands.txt")
    if not text then
        if lastSeq == nil then lastSeq = 0 end
        return
    end
    local maxSeq = lastSeq or 0
    local todo = {}
    for line in text:gmatch("[^\r\n]+") do
        local seq, cmd, arg = line:match("^(%d+)|(%S+)%s*(.*)$")
        seq = tonumber(seq)
        if seq then
            if lastSeq ~= nil and seq > lastSeq then todo[#todo + 1] = { seq, cmd, arg } end
            if seq > maxSeq then maxSeq = seq end
        end
    end
    lastSeq = maxSeq
    table.sort(todo, function(a, b) return a[1] < b[1] end)
    for _, c in ipairs(todo) do
        local h = M.handlers[c[2]]
        if h then
            local ok, err = pcall(h, c[3])
            if not ok then print("[C4Access] command " .. c[2] .. " failed: " .. tostring(err) .. "\n") end
        else
            print("[C4Access] unknown command " .. c[2] .. "\n")
        end
    end
end

function M.writeStatus(fields)
    tick = tick + 1
    local lines = { "tick=" .. tick }
    for k, v in pairs(fields) do lines[#lines + 1] = k .. "=" .. tostring(v) end
    local tmp = M.dir .. "status.tmp"
    local f = io.open(tmp, "w")
    if not f then return end
    f:write(table.concat(lines, "\n") .. "\n")
    f:close()
    os.remove(M.dir .. "status.txt")
    os.rename(tmp, M.dir .. "status.txt")
end

return M
