-- C4Access live state from C4Trainer.exe. Nothing is persisted: the trainer writes trainer_state.json with a
-- heartbeat ("beat") while it runs and deletes it on exit. If the file is missing or the heartbeat stops,
-- every cheat falls back to OFF (defaults). The mod never writes this file except to clear it at startup.
local M = {}

M.defaults = {
    deaths_freeze   = false,
    tt_freeze       = false,
    crate1_bonus    = 1,      -- seconds a "1" time crate freezes the clock (1/2/3 = game default)
    crate2_bonus    = 2,
    crate3_bonus    = 3,
    inf_double_jump = false,
    invincible      = false,
    mask_lock       = -1,     -- -1 = off, 0..3 = keep Aku Aku at this level
    crate_locator   = false,
    game_speed      = 100,    -- % of normal game speed (global time dilation), 10..300
    jump_boost      = 100,    -- % of normal jump height
    run_speed       = 100,    -- % of normal run speed
    trainer_focus   = false,  -- the trainer window is in front (sent by the trainer)
    pause_in_trainer = true,  -- pause the game while the trainer is in front (controller input reaches both)
}

local function modDir()
    local src = (debug.getinfo(1, "S").source or ""):gsub("^@", "")
    return (src:match("^(.*[\\/])") or "") .. "..\\"
end

M.dir = modDir()
M.path = M.dir .. "trainer_state.json"
M.values = {}
M.trainerAlive = false

local lastText, lastBeat, beatSeenAt, missingSince = nil, nil, 0, nil
local STALE = 5   -- seconds without a new heartbeat before everything turns off

local function parse(text)
    local t = {}
    for k, v in text:gmatch('"([%w_]+)"%s*:%s*([^,}\n]+)') do
        v = v:gsub("%s+$", "")
        if v == "true" then t[k] = true
        elseif v == "false" then t[k] = false
        elseif tonumber(v) then t[k] = tonumber(v) end
    end
    return t
end

local function readFile(p)
    local f = io.open(p, "r")
    if not f then return nil end
    local s = f:read("a")
    f:close()
    return s
end

local function apply(new)
    local changed = {}
    for k, v in pairs(new) do
        if M.values[k] ~= v then changed[#changed + 1] = k end
        M.values[k] = v
    end
    return changed
end

local function defaults()
    local d = {}
    for k, v in pairs(M.defaults) do d[k] = v end
    return d
end

-- Start of a game session: no leftovers from a previous run.
function M.init()
    os.remove(M.path)
    apply(defaults())
end

-- Poll the trainer state. Returns the keys whose value changed.
function M.reload()
    local now = os.time()
    local text = readFile(M.path)
    if text == nil or text == "" then
        -- Brief gaps happen while the trainer swaps the file in; only give up after a few seconds.
        missingSince = missingSince or now
        if M.trainerAlive and now - missingSince < 3 then return {} end
        M.trainerAlive = false
        lastText, lastBeat = nil, nil
        return apply(defaults())
    end
    missingSince = nil
    local t = parse(text)
    if t.beat ~= lastBeat then lastBeat, beatSeenAt = t.beat, now end
    if now - beatSeenAt > STALE then
        -- Trainer stopped updating (crashed / killed): treat as closed.
        M.trainerAlive = false
        lastText = nil
        return apply(defaults())
    end
    M.trainerAlive = true
    if text == lastText then return {} end
    lastText = text
    local new = defaults()
    for k, v in pairs(t) do
        if M.defaults[k] ~= nil and type(v) == type(M.defaults[k]) then new[k] = v end
    end
    return apply(new)
end

function M.get(k) return M.values[k] end

return M
