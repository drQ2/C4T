-- C4Access gameplay features, driven by the trainer's live state (config.lua) + one-shot commands.
-- Items marked VERIFY are best guesses from the header dump that still need an in-level test.
local M = {}
local log = function(s) print("[C4Access] " .. s .. "\n") end
local function valid(o) return o ~= nil and o.IsValid and o:IsValid() end

M.config = nil
local gen = 0

M.caps = {
    deaths_freeze = true, deaths_set = true,       -- ALavaGameState+0x5A8 (custom property), verified on PC
    tt_freeze = true, tt_set = true,               -- EXPERIMENTAL: via UObjectRules_TimeAttack:PauseTimer
    crate_bonus = true,                            -- verified in game
    inf_double_jump = true, invincible = true,     -- user-verified on the Ally (jump counter reset; damage cooldown held)
    mask = true,                                   -- verify lock behaviour
    crate_locator = true,                          -- x-ray material swap while L2 / Tab is held
    break_crates = true,                           -- ALavaBaseCrate:DestroyCrate (verified 94/104 in 1-1)
    finish_level = true,                           -- teleport into the level end's FinishBox (verified 1-1)
    game_speed = true,                             -- VERIFY: GameplayStatics.SetGlobalTimeDilation
    jump_boost = true, run_speed = true,           -- VERIFY: CharacterMovement JumpZVelocity / MaxWalkSpeed scaling
}

-- Cached game objects (re-found when they go stale, e.g. after a level change).
local C = { pc = nil, pawn = nil, aku = nil, gs = nil, refind = 0 }
local speedApplied = nil   -- time dilation we set (see applyGameSpeed)
local saved = {}   -- original values we overrode, restored when a cheat is switched off

-- After a level change the old world's controller and pawn stay "valid" until garbage collection, but their
-- world is already torn down: any call that takes them as a world context (GetGlobalTimeDilation, SetGamePaused,
-- GetTimeSeconds, GetUIBlackboard...) reads freed memory and crashes the game (seen on the Ally: AV in
-- GetGlobalTimeDilation right after a restart). So only trust a controller whose world is the one on screen.
local engine
local function currentWorldAddr()
    if not valid(engine) then engine = FindFirstOf("GameEngine") end
    if not valid(engine) then return nil end
    local ok, addr = pcall(function()
        local w = engine.GameViewport.World
        return valid(w) and w:GetAddress() or nil
    end)
    return ok and addr or nil
end

-- cur: optional, pass currentWorldAddr() when checking many actors in a loop.
local function inCurrentWorld(actor, cur)
    cur = cur or currentWorldAddr()
    if not cur then return false end
    local ok, addr = pcall(function()
        local level = actor:GetOuter()            -- ULevel (persistent or a streamed sub-level)
        local world = level.OwningWorld           -- the persistent world, also for streamed sub-levels
        if not valid(world) then world = level:GetOuter() end
        return valid(world) and world:GetAddress() or nil
    end)
    return ok and addr == cur
end

local function dropRefs()
    C.pc, C.pawn, C.pawnAddr, C.aku, C.gs, C.ta = nil, nil, nil, nil, nil, nil
    C.refind = 0
    saved = {}
    if M.forgetWorld then pcall(M.forgetWorld) end
end

local function refreshRefs()
    -- New world on screen (level load / restart): forget everything from the old one, even if its controller is
    -- already gone (then the check below never fires, and the death freeze carried the old level's count over).
    local world = currentWorldAddr()
    if world ~= C.worldAddr then
        dropRefs()
        C.worldAddr = world
    end
    if valid(C.pc) and not inCurrentWorld(C.pc, world) then dropRefs() end
    -- The front end's controller lingers into levels, so prefer the controller that actually has a pawn.
    if not valid(C.pc) or not valid(C.pc.Pawn) then
        C.refind = C.refind - 1
        if C.refind > 0 then return end
        C.refind = 20
        local best
        for _, p in ipairs(FindAllOf("LavaPlayerController") or {}) do
            if valid(p) and inCurrentWorld(p) then
                if valid(p.Pawn) then best = p; break end
                best = best or p
            end
        end
        C.pc = best
        if not valid(C.pc) then return end
    end
    local pawn = C.pc.Pawn
    if not valid(pawn) then C.pawn = nil; C.pawnAddr = nil; C.aku = nil; return end
    -- Compare addresses: UE4SS hands out a new Lua wrapper on every property read.
    local addr = pawn:GetAddress()
    if addr ~= C.pawnAddr or not valid(C.pawn) then
        C.pawn = pawn
        C.pawnAddr = addr
        C.aku = nil
        C.ta = nil
        C.gs = nil
        saved = {}
        -- The world on screen (FindFirstOf("World") can return a streamed sub-level such as L134_design).
        local okw, wn = pcall(function() return engine.GameViewport.World:GetFName():ToString() end)
        C.level = okw and wn or "?"
        -- The level-table row the game is playing (e.g. "2-3B"): the front end keeps it in its UI blackboard as
        -- "levelName". It tells B levels from their main level, which share one map. Read-only.
        C.levelRow = nil
        pcall(function()
            FindFirstOf("TfbUIScreenManager").UIBlackboardMap:ForEach(function(k, v)
                if k:get():ToString() ~= "FrontendBlackboard_bb" then return end
                v:get()._entries:ForEach(function(ek, ev)
                    if ek:get():ToString() == "levelName" then C.levelRow = ev:get()._dataString:ToString() end
                end)
            end)
        end)
        for _, comp in ipairs(FindAllOf("LavaAkuAkuMaskPlayerComponent") or {}) do
            local ok, owner = pcall(function() return comp:GetOwner() end)
            if ok and valid(owner) and owner:GetAddress() == pawn:GetAddress() then C.aku = comp end
        end
    end
    if not valid(C.gs) then
        -- The world's own GameState, never a leftover from the previous level.
        local ok, gs = pcall(function() return engine.GameViewport.World.GameState end)
        C.gs = (ok and valid(gs)) and gs or nil
    end
end

---------------------------------------------------------------------------
-- Time trial.
-- UObjectRules_TimeAttack (in GameState.ActiveObjectRules during a time trial) owns the clock:
--   PauseTimer(int CratePauseTime), GetTimeTrialSaveTime(), GetTotalTimeTrialPauseTime(), GetTimeTrialPauseTime().
-- Final time = elapsed - total crate pause credit, so big crate bonuses could push it below zero (seen: -8:19).
-- Fix: never let a crate credit more than what is currently on the clock ("headroom").
---------------------------------------------------------------------------
local timeCrateCls, timeAttackCls
local original = {}      -- crate full name -> original TimePaused (1/2/3)
local crates = {}        -- crate full name -> crate object
local headroom = nil     -- seconds currently on the TT clock (nil = unknown / no time trial)

local function call(o, fn)
    local ok, v = pcall(function() return o[fn](o) end)
    if ok and type(v) == "number" then return v end
    return nil
end

function M.applyCrateBonus(crate)
    if not valid(crate) then return end
    local key = crate:GetFullName()
    local orig = original[key]
    if orig == nil then
        orig = crate.TimePaused
        if type(orig) ~= "number" or orig < 1 or orig > 3 then return end
        original[key] = orig
        crates[key] = crate
    end
    local v = M.config.get("crate" .. orig .. "_bonus")
    local want = (type(v) == "number") and math.floor(v + 0.5) or orig
    -- Clock freeze and crate time don't combine: a stopped clock has nothing to subtract from, so while
    -- frozen, crates give 0 (crediting even their normal 1-3 s on a frozen clock went negative: −96.69 s).
    if M.config.get("tt_freeze") then want = 0 end
    -- Never credit more than what is on the clock right now, down to 0.
    if headroom ~= nil then
        want = math.max(0, math.min(want, math.floor(headroom)))
    end
    if crate.TimePaused ~= want then crate.TimePaused = want end
end

function M.applyAllCrateBonuses()
    local cur = currentWorldAddr()
    for _, c in ipairs(FindAllOf("LavaTimeCrate") or {}) do
        if inCurrentWorld(c, cur) then pcall(M.applyCrateBonus, c) end
    end
end

local function findTimeAttack()
    if valid(C.ta) then return C.ta end
    if not valid(C.gs) then return nil end
    timeAttackCls = timeAttackCls or StaticFindObject("/Script/Lava.ObjectRules_TimeAttack")
    if not timeAttackCls then return nil end
    local found
    pcall(function()
        C.gs.ActiveObjectRules:ForEach(function(_, e)
            local r = e:get()
            if valid(r) and r:IsA(timeAttackCls) then found = r end
        end)
    end)
    C.ta = found
    return found
end

-- Freeze = a background "frozen time" counter credited to the clock as it accrues, through the same
-- PauseTimer(seconds) path time crates use: the HUD clock visibly stops and the final time is
-- (elapsed - frozen time), so it can never go negative. Time comes from the engine's *game* time
-- (GameplayStatics.GetTimeSeconds), not our loop timing: it doesn't advance while paused and runs slower
-- under time-slow, so the credit can only ever be <= what the clock counted (never overshoots).
local freeze = { last = nil, owed = 0.0 }
local statics
local function realSeconds()
    statics = statics or StaticFindObject("/Script/Engine.Default__GameplayStatics")
    if not valid(statics) or not valid(C.pc) then return nil end
    local ok, t = pcall(function() return statics:GetTimeSeconds(C.pc) end)
    if ok and type(t) == "number" then return t end
    return nil
end

local function updateFreeze(ta)
    local now = realSeconds()
    if not M.config.get("tt_freeze") or not now then freeze.last, freeze.owed = nil, 0.0; return end
    if freeze.last then
        local dt = now - freeze.last
        if dt > 0 and dt < 5 then freeze.owed = freeze.owed + dt end   -- ignore huge gaps (loads, pauses)
    end
    freeze.last = now
    local whole = math.floor(freeze.owed)
    if whole >= 1 then
        freeze.owed = freeze.owed - whole
        pcall(function() ta:PauseTimer(whole) end)
    end
end

local traceTT   -- defined below (forward declaration: updateTimeTrial calls it)

local function updateTimeTrial(tick, s)
    local ta = (tick % 20 == 0 or valid(C.ta)) and findTimeAttack() or nil
    if not valid(ta) then
        headroom = nil; freeze.last, freeze.owed = nil, 0.0; s.tt_active = 0
        pcall(traceTT, tick, false)
        return
    end
    s.tt_active = 1
    local save = call(ta, "GetTimeTrialSaveTime")
    local total = call(ta, "GetTotalTimeTrialPauseTime")
    local pause = call(ta, "GetTimeTrialPauseTime")
    s.tt_save = save or "?"
    s.tt_total_pause = total or "?"
    s.tt_pause = pause or "?"
    headroom = (save and save >= 0) and save or nil
    -- The run's real duration (the game's own elapsed time = clock + all credited seconds). Used by the
    -- record guard to replace an invalid (negative) best time with an honest one.
    if save and total then
        local elapsed = save + total
        if M.lastRunElapsed and elapsed < M.lastRunElapsed - 1 then M.lastRunElapsed = nil end   -- new run / restart
        if elapsed > 0 and (not M.lastRunElapsed or elapsed > M.lastRunElapsed) then M.lastRunElapsed = elapsed end
        s.tt_elapsed = string.format("%.2f", elapsed)
    end
    -- Re-apply bonuses with the current headroom (cheap: cached crate objects only).
    for k, c in pairs(crates) do
        if valid(c) then pcall(M.applyCrateBonus, c) else crates[k] = nil end
    end
    updateFreeze(ta)
    s.tt_freeze_owed = string.format("%.2f", freeze.owed)
    pcall(traceTT, tick, true, save, total, pause)
