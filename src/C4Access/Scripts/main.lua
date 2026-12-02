-- C4Access: Crash Bandicoot 4 assist/cheat engine for C4Trainer.exe (UE4SS v4 Lua mod).
-- No saved settings: the trainer sends live state (trainer_state.json, with heartbeat); without a running
-- trainer every cheat is off. IPC: commands.txt (trainer -> mod), status.txt (mod -> trainer). See ipc.lua.

local here = ((debug.getinfo(1, "S").source or ""):gsub("^@", "")):match("^(.*[\\/])") or ""
package.path = here .. "?.lua;" .. package.path
for _, m in ipairs({ "config", "ipc", "features" }) do package.loaded[m] = nil end

if _G.C4Access and _G.C4Access.unload then pcall(_G.C4Access.unload) end

local config = require("config")
local ipc = require("ipc")
local features = require("features")

config.init()
ipc.dir = config.dir
features.config = config
for name, fn in pairs(features.commands) do ipc.handlers[name] = fn end
features.init()

local gen = (_G.C4Access and _G.C4Access.gen or 0) + 1
local tick, busy = 0, false

-- 100 ms loop. File I/O stays on this async thread; UObject work goes to the game thread.
-- The whole body is pcall-protected: an error escaping a LoopAsync callback would stop the loop for good.
local busySince = 0
local function step()
    tick = tick + 1
    if busy and tick - busySince > 300 then busy = false end   -- game-thread job lost (e.g. during a load)
    if tick % 5 == 0 then
        local changed = config.reload()
        if #changed > 0 then
            print("[C4Access] config changed: " .. table.concat(changed, ", ") .. "\n")
            ExecuteInGameThread(function() pcall(features.onConfigChanged, changed) end)
        end
    end
    if tick % 2 == 0 then
        local ok, err = pcall(ipc.pollCommands)
        if not ok then print("[C4Access] ipc error: " .. tostring(err) .. "\n") end
    end
    if tick % 3 == 0 then pcall(ipc.writeStatus, features.status) end
    if not busy then
        busy, busySince = true, tick
        local t = tick
        ExecuteInGameThread(function()
            local ok, err = pcall(features.tick, t)
            if not ok then print("[C4Access] tick error: " .. tostring(err) .. "\n") end
            busy = false
        end)
    end
end

LoopAsync(100, function()
    if _G.C4Access.gen ~= gen then return true end
    local ok, err = pcall(step)
    if not ok then print("[C4Access] loop error: " .. tostring(err) .. "\n"); busy = false end
    return false
end)

_G.C4Access = {
    gen = gen,
    config = config,
    features = features,
    unload = function() features.unload() end,
}

print("[C4Access] loaded (trainer engine), folder " .. config.dir .. "\n")