end

-- Set clock: can only move the clock DOWN (credit = current - target, > 0), and only mid-run.
local function setClock(target)
    local ta = findTimeAttack()
    if not valid(ta) then log("set clock: not in a time trial"); return end
    local save = call(ta, "GetTimeTrialSaveTime")
    if not save or save < 0 then log("set clock: clock unreadable or run over"); return end
    target = math.max(0, target)
    local diff = math.floor(save - target)
    if diff == 0 then log("set clock: already there"); return end
    -- PauseTimer(n) changes the real time instantly (verified: 5.29 -> 30.29, 40.31 -> 1.31) but also tells the
    -- on-screen clock to hold still for |n| seconds (the time-crate effect). Prefer CalculateTotalTimerPause, which
    -- should only adjust the total; fall back to PauseTimer if the game ignores it. Then push the new value to the
    -- on-screen timer widgets so the display jumps too.
    local how = "CalculateTotalTimerPause"
    pcall(function() ta:CalculateTotalTimerPause(diff) end)
    local after = call(ta, "GetTimeTrialSaveTime")
    if not after or math.abs(after - save) < 0.5 then
        how = "PauseTimer"
        pcall(function() ta:PauseTimer(diff) end)
        after = call(ta, "GetTimeTrialSaveTime")
    end
    if after then
        for _, w in ipairs(FindAllOf("LavaTimerWidget") or {}) do
            pcall(function() if w:IsVisible() then w.Float = after end end)
            pcall(function() w:Unpause() end)
        end
    end
    log(string.format("set clock %.2f -> target %.2f via %s (%d) -> now %s", save, target, how, diff, tostring(after)))
end

-- Time-trial trace (diagnostics): one line per second during a run, rewritten at each run start.
local trace = { f = nil, last = 0 }
traceTT = function(tick, active, save, total, pause)
    if not active then
        if trace.f then trace.f:close(); trace.f = nil end
        return
    end
    if not trace.f then
        trace.f = io.open(M.config.dir .. "tt_trace.txt", "w")
        if trace.f then trace.f:write("tick\tsave\ttotal_pause\tpause\tfreeze_owed\theadroom\tcrates\n") end
    end
    if trace.f and tick - trace.last >= 10 then
        trace.last = tick
        local n = 0
        for _ in pairs(crates) do n = n + 1 end
        trace.f:write(string.format("%d\t%s\t%s\t%s\t%.2f\t%s\t%d\n", tick, tostring(save), tostring(total), tostring(pause),
            freeze.owed, tostring(headroom), n))
        trace.f:flush()
    end
end

---------------------------------------------------------------------------
-- Record guard: a saved best time-trial time must never be negative. If one appears, KEEP the relic the
-- run earned and replace only the time with an honest one: the faster of the previous valid best and the
-- run's real duration (game elapsed time incl. credited seconds). Then write the save to disk.
---------------------------------------------------------------------------
local levelKeys = nil
local records = {}       -- level key -> { best, relic }

local function loadLevelKeys()
    if levelKeys then return levelKeys end
    local dt = StaticFindObject("/UserInterfaceSPProduction/Data/SP_GameLevels.SP_GameLevels")
    local lib = StaticFindObject("/Script/Engine.Default__DataTableFunctionLibrary")
    if not valid(dt) or not valid(lib) then return nil end
    local names = {}
    lib:GetDataTableRowNames(dt, names)
    local keys = {}
    for _, nm in ipairs(names) do
        for _, f in ipairs({ function() return nm:ToString() end, function() return nm:get():ToString() end }) do
            local ok, v = pcall(f)
            if ok and type(v) == "string" then keys[#keys + 1] = v; break end
        end
    end
    if #keys > 0 then levelKeys = keys end
    return levelKeys
end

local function saveManager()
    if not valid(C.sm) then C.sm = FindFirstOf("LavaSaveManager") end
    return valid(C.sm) and C.sm or nil
end

local function guardRecords()
    local sm = saveManager()
    local keys = loadLevelKeys()
    if not sm or not keys then return end
    local fixed = false
    for _, k in ipairs(keys) do
        local best = sm:GetBestTimeTrialTime(k)
        local relic = sm:GetTimeTrialRelic(k)
        local prev = records[k]
        if type(best) == "number" then
            if best < 0 then
                local newBest = nil
                local run = M.lastRunElapsed
                if type(run) == "number" and run > 0 then newBest = run end
                if prev and type(prev.best) == "number" and prev.best > 0 and (not newBest or prev.best < newBest) then
                    newBest = prev.best
                end
                newBest = newBest or 1.0   -- no information at all: smallest sensible positive time
                sm:SetBestTimeTrialTime(k, newBest)   -- relic is left exactly as the run earned it
                records[k] = { best = newBest, relic = relic }
                log(string.format("record guard: %s best %.2f -> %.2f (relic %s kept)", k, best, newBest, tostring(relic)))
                fixed = true
            else
                records[k] = { best = best, relic = relic }
            end
        end
    end
    if fixed then pcall(function() sm:FlushPersistentDataToDisc(false) end) end
end

-- Explicit record edit from the trainer / dev: "setrecord <levelkey> <seconds> [relic]"
local pendingRecord = {}
local function setRecord(arg)
    local k, t, r = arg:match("^(%S+)%s+([%d%.]+)%s*(%-?%d*)$")
    if not k then log("setrecord: bad args '" .. tostring(arg) .. "'"); return end
    pendingRecord[#pendingRecord + 1] = { k, tonumber(t), tonumber(r) }
end

local function applyPendingRecords()
    if #pendingRecord == 0 or not valid(C.pawn) then return end   -- only once a save is loaded (in a level)
    local sm = saveManager()
    if not sm then return end
    for _, p in ipairs(pendingRecord) do
        sm:SetBestTimeTrialTime(p[1], p[2])
        if p[3] then sm:SetTimeTrialRelic(p[1], p[3]) end
        records[p[1]] = { best = p[2], relic = p[3] or sm:GetTimeTrialRelic(p[1]) }
        log(string.format("setrecord %s = %.2f relic %s", p[1], p[2], tostring(p[3])))
    end
    pendingRecord = {}
    pcall(function() sm:FlushPersistentDataToDisc(false) end)
end

---------------------------------------------------------------------------
-- The game's own developer cheat manager (ULavaCheatManager) survives in the shipping build:
--   ToggleGodMode / GetIsGodMode, GrantMeAkuMask(EAkuMaskLevel), Set/GetDebugOptionValue(EDebugOptionSP, bool).
-- UE4SS's CheatManagerEnabler only creates a plain UCheatManager, so we install a LavaCheatManager as the
-- controller's CheatManager (a UPROPERTY, which also keeps it from being garbage collected).
---------------------------------------------------------------------------
local cheatCls

local function cheatManager()
    if not valid(C.pc) then return nil end
    local cm = C.pc.CheatManager
    if valid(cm) and cheatCls and cm:IsA(cheatCls) then return cm end
    cheatCls = cheatCls or StaticFindObject("/Script/Lava.LavaCheatManager")
    if not cheatCls then return nil end
    cm = StaticConstructObject(cheatCls, C.pc)
    if not valid(cm) then return nil end
    C.pc.CheatManager = cm
    log("installed LavaCheatManager on " .. C.pc:GetFName():ToString())
    return cm
end

-- Infinite double jump. The dev flag (DBG_InfiniteJump) is accepted but has no effect in the shipping build
-- (its gameplay check is compiled out), so use the engine's jump counter: once Crash has used his double
-- jump (JumpCurrentCount reaches the max), knock the count back so another double jump is available.
local isCortex, cortexDashRearm   -- defined below (Cortex section)
local cortex = { addr = nil, is = false, hookAddr = nil, wasDash = false }
local function applyJumps()
    local pawn = C.pawn
    if not valid(pawn) then return end
    isCortex(pawn)   -- keeps cortex.is current for the jump hook
    if cortex.is then
        local ok, err = pcall(cortexDashRearm)
        if not ok then log("cortex dash: " .. tostring(err)) end
    end
    if M.config.get("inf_double_jump") then
        local maxc = pawn.JumpMaxCount
        if type(maxc) == "number" and maxc >= 2 and pawn.JumpCurrentCount >= maxc then
            pawn.JumpCurrentCount = maxc - 1
        end
    end
end

-- Cortex (BP_CP3705) has one jump (JumpMaxCount 1) and one air dash per jump: an air dash adds the gameplay effect
-- GE_CP3705_DashPrevention, and landing clears it. His jump ability won't start in the air (even with
-- JumpMaxCount raised), so for him "infinite double jump" works like this: a jump press in the air, after he has
-- jumped (or after the ledge grace time), sets his movement mode to Walking for an instant (a landing, so the game
-- re-arms the air dash itself) and launches him up at his jump speed. Verified on PC in 7-2: 4 air dashes in one
-- airtime.
-- The press is caught by hooking the jump ability's K2_ShouldAbilityRespondToInputPayload, which the game calls on
-- every jump press, also in the air (where it says no). A 16 ms LoopAsync poll was tried first and froze the game
-- (UE4SS, ExecuteInGameThread at ~60 Hz).
local JUMP_RESPOND_FN = "/CharacterCommon/Abilities/IA_CombatCharacter_Jump_Base.IA_CombatCharacter_Jump_Base_C:K2_ShouldAbilityRespondToInputPayload"

-- Cortex is the controller's current, live pawn (not one dying or being replaced at a respawn: reading through
-- such a pawn crashed UE4SS's property lookup on the Ally, 2026-11-30).
local function livePawn()
    local pawn, pc = C.pawn, C.pc
    if not (valid(pawn) and valid(pc)) then return nil end
    local ok, cur = pcall(function() return pc.Pawn end)
    if not (ok and valid(cur) and cur:GetAddress() == pawn:GetAddress()) then return nil end
    local mc = pawn.CharacterMovement
    if not valid(mc) then return nil end
    return pawn, mc
end

-- In the air = falling (3) or the game's own bounce state (6: bouncing off a crate or an enemy).
local function inAir(mc)
    local m = mc.MovementMode
    return m == 3 or m == 6
end

local function cortexAirJump()
    if not (cortex.is and M.config.get("inf_double_jump")) then return end
    local pawn, mc = livePawn()
    if not pawn then return end
    if not inAir(mc) then return end                                               -- on the ground: the game jumps
    if mc.MovementMode == 3 and pawn.JumpCurrentCount < 1 and mc.JumpGracePeriodFallingTime < 0.25 then return end   -- ledge grace jump
    mc:SetMovementMode(1, 0)
    pawn:LaunchCharacter({ X = 0, Y = 0, Z = mc.JumpZVelocity }, false, true)
end

-- Infinite air dash: when an air dash ends, a fake landing (Walking, then Falling again) re-arms the next dash,
-- so dashes chain without a jump in between (verified PC 7-2: 4 dashes from one jump). Checked every tick.
cortexDashRearm = function()
    if not (cortex.is and M.config.get("inf_double_jump")) then cortex.wasDash = false; return end
    local pawn, mc = livePawn()
    if not pawn then cortex.wasDash = false; return end
    local asc = pawn.AbilitySystem
    if not valid(asc) then return end
    local dashing = false
    local c = {}
    asc:GetOwnedGameplayTags(c)
    for _, e in ipairs(c.GameplayTags or {}) do
        if e:get().TagName:ToString() == "Ability.DashRootForce.Horizontal" then dashing = true; break end
    end
    if cortex.wasDash and not dashing and inAir(mc) then
        mc:SetMovementMode(1, 0)
        mc:SetMovementMode(3, 0)
    end
    cortex.wasDash = dashing
end

-- (Re)hook when Cortex's level loads the jump ability blueprint (a new level can load a new copy of it).
local function ensureCortexHook()
    local f = StaticFindObject(JUMP_RESPOND_FN)
    if not valid(f) then return end
    local a = f:GetAddress()
    if a == cortex.hookAddr then return end
    local myGen = gen
    local ok, err = pcall(RegisterHook, JUMP_RESPOND_FN, function()
        if myGen ~= gen or not cortex.is then return end
        -- Next frame, outside the ability system's input handling.
        ExecuteInGameThread(function()
            local ok2, e2 = pcall(cortexAirJump)
            if not ok2 then log("cortex air jump: " .. tostring(e2)) end
        end)
    end)
    if ok then cortex.hookAddr = a; log("cortex: jump hook installed") else log("cortex: hook failed: " .. tostring(err)) end
end

isCortex = function(pawn)
    local a = pawn:GetAddress()
    if a ~= cortex.addr then
        cortex.addr = a
        local ok, n = pcall(function() return pawn:GetClass():GetFName():ToString() end)
        cortex.is = ok and n:find("^BP_CP3705") ~= nil
        if cortex.is then pcall(ensureCortexHook) end
    end
    return cortex.is
end

-- Invincibility (EXPERIMENTAL). God mode's flag is accepted but appears compiled out of the shipping build,
-- so also hold the Aku Aku component's post-hit damage cooldown on (the game's own brief invulnerability).
local function applyInvincible()
    local want = M.config.get("invincible") and true or false
    local cm = cheatManager()
    if cm and cm:GetIsGodMode() ~= want then cm:ToggleGodMode() end
    if valid(C.aku) then
        if want then
            if not C.aku.bInDamageCooldown then C.aku.bInDamageCooldown = true end
            saved.cooldownHeld = true
        elseif saved.cooldownHeld then
            C.aku.bInDamageCooldown = false
            saved.cooldownHeld = nil
        end
    end
end

-- Aku Aku mask. GrantMeAkuMask goes through the real pickup path (mask actor, effects, protection). Whether its
-- argument SETS the level or it just adds one is unclear (1 -> 2 when called with 2 fits both), so always ask
-- for current + 1: that raises exactly one level either way. One grant at a time, rate-limited.
-- Lowering writes CurrentMaskLevel directly (best effort).
local maskGrantAt = -1000
local function grantOnce(cur)
    local cm = cheatManager()
    if not cm then return false end
    cm:GrantMeAkuMask(math.min(3, cur + 1))
    maskGrantAt = os.time()
    return true
end

local maskTarget = nil   -- pending one-shot "set mask" target
local function setMask(level)
    maskTarget = math.max(0, math.min(3, math.floor(level)))
end

local function applyMask()
    if not valid(C.aku) then return end
    local cur = C.aku.CurrentMaskLevel
    if type(cur) ~= "number" then return end
    -- One-shot target from the trainer's "apply".
    if maskTarget ~= nil then
        if cur < maskTarget then
            if os.time() - maskGrantAt >= 1 then grantOnce(cur) end
            return
        elseif cur > maskTarget then
            C.aku.CurrentMaskLevel = maskTarget
        end
        maskTarget = nil
        return
    end
    -- Lock: keep AT LEAST the chosen level (restores it after hits), never spamming.
    local lock = M.config.get("mask_lock")
    if type(lock) == "number" and lock >= 1 and cur < lock and os.time() - maskGrantAt >= 2 then
        grantOnce(cur)
    end
end

-- (Infinite lives was removed: the PlayerLives.UpdateLives console variable didn't work as a cheat, and the mod no
-- longer touches lives at all.)

---------------------------------------------------------------------------
-- Crates: live counter (the game's own HUD numbers) and "break all".
-- Break all = ApplyMaxDamage on every loaded, breakable, score-counting crate. Skipped on purpose:
--   checkpoint crates (breaking one far ahead moves your respawn past unplayed sections), crates that are
--   already broken (health 0) and unmaterialized outline crates. Areas that are not streamed in have no crate
--   actors yet, so pressing again later picks those up. Explosions (TNT / Nitro) are survived by holding the
--   Aku Aku post-hit cooldown for a few seconds.
---------------------------------------------------------------------------
local function crateCounts()
    if not valid(C.gs) then return nil end
    local okS, scored = pcall(function() return C.gs:GetScoredCrateCount() end)
    local okT, total = pcall(function() return C.gs:GetTotalCrateCount() end)
    if okS and okT and type(scored) == "number" and type(total) == "number" then return scored, total end
    return nil
end

local function wumpaCounts()
    -- ALavaPlayerState.CollectedWumpa / TotalWumpa (1-1: x/354). GetScoredCollectibleCount was a different
    -- collectible (total 1).
    if not valid(C.pc) then return nil end
    local ok, got, total = pcall(function()
        local ps = C.pc.PlayerState
        return ps.CollectedWumpa, ps.TotalWumpa
    end)
    if ok and type(got) == "number" and type(total) == "number" and total > 0 then return got, total end
    return nil
end

local shieldUntil = 0
local baseCrateCls, checkpointCrateCls, strongCrateCls, bounceCrateCls
local function breakAllCrates()
    if not valid(C.pawn) then log("break crates: not in a level"); return end
    baseCrateCls = baseCrateCls or StaticFindObject("/Script/Lava.LavaBaseCrate")
    checkpointCrateCls = checkpointCrateCls or StaticFindObject("/Script/Lava.LavaCheckpointCrate")
    strongCrateCls = strongCrateCls or StaticFindObject("/Script/Lava.LavaStrongCrate")
    bounceCrateCls = bounceCrateCls or StaticFindObject("/Script/Lava.LavaBounceCrate")
    -- Hard (reinforced) and bouncy crates ignore DestroyCrate; they break from Aku Aku invincibility damage like in
    -- normal play (bouncy verified on the Ally: broke and counted). A blueprint asset, so looked up fresh each time.
    local akuDamage = StaticFindObject("/CharacterCommon/Data/DT_AkuDamage.DT_AkuDamage_C")
    if not valid(akuDamage) then akuDamage = nil end
    shieldUntil = os.time() + 6
    local broken, skipped = 0, 0
    local cur = currentWorldAddr()
    for _, c in ipairs(FindAllOf("LavaBaseCrate") or {}) do
        local ok = pcall(function()
            if not valid(c) or not inCurrentWorld(c, cur) then return end
            if checkpointCrateCls and c:IsA(checkpointCrateCls) then skipped = skipped + 1; return end
            if not c.bIsBreakable or not c.bCountInCrateScore or (c.bIsOutlineCrate and not c.bHasBeenMaterialized) then
                skipped = skipped + 1; return
            end
            -- DestroyCrate(instigator) is the game's own break: loot, effects and the crate score (verified 0 -> 1/104).
            -- (ApplyMaxDamage did nothing: crates report health -1.)
            if akuDamage and ((strongCrateCls and c:IsA(strongCrateCls)) or (bounceCrateCls and c:IsA(bounceCrateCls))) then
                -- Already broken = state "Inactive". (bHidden is no use: far-away crates are hidden too, in states
                -- Idle / CulledIdle / Unspawned, and still need breaking.)
                if c:GetCurrentStateName():ToString() == "Inactive" then skipped = skipped + 1; return end
                c:DamageCrate(C.pawn, akuDamage)
            else
                c:DestroyCrate(C.pawn)
            end
            broken = broken + 1
        end)
        if not ok then skipped = skipped + 1 end
    end
    log(string.format("break crates: broke %d, skipped %d", broken, skipped))
    M.lastBreak = string.format("%d broken, %d skipped", broken, skipped)
end

-- Finish level: move Crash into the level end's finish box, so the game runs its own ending (crate count, gems,
-- results screen, normal save of the finish). Only possible where the level end is loaded (it is in the level's
-- design layer, loaded from the start in 1-1); boss levels etc. without one report it.
local function finishLevel()
    if not valid(C.pawn) then M.lastFinish = "not in a level"; return end
    local cur = currentWorldAddr()
    local target
    for _, e in ipairs(FindAllOf("LavaLevelEnd") or {}) do
        if valid(e) and inCurrentWorld(e, cur) then
            local ok, ended = pcall(function() return e.LevelEnded end)
            if not (ok and ended == true) then target = e; break end
        end
    end
    if not target then
        M.lastFinish = "not possible here (no level end loaded)"
        log("finish level: no level end loaded")
        return
    end
    local loc
    pcall(function() local fb = target.FinishBox; if valid(fb) then loc = fb:K2_GetComponentLocation() end end)
    loc = loc or target:K2_GetActorLocation()
    C.pawn:K2_SetActorLocation({ X = loc.X, Y = loc.Y, Z = loc.Z + 50 }, false, {}, true)
    M.lastFinish = "finished"
    log(string.format("finish level: moved to %s (%.0f %.0f %.0f)", target:GetFName():ToString(), loc.X, loc.Y, loc.Z))
end

-- Keep Crash safe from the blasts for a few seconds after "break all" (same hold as invincibility).
local function applyShield()
    if not valid(C.aku) then return end
    if os.time() < shieldUntil then
        if not C.aku.bInDamageCooldown then C.aku.bInDamageCooldown = true end
        saved.shieldHeld = true
    elseif saved.shieldHeld then
        saved.shieldHeld = nil
        if not M.config.get("invincible") then C.aku.bInDamageCooldown = false end
    end
end

---------------------------------------------------------------------------
-- Deaths. The live count is an unreflected int32 at ALavaGameState+0x5A8 (found by scanning: it follows
-- GetPlayerDeaths, and writing it changes GetPlayerDeaths; build 9629143). It is exposed through a UE4SS custom
-- property. The HUD shows its own copy in the "HudBlackboard" UI blackboard (key totalDeaths), refreshed by hand.
-- The save's per-level count is only written when the level ends (from this live value).
---------------------------------------------------------------------------
local DEATHS_PROP = "C4DeathCount"
local deathsPropOk = pcall(RegisterCustomProperty, {
    Name = DEATHS_PROP, Type = PropertyTypes.IntProperty,
    BelongsToClass = "/Script/Lava.LavaGameState", OffsetInternal = 0x5A8,
})

local function readDeaths()
    if not valid(C.gs) then return nil end
    local ok, d = pcall(function() return C.gs:GetPlayerDeaths() end)
    if ok and type(d) == "number" then return d end
    return nil
end

local uiLib
local function updateHudDeaths(n)
    uiLib = uiLib or StaticFindObject("/Script/Lava.Default__LavaUIFunctionLibrary")
    if not valid(uiLib) or not valid(C.pc) then return end
    pcall(function()
        local bb = uiLib:GetUIBlackboard(C.pc, FName("HudBlackboard"), 0)
        if valid(bb) then
            bb:UpdateData(FName("totalDeaths"), { _dataFloat = 0.0, _dataInt = n, _dataString = "", _dataObject = nil, _dataClass = nil })
        end
    end)
end

local function writeDeaths(n)
    if not deathsPropOk or not valid(C.gs) then return false end
    n = math.max(0, math.min(999, math.floor(n)))
    local ok = pcall(function() C.gs[DEATHS_PROP] = n end)
    if ok and readDeaths() == n then updateHudDeaths(n); return true end
    return false
end

local deathsFrozenAt = nil   -- count held while "Freeze death counter" is on
local deathsTarget = nil     -- pending one-shot "set deaths" (applied once in a level)
local function applyDeaths()
    if not valid(C.gs) then return end
    if deathsTarget then
        if writeDeaths(deathsTarget) then
            log("deaths set to " .. deathsTarget)
            if deathsFrozenAt then deathsFrozenAt = deathsTarget end
            deathsTarget = nil
        end
    end
    local cur = readDeaths()
    if not cur then return end
    if M.config.get("deaths_freeze") then
        if deathsFrozenAt == nil then deathsFrozenAt = cur end
        if cur ~= deathsFrozenAt then writeDeaths(deathsFrozenAt) end
    else
        deathsFrozenAt = nil
    end
end

---------------------------------------------------------------------------
-- Crate locator: L2 / Tab held (+2 s linger) -> every crate is drawn through walls.
-- How: each crate mesh slot temporarily gets a dynamic instance of the game's own "render on top" VFX material
-- (M_VFX_Very_Simple_ROT: translucent, depth test off; params Texture + Emissive) using that slot's crate texture,
-- so crates show as glowing crates through the level. Originals are restored on release. Hidden (broken /
-- inactive) crates stay invisible because hidden actors don't render at all. Verified on PC (crate buried in sand).
-- Cost: crates are collected as they spawn (no FindAllOf, which takes 40-85 ms), crate textures and x-ray
-- materials are prepared in the background once per level, and a press/release is spread over ticks (at most
-- XRAY_BATCH crates or TICK_BUDGET per tick, nearest crates first). The old version froze the game thread for
-- 70-110 ms every second while L2 was held in 5-2 Home Cookin' (639 crates) on the PC; far worse on the Ally.
---------------------------------------------------------------------------
local L2_KEYS = { "Gamepad_LeftTrigger", "Tab" }
M.locatorShown = false
local releasedTick = nil
-- comps: changed meshes (key = mesh address). mids: x-ray material per texture. tex: crate texture per original
-- material (20 materials cover 313 slots in 1-1, so the lookup runs once per material, not per slot).
-- seen: crate actors already handled while shown (actor address -> mesh key), so the 1 s refresh only touches
-- crates that streamed in. pending / restoreQ: work spread over ticks (a bounded batch per 100 ms tick) so a
-- press or release never stalls one frame; that was felt as a hitch on the Ally at 15 W.
local xray = { comps = {}, mids = {}, tex = {}, seen = {}, pending = {}, restoreQ = {}, warmQ = {}, rot = nil, fallbackTex = nil }
local XRAY_BATCH = 25          -- crates per tick, nearest first (~4 ms on the PC; 639 crates in 5-2 take ~2.5 s)
-- Every crate, collected as it spawns (BeginPlay hook in M.init), so the locator never has to search for them:
-- FindAllOf takes ~40 ms on the PC (it walks every object in the game) and StaticFindObject 2-6 ms, which is
-- what made holding L2 hitch. Key = actor address, value = { obj, name } (name re-checked before use).
local crateReg = {}
local kmlObj
M.locatorMs = 0                -- slowest locator tick in the last second (ms), reported in status.txt
local locatorMsMax, locatorMsTick = 0, 0

-- Lua references don't keep UObjects alive: after a garbage collection (e.g. crates respawning when Crash dies)
-- a cached pointer can be freed, or reused by a different object at the same address. Handing such a pointer to
-- SetMaterial crashed the game later, inside the engine's mesh render update (Ally, FStaticMeshSceneProxy).
-- So every cached object is re-checked against the full name it had when we stored it.
local function same(obj, name)
    if not valid(obj) then return false end
    local ok, n = pcall(function() return obj:GetFullName() end)
    return ok and n == name
end

-- The crate's own colour texture, so each crate type keeps its look: "Diffuse Map" on the slot's material
-- instance, else on its parents, else any similarly named texture parameter. The wooden crate is the last resort.
local function crateTexture(orig)
    local best, other
    local m = orig
    for _ = 1, 3 do
        if not valid(m) then break end
        pcall(function()
            m.TextureParameterValues:ForEach(function(_, e)
                local v = e:get()
                if not valid(v.ParameterValue) then return end
                local n = v.ParameterInfo.Name:ToString():lower()
                if n == "diffuse map" then best = best or v.ParameterValue
                elseif n:find("diffuse") or n:find("albedo") or n:find("base ?colou?r") then other = other or v.ParameterValue end
            end)
        end)
        if best then return best end
        local ok, p = pcall(function() return m.Parent end)
        if not ok then break end
        m = p
    end
    return other
end

local function xrayMaterialFor(orig)
    local okey = orig:GetAddress()
    local te = xray.tex[okey]
    if not (te and (te.tex == false or same(te.tex, te.name))) then
        local t = crateTexture(orig) or false
        te = { tex = t, name = t and t:GetFullName() }
        xray.tex[okey] = te
    end
    local tex = te.tex or xray.fallbackTex
    local key = tex and tex:GetAddress() or 0
    local cached = xray.mids[key]
    if cached and same(cached.obj, cached.name) then return cached.obj end
    if not valid(kmlObj) then kmlObj = StaticFindObject("/Script/Engine.Default__KismetMaterialLibrary") end
    local mid = kmlObj:CreateDynamicMaterialInstance(C.pc, xray.rot, FName("None"))
    if not valid(mid) then return nil end
    if tex then mid:SetTextureParameterValue(FName("Texture"), tex) end
    mid:SetScalarParameterValue(FName("Emissive"), 1.5)
    xray.mids[key] = { obj = mid, name = mid:GetFullName() }
    return mid
end

-- Is this slot material our x-ray one? Ours are dynamic instances of the ROT material; a material the game made
-- on top of ours (parent chain) counts too.
local function isOurs(mat)
    if not valid(xray.rot) then return false end
    local rotAddr = xray.rot:GetAddress()
    local m = mat
    for _ = 1, 3 do
        if not valid(m) then return false end
        if m:GetAddress() == rotAddr then return true end
        local ok, p = pcall(function() return m.Parent end)
        if not ok then return false end
        m = p
    end
    return false
end

-- Outline crates are switched on by a metal "!" crate. Until then the game draws them as see-through outlines;
-- the locator leaves those alone (it used to give them a generic wooden x-ray look, so they were hard to tell
-- apart). Once switched on they are x-rayed like any crate, with their real texture.
local function isUnswitchedOutline(c)
    local ok, r = pcall(function() return c.bIsOutlineCrate == true and c.bHasBeenMaterialized ~= true end)
    return ok and r
end

-- One crate. Marks it seen once handled (also crates of another world), except outline crates that aren't
-- switched on yet: those are looked at again on the next refresh, in case a "!" crate switches them on.
local function xrayApplyOne(aaddr, cur)
    local e = crateReg[aaddr]
    if not e or xray.seen[aaddr] ~= nil then return end
    if not same(e.obj, e.name) then crateReg[aaddr] = nil; return end   -- gone (or address reused)
    local c = e.obj
    if not inCurrentWorld(c, cur) then xray.seen[aaddr] = false; return end
    if isUnswitchedOutline(c) then return end
    local m = c.MeshComponent   -- ATfbCombatDestructible.MeshComponent (the crate's only mesh)
    if not valid(m) then return end
    local addr = m:GetAddress()
    local s = xray.comps[addr]
    if not (s and same(s.comp, s.name)) then
        s = { comp = m, name = m:GetFullName(), mats = {}, mid = {}, actor = aaddr }
        xray.comps[addr] = s
    end
    xray.seen[aaddr] = addr
    for i = 0, m:GetNumMaterials() - 1 do
        local mat = m:GetMaterial(i)
        if valid(mat) and mat:GetAddress() ~= s.mid[i] and not isOurs(mat) then
            s.mats[i] = { obj = mat, name = mat:GetFullName() }   -- the one to give back on release
            local mid = xrayMaterialFor(mat)
            if mid then m:SetMaterial(i, mid); s.mid[i] = mid:GetAddress() end
        end
    end
end

local function xrayRestoreOne(key)
    local s = xray.comps[key]
    if not s then return end
    xray.comps[key] = nil
    if s.actor then xray.seen[s.actor] = nil end
    -- Only the exact mesh we changed (a respawned crate can reuse a freed one's address), only originals
    -- that still exist, and only slots still showing our x-ray: if the game has changed a crate's look
    -- since, its own material stays (putting back the older one left crates looking wrong).
    if not same(s.comp, s.name) then return end
    for i, orig in pairs(s.mats) do
        if isOurs(s.comp:GetMaterial(i)) and same(orig.obj, orig.name) then s.comp:SetMaterial(i, orig.obj) end
    end
end

local function registerCrate(c)
    local e = { obj = c, name = c:GetFullName() }
    pcall(function() local p = c:K2_GetActorLocation(); e.x, e.y, e.z = p.X, p.Y, p.Z end)   -- for nearest-first
    crateReg[c:GetAddress()] = e
    xray.regDirty = true   -- new crate: the background prep has something to do
end

-- Queue every registered crate not handled yet (a plain Lua table walk; the per-crate work happens in xrayStep).
local function xrayQueueNew()
    if next(crateReg) == nil then
        -- Nothing registered (the mod was reloaded inside a level): one search, once.
        for _, c in ipairs(FindAllOf("LavaBaseCrate") or {}) do pcall(registerCrate, c) end
    end
    xray.pending = {}
    for a in pairs(crateReg) do
        if xray.seen[a] == nil then xray.pending[#xray.pending + 1] = a end
    end
    -- Nearest crates first (xrayStep takes from the end of the list), so the ones around Crash show at once.
    local ok, p = pcall(function() return C.pawn:K2_GetActorLocation() end)
    if ok and p and #xray.pending > XRAY_BATCH then
        local px, py, pz = p.X, p.Y, p.Z
        local d = {}
        for _, a in ipairs(xray.pending) do
            local e = crateReg[a]
            d[a] = e.x and ((e.x - px) ^ 2 + (e.y - py) ^ 2 + (e.z - pz) ^ 2) or math.huge
        end
        table.sort(xray.pending, function(a, b) return d[a] > d[b] end)
    end
end

-- The x-ray material and fallback texture (level assets). A cached pointer goes stale after a level change
-- (crashed in CreateDynamicMaterialInstance after reloading 1-1), so they are forgotten with the world
-- (M.forgetWorld) and re-checked by full name; otherwise kept, since each lookup costs a few ms.
-- oneLookup (background prep): at most one lookup per call, each tried once per world (a level without the
-- material must not search again every tick); returns false while a lookup was just done or nothing is found.
local function xrayAssets(oneLookup)
    if not same(xray.rot, xray.rotName) then
        if oneLookup and xray.triedRot then return false end
        xray.triedRot = true
        xray.rot = StaticFindObject("/VFX_Crash/Shared/Materials/M_VFX_Very_Simple_ROT.M_VFX_Very_Simple_ROT")
        xray.rotName = valid(xray.rot) and xray.rot:GetFullName() or nil
        if oneLookup then return false end
    end
    if not same(xray.fallbackTex, xray.fallbackName) and not xray.triedFallback then   -- once per world
        xray.triedFallback = true
        xray.fallbackTex = StaticFindObject("/GP_Crates/Textures/T_GP_Crate_Wood_Ver3_C.T_GP_Crate_Wood_Ver3_C")
        xray.fallbackName = valid(xray.fallbackTex) and xray.fallbackTex:GetFullName() or nil
        if oneLookup then return false end
    end
    return valid(xray.rot)
end

local TICK_BUDGET = 0.004   -- seconds of locator work per 100 ms tick, at most (always at least one crate)

-- Each tick: x-ray (or restore) the next batch of crates.
local function xrayStep()
    local t0 = os.clock()
    if #xray.pending > 0 then
        if not valid(xray.rot) then xray.pending = {}; return end
        local cur = currentWorldAddr()
        for _ = 1, XRAY_BATCH do
            local a = table.remove(xray.pending)
            if not a then break end
            pcall(xrayApplyOne, a, cur)
            if os.clock() - t0 > TICK_BUDGET then break end
        end
    elseif #xray.restoreQ > 0 then
        for _ = 1, XRAY_BATCH do
            local key = table.remove(xray.restoreQ)
            if not key then break end
            pcall(xrayRestoreOne, key)
            if os.clock() - t0 > TICK_BUDGET then break end
        end
    end
end

-- Prepare in the background: with the locator on, in a level, and L2 not held, look up each crate type's
-- texture and make its x-ray material a few crates per tick, so a press only has to swap materials.
local function xrayWarm()
    if M.locatorShown or #xray.pending > 0 or #xray.restoreQ > 0 then return end
    if not (M.config.get("crate_locator") and valid(C.pc) and valid(C.pawn)) then return end
    if #xray.warmQ == 0 then
        if not xray.regDirty then return end
        xray.regDirty = false
        for a, e in pairs(crateReg) do if not e.warm then xray.warmQ[#xray.warmQ + 1] = a end end
        if #xray.warmQ == 0 then return end
    end
    if not xrayAssets(true) then return end   -- one lookup per tick; the queue waits
    local t0, cur = os.clock(), currentWorldAddr()
    for _ = 1, 10 do
        local a = table.remove(xray.warmQ)
        if not a then break end
        local e = crateReg[a]
        if e then
            e.warm = true
            pcall(function()
                if not same(e.obj, e.name) then crateReg[a] = nil; return end   -- gone: drop it
                if not inCurrentWorld(e.obj, cur) then return end
                local m = e.obj.MeshComponent
                if not valid(m) then return end
                for i = 0, m:GetNumMaterials() - 1 do
                    local mat = m:GetMaterial(i)
                    if valid(mat) and not isOurs(mat) then xrayMaterialFor(mat) end
                end
            end)
        end
        if os.clock() - t0 > TICK_BUDGET / 2 then break end
    end
end

-- Level changed: the old crates and materials belong to a dead world. Forget them without touching them.
function M.forgetWorld()
    xray.comps, xray.mids, xray.tex, xray.seen, xray.pending, xray.restoreQ = {}, {}, {}, {}, {}, {}
    xray.warmQ, xray.regDirty, xray.triedRot, xray.triedFallback = {}, true, false, false
    xray.rot, xray.fallbackTex = nil, nil
    M.locatorShown, releasedTick = false, nil
    deathsFrozenAt = nil   -- freeze holds the new level's own count, not the old level's
    for k in pairs(crates) do crates[k] = nil end
    for k in pairs(original) do original[k] = nil end
    speedApplied = nil
end

function M.showCrates(on)
    if on then
        xray.restoreQ = {}   -- pressed again mid-release: crates not restored yet just stay x-rayed (still seen)
        if not xrayAssets() then log("crate locator: x-ray material not loaded"); xray.pending = {}; return end
        xrayQueueNew()
    else
        xray.pending = {}
        xray.restoreQ = {}
        for key in pairs(xray.comps) do xray.restoreQ[#xray.restoreQ + 1] = key end
    end
end

local function hudButtonDown(pc)
    for _, k in ipairs(L2_KEYS) do
        local ok, down = pcall(function() return pc:IsInputKeyDown({ KeyName = FName(k) }) end)
        if ok and down then return true end
    end
    return false
end

local function updateLocator(tick)
    local want = false
    if M.config.get("crate_locator") and valid(C.pc) and valid(C.pawn) then
        if hudButtonDown(C.pc) then
            releasedTick = nil
            want = true
        elseif M.locatorShown then
            releasedTick = releasedTick or tick
            want = (tick - releasedTick) < 20
        end
    end
    if want ~= M.locatorShown then
        M.locatorShown = want
        if not want then releasedTick = nil end
        pcall(M.showCrates, want)
    elseif want and tick % 10 == 0 and #xray.pending == 0 then
        pcall(xrayQueueNew)   -- crates streamed in while the button is held (only new ones get any work)
    end
    pcall(xrayStep)
    pcall(xrayWarm)
end

local function timedLocator(tick)
    local t = os.clock()
    pcall(updateLocator, tick)
    locatorMsMax = math.max(locatorMsMax, (os.clock() - t) * 1000)
    if tick - locatorMsTick >= 10 then M.locatorMs, locatorMsMax, locatorMsTick = locatorMsMax, 0, tick end
end

---------------------------------------------------------------------------
-- Movement: game speed, moon jump, run speed.
-- Movement fields are scaled from the game's own value. If the game rewrites a field (double jump settings, mode
-- changes, respawn) the new value becomes the base and is scaled again, so we never compound or fight the game.
---------------------------------------------------------------------------
local function scaleField(obj, key, field, factor)
    saved.scale = saved.scale or {}
    local cur = obj[field]
    if type(cur) ~= "number" then return end
    local s = saved.scale[key]
    if s and math.abs(cur - s.applied) < 0.01 then
        local want = s.base * factor
        if math.abs(want - cur) > 0.01 then obj[field] = want; s.applied = want end
        if factor == 1 then saved.scale[key] = nil end
        return
    end
    if factor == 1 then saved.scale[key] = nil; return end
    local want = cur * factor
    obj[field] = want
    saved.scale[key] = { base = cur, applied = want }
end

local function pct(key)
    local v = M.config.get(key)
    if type(v) ~= "number" then return 1 end
    return math.max(0.1, math.min(3.0, v / 100))
end

local function applyMovement()
    local mc = C.pawn.CharacterMovement
    if not valid(mc) then return end
    local jump = math.sqrt(pct("jump_boost"))   -- height grows with velocity squared
    local run = pct("run_speed")
    scaleField(mc, "jz", "JumpZVelocity", jump)
    scaleField(mc, "walk", "MaxWalkSpeed", run)
    scaleField(mc, "accel", "MaxAcceleration", run)
    scaleField(mc, "airmax", "MaxJumpSpeed", run)
    pcall(function()
        mc.ExtraJumpSettings:ForEach(function(i, e)
            local js = e:get()
            scaleField(js, "ejz" .. i, "JumpZVelocity", jump)
            scaleField(js, "ejmax" .. i, "MaxJumpSpeed", run)
        end)
    end)
end

-- Global time dilation. The game may use it for its own effects: only (re)apply ours when the world is at
-- normal speed (fresh level / after a game effect ended) or when the setting changes.
local function applyGameSpeed()
    local gst = StaticFindObject("/Script/Engine.Default__GameplayStatics")
    if not valid(gst) or not valid(C.pc) then return end
    local want = pct("game_speed")
    if want == 1 and not speedApplied then return end   -- off: don't touch the world at all
    local cur = gst:GetGlobalTimeDilation(C.pc)
    if type(cur) ~= "number" then return end
    if want == 1 then
        if speedApplied and math.abs(cur - speedApplied) < 0.001 then gst:SetGlobalTimeDilation(C.pc, 1.0) end
        speedApplied = nil
        return
    end
    if speedApplied ~= want or math.abs(cur - 1.0) < 0.001 then
        if math.abs(cur - want) > 0.001 then gst:SetGlobalTimeDilation(C.pc, want) end
        speedApplied = want
    end
end

---------------------------------------------------------------------------
-- Pause while the trainer is in front: Steam Input sends the controller to every window, so without this the
-- game also reacts to trainer navigation. Only in a level, and only undoes a pause we made ourselves.
---------------------------------------------------------------------------
local pausedByUs = false
local function applyTrainerPause()
    local gst = StaticFindObject("/Script/Engine.Default__GameplayStatics")
    if not valid(gst) or not valid(C.pc) then return end
    local want = M.config.get("trainer_focus") and M.config.get("pause_in_trainer") and valid(C.pawn)
    if want and not pausedByUs then
        if not gst:IsGamePaused(C.pc) then
            gst:SetGamePaused(C.pc, true)
            pausedByUs = true
        end
    elseif not want and pausedByUs then
        gst:SetGamePaused(C.pc, false)
        pausedByUs = false
    end
end

---------------------------------------------------------------------------
-- Commands from the trainer (one-shot).
---------------------------------------------------------------------------
M.commands = {
    mask = function(arg) ExecuteInGameThread(function() pcall(setMask, tonumber(arg) or 0) end) end,
    deaths = function(arg)
        local n = tonumber(arg)
        if n then ExecuteInGameThread(function() deathsTarget = n end) end
    end,
    ttclock = function(arg)
        local t = tonumber(arg)
        if t then ExecuteInGameThread(function() local ok, e = pcall(setClock, t); if not ok then log("ttclock: " .. tostring(e)) end end) end
    end,
    setrecord = function(arg) setRecord(arg or "") end,
    break_crates = function()
        ExecuteInGameThread(function()
            local ok, e = pcall(breakAllCrates)
            if not ok then log("break crates: " .. tostring(e)) end
        end)
    end,
    finish_level = function()
        ExecuteInGameThread(function()
            local ok, e = pcall(finishLevel)
            if not ok then log("finish level: " .. tostring(e)); M.lastFinish = "failed" end
        end)
    end,
    ping = function() log("ping from trainer") end,
    show_crates = function(arg)   -- dev: force the locator view on/off without holding the button
        ExecuteInGameThread(function() pcall(M.showCrates, arg == "1") end)
    end,
}

---------------------------------------------------------------------------
-- Per-tick work (game thread) and status for the trainer.
---------------------------------------------------------------------------
M.status = {}

function M.tick(tick)
    refreshRefs()
    local pawn = valid(C.pawn) and C.pawn or nil
    if pawn then
        local ok, err = pcall(applyJumps)
        if not ok then log("jumps: " .. tostring(err)) end
        ok, err = pcall(applyInvincible)
        if not ok then log("invincible: " .. tostring(err)) end
        ok, err = pcall(applyMask)
        if not ok then log("mask: " .. tostring(err)) end
        ok, err = pcall(applyShield)
        if not ok then log("shield: " .. tostring(err)) end
        ok, err = pcall(applyMovement)
        if not ok then log("movement: " .. tostring(err)) end
        ok, err = pcall(applyGameSpeed)
        if not ok then log("game speed: " .. tostring(err)) end
        ok, err = pcall(applyDeaths)
        if not ok then log("deaths: " .. tostring(err)) end
    end
    if not pawn then cortex.is, cortex.addr = false, nil end
    pcall(timedLocator, tick)
    do
        local ok, err = pcall(applyTrainerPause)
        if not ok then log("trainer pause: " .. tostring(err)) end
    end

    local s = {}
    if pawn then
        local ok, err = pcall(updateTimeTrial, tick, s)
        if not ok then log("time trial: " .. tostring(err)) end
        pcall(applyPendingRecords)
    end
    if tick % 20 == 0 then
        local ok, err = pcall(guardRecords)
        if not ok then log("record guard: " .. tostring(err)) end
    end
    s.in_level = pawn and 1 or 0
    if pawn then
        s.level = C.level or "?"
        if C.levelRow then s.level_row = C.levelRow end
        -- N.Verted (internally "Bizarro"/BZ) levels run extra object rules, e.g. ObjectRules_BizarroTracker.
        -- Checked when the GameState changes and every 40 ticks (the rules list can fill in after the pawn spawns).
        if valid(C.gs) and (C.nvGs ~= C.gs:GetAddress() or tick % 40 == 0) then
            C.nvGs = C.gs:GetAddress()
            local bz = false
            pcall(function()
                C.gs.ActiveObjectRules:ForEach(function(i, e)
                    if e:get():GetClass():GetFName():ToString() == "ObjectRules_BizarroTracker" then bz = true end
                end)
            end)
            C.nverted = bz
        end
        s.nverted = C.nverted and 1 or 0
        s.deaths = readDeaths() or "?"
        s.mask = valid(C.aku) and C.aku.CurrentMaskLevel or "?"
        s.jump_count = pawn.JumpCurrentCount
        s.jump_max = pawn.JumpMaxCount
        local scored, total = crateCounts()
        if scored then s.crates_broken = scored; s.crates_total = total end
        local wg, wt = wumpaCounts()
        if wg then s.wumpa = wg; s.wumpa_total = wt end
        if M.lastBreak then s.last_break = M.lastBreak end
        if M.lastFinish then s.last_finish = M.lastFinish end
        pcall(function()
            local mc = pawn.CharacterMovement
            if not valid(mc) then return end
            s.jump_z = string.format("%.1f", mc.JumpZVelocity)
            s.walk_speed = string.format("%.1f", mc.MaxWalkSpeed)
        end)
    end
    s.locator_shown = M.locatorShown and 1 or 0
    s.locator_ms = string.format("%.1f", M.locatorMs)
    -- Diagnostics: one frame's time per tick (world delta, so game speed changes it), averaged over ~1 s.
    if pawn and valid(C.pc) then pcall(function()
        statics = statics or StaticFindObject("/Script/Engine.Default__GameplayStatics")
        local dt = statics:GetWorldDeltaSeconds(C.pc) / math.max(0.01, statics:GetGlobalTimeDilation(C.pc))
        M.frames = M.frames or {}
        M.frames[#M.frames + 1] = dt * 1000
        if #M.frames > 10 then table.remove(M.frames, 1) end
        local sum, mx = 0, 0
        for _, v in ipairs(M.frames) do sum = sum + v; mx = math.max(mx, v) end
        s.frame_ms = string.format("%.1f", sum / #M.frames)
        s.frame_ms_max = string.format("%.1f", mx)
    end) end
    s.locator_queue = #xray.pending + #xray.restoreQ
    local nc = 0
    for _ in pairs(xray.comps) do nc = nc + 1 end
    s.locator_crates = nc
    s.trainer_alive = M.config.trainerAlive and 1 or 0
    s.paused_by_trainer = pausedByUs and 1 or 0
    -- What this mod build can actually do (the trainer greys out the rest as "coming soon").
    for k, v in pairs(M.caps) do s["cap_" .. k] = v and 1 or 0 end
    s.time_crates = 0
    for k, c in pairs(crates) do
        if valid(c) then s.time_crates = s.time_crates + 1 else crates[k] = nil; original[k] = nil end
    end
    M.status = s
end

function M.onConfigChanged(keys)
    for _, k in ipairs(keys) do
        if k:match("^crate%d_bonus$") then M.applyAllCrateBonuses(); break end
    end
end

function M.unload() gen = gen + 1 end

function M.init()
    local myGen = gen
    timeCrateCls = StaticFindObject("/Script/Lava.LavaTimeCrate")
    baseCrateCls = baseCrateCls or StaticFindObject("/Script/Lava.LavaBaseCrate")
    pcall(RegisterBeginPlayPostHook, function(ctx)
        if myGen ~= gen then return end
        local a = ctx:get()
        if not valid(a) then return end
        if baseCrateCls and a:IsA(baseCrateCls) then pcall(registerCrate, a) end
        if timeCrateCls and a:IsA(timeCrateCls) then pcall(M.applyCrateBonus, a) end
    end)
end

return M
