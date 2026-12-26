-- Loads the DcsQvCull native module (quad-view culling optimisation).
-- Install to: Saved Games\DCS\Scripts\Hooks\DcsQvCull.lua
local dll = lfs.writedir() .. [[Scripts\DcsQvCull\DcsQvCull.dll]]
local ok, err = pcall(function()
  -- By its exact path (R63): package.cpath is split on ';', which a Saved Games path may contain.
  local open, lerr = package.loadlib(dll, 'luaopen_DcsQvCull')
  if not open then error(lerr, 0) end
  open()
end)
if ok then
  log.write('DcsQvCull', log.INFO, 'native module loaded')
else
  log.write('DcsQvCull', log.ERROR, 'failed to load native module: ' .. tostring(err))
end

-- Exit and mission callbacks (loader.cpp). Each is optional: an older loader
-- lacks the export and package.loadlib returns nil.
local function native(name)
  local okL, f = pcall(package.loadlib, dll, name)
  if okL and type(f) == 'function' then return f end
  return nil
end
-- A file at this path? lfs.attributes, else io.open: DCS's io.open takes the UTF-8 path to UTF-16 (proven offline on its
-- lua.dll), so a Saved Games path with letters outside ASCII is found either way (blind-spot audit C2).
local function isFile(p)
  if type(lfs.attributes) == 'function' then
    local okA, mode = pcall(lfs.attributes, p, 'mode')
    if okA and mode == 'file' then return true end
  end
  if io and type(io.open) == 'function' then
    local okO, h = pcall(io.open, p, 'rb')
    if okO and h then
      pcall(function() h:close() end)
      return true
    end
  end
  return false
end
local cpuOptTick
local cpuOptDll = lfs.writedir() .. [[Scripts\DcsQvCull\cpu-opt\dcs_cpu_opt.dll]]
if isFile(cpuOptDll) then  -- its own DLL: also when the module above did not load
  local standalone = lfs.writedir() .. [[Scripts\Hooks\DcsCpuOpt.lua]]
  if isFile(standalone) then
    log.write('DcsQvCull', log.WARNING, 'Experimental CPU optimizations skipped because the standalone DCS CPU Opt hook is installed.')
  else
    local cpuOk, cpuErr = pcall(function()
      local open, loadError = package.loadlib(cpuOptDll, 'luaopen_dcs_cpu_opt')
      if not open then error(loadError, 0) end
      open()
      cpuOptTick = package.loadlib(cpuOptDll, 'DcsCpuOpt_Tick')
    end)
    if not cpuOk then
      log.write('DcsQvCull', log.ERROR, 'Failed to load experimental CPU optimizations: ' .. tostring(cpuErr))
    end
  end
end

if ok then
  -- DCS exit: this userdata is created after the module was loaded, so Lua
  -- finalizes it first when DCS closes this state, before the loadlib
  -- finalizer that frees the module. The payload's threads stop touching DCS
  -- there, while DCS's objects still exist.
  local shutdown = native('DcsQvCull_Shutdown')
  if shutdown and type(newproxy) == 'function' then
    local guard = newproxy(true)
    getmetatable(guard).__gc = function() pcall(shutdown) end
    DcsQvCullExitGuard = guard  -- global: lives until the state closes
  end
  -- Mission end / next mission: recorder jobs in flight are dropped before
  -- DCS frees the mission's objects.
  local simStop = native('DcsQvCull_SimulationStop')
  local loadBegin = native('DcsQvCull_MissionLoadBegin')
  local slotChange = native('DcsQvCull_SlotChange')
  -- R51 VrFx GVision: the ownship's G (Export LoGetAccelerationUnits, body axes, y = normal load) every
  -- simulation frame; the payload ignores it unless [VrFx] GVision=1. Nil in MP when the server forbids it.
  local gload = native('DcsQvCull_GLoad')
  -- R90: false while the payload does not use the samples ([VrFx] GVision off); nil from an older loader.
  local gloadWanted = native('DcsQvCull_GLoadWanted')
  -- Cockpit space (docs/COCKPIT_SPACE.md 8.3): the player's unit type, the canopy and the camera check for the
  -- payload's 3D audio. Nothing is asked of DCS while it says it does not want them (3D audio or the space off).
  local audioWanted = native('DcsQvCull_AudioWanted')
  local audioAircraft = native('DcsQvCull_AudioAircraft')
  local audioState = native('DcsQvCull_AudioState')
  if not (audioWanted and audioAircraft and audioState) then audioWanted = nil end
  local function clock(t)
    return (os and type(os.clock) == 'function') and os.clock() or t or 0
  end
  -- R58: is the camera the cockpit's? The camera more than 15 m from the ownship's origin is an external one
  -- (F2 / F6 / F10, a replay camera). Unknown (an export forbidden or missing) counts as the cockpit (known false).
  -- Re-checked every 0.2 s (wall clock: a paused mission still switches views).
  local cockpit, cockpitKnown, checkedAt = true, false, -1
  local function inCockpit(t)
    local now = clock(t)
    if checkedAt >= 0 and now >= checkedAt and now - checkedAt < 0.2 then return cockpit, cockpitKnown end
    checkedAt = now
    cockpit, cockpitKnown = true, false
    if not Export or type(Export.LoGetCameraPosition) ~= 'function' or type(Export.LoGetSelfData) ~= 'function' then
      return cockpit, cockpitKnown
    end
    local okC, c = pcall(Export.LoGetCameraPosition)
    local okS, s = pcall(Export.LoGetSelfData)
    if okC and okS and type(c) == 'table' and type(c.p) == 'table' and type(s) == 'table' and
        type(s.Position) == 'table' then
      local dx = (c.p.x or 0) - (s.Position.x or 0)
      local dy = (c.p.y or 0) - (s.Position.y or 0)
      local dz = (c.p.z or 0) - (s.Position.z or 0)
      local d2 = dx * dx + dy * dy + dz * dz
      if d2 == d2 then cockpit, cockpitKnown = d2 < 15 * 15, true end
    end
    return cockpit, cockpitKnown
  end
  local audioTick = nil
  if audioWanted then
    local function unitType()
      if DCS and type(DCS.getPlayerUnitType) == 'function' then
        local okT, t = pcall(DCS.getPlayerUnitType)
        if okT and type(t) == 'string' and t ~= '' then return t end
      end
      if Export and type(Export.LoGetSelfData) == 'function' then
        local okS, s = pcall(Export.LoGetSelfData)
        if okS and type(s) == 'table' and type(s.Name) == 'string' then return s.Name end
      end
      return ''
    end
    -- 0 closed .. 1 open: LoGetMechInfo().canopy.value, else draw argument 38, else unknown (-1). Nil in MP when the
    -- server forbids ownship exports.
    local function canopy()
      if Export and type(Export.LoGetMechInfo) == 'function' then
        local okM, m = pcall(Export.LoGetMechInfo)
        if okM and type(m) == 'table' and type(m.canopy) == 'table' and type(m.canopy.value) == 'number' then
          return m.canopy.value, 1
        end
      end
      if Export and type(Export.LoGetAircraftDrawArgumentValue) == 'function' then
        local okA, a = pcall(Export.LoGetAircraftDrawArgumentValue, 38)
        if okA and type(a) == 'number' and a == a then return a, 2 end
      end
      return -1, 0
    end
    -- The type when it changed (checked every 2 s, sent again every 10 s: a reloaded payload hears it too), the
    -- canopy and the camera every 0.2 s.
    local lastType, typeAt, sentAt, stateAt = nil, -1, -1, -1
    local wasWanted = false
    audioTick = function(force)
      if audioWanted() ~= true then
        wasWanted = false
        return
      end
      -- The space just switched on: the type, canopy and camera at once (the module holds the space out until then).
      if not wasWanted then
        wasWanted = true
        force = true
      end
      local now = clock()
      if force or typeAt < 0 or now < typeAt or now - typeAt >= 2 then
        typeAt = now
        local t = unitType()
        if force or t ~= lastType or sentAt < 0 or now < sentAt or now - sentAt >= 10 then
          lastType, sentAt = t, now
          pcall(audioAircraft, t)
        end
      end
      if force or stateAt < 0 or now < stateAt or now - stateAt >= 0.2 then
        stateAt = now
        local c, src = canopy()
        local inside, known = inCockpit(now)
        pcall(audioState, c, src, known and (inside and 1 or 0) or -1)
      end
    end
  end
  -- Depth boost's low-altitude gate (altitude_export.h): the ownship's height above the ground, every 0.2 s, only while
  -- the payload asks for it ([Perception] AltitudeExport). Nil in MP when the server forbids ownship exports.
  local agl = native('DcsQvCull_Agl')
  local aglWanted = native('DcsQvCull_AglWanted')
  local aglTick = nil
  if agl and aglWanted and Export and type(Export.LoGetAltitudeAboveGroundLevel) == 'function' then
    local aglAt = -1
    aglTick = function()
      local now = clock()
      if aglAt >= 0 and now >= aglAt and now - aglAt < 0.2 then return end
      aglAt = now
      if aglWanted() ~= true then return end
      local okH, h = pcall(Export.LoGetAltitudeAboveGroundLevel)
      if okH and type(h) == 'number' and h == h then pcall(agl, h) end
    end
  end
  if (simStop or loadBegin or slotChange or gload or audioTick or cpuOptTick or aglTick) and DCS and type(DCS.setUserCallbacks) == 'function' then
    local cb = {}
    if simStop then cb.onSimulationStop = function() pcall(simStop) end end
    if loadBegin then cb.onMissionLoadBegin = function() pcall(loadBegin) end end
    if audioTick then cb.onSimulationStart = function() pcall(audioTick, true) end end
    local gframe = nil
    if gload and Export and type(Export.LoGetAccelerationUnits) == 'function' then
      gframe = function()
        -- R90: nothing to do, and nothing allocated, while the payload does not use the G samples.
        if gloadWanted and gloadWanted() == false then return end
        local okA, a = pcall(Export.LoGetAccelerationUnits)
        if okA and type(a) == 'table' and a.y then
          local t = DCS.getModelTime and DCS.getModelTime() or 0
          -- R58: an external camera draws no G field (a negative model time tells the payload; it still moves, so a pause is seen there too).
          local okV, inside = pcall(inCockpit, t)
          pcall(gload, a.x or 0, a.y, a.z or 0, (inside or not okV) and t or -1 - t)
        end
      end
    end
    if gframe and audioTick then
      cb.onSimulationFrame = function() gframe() audioTick(false) end
    elseif gframe then
      cb.onSimulationFrame = gframe
    elseif audioTick then
      cb.onSimulationFrame = function() audioTick(false) end
    end
    if slotChange or audioTick then
      -- Only our own slot changes (multiplayer reports every player's).
      cb.onPlayerChangeSlot = function(id)
        local okId, me = pcall(function() return net.get_my_player_id() end)
        if not okId or me == nil or id == me then
          if slotChange then pcall(slotChange) end
          if audioTick then pcall(audioTick, true) end
        end
      end
    end
    -- Head angle (a fixed focus that moves with the head): both DCS commands that center the VR view also center the
    -- focus. DCS's input is read only while the layer says head angle is on (asked every 0.2 s, so it can be switched
    -- on in flight). A failure ends this part only, with one log line; the other callbacks go on.
    local recenter = os.getenv('DCSVR_HEAD_FOCUS') == '1' and native('DcsQvCull_Recenter')
    local recenterWanted = recenter and native('DcsQvCull_RecenterWanted')
    if recenterWanted then
      local start, frame = cb.onSimulationStart, cb.onSimulationFrame
      local input, centers, held, wanted, wantedAt, failed = nil, nil, false, false, -1, false
      local function fail(why)
        input, failed = nil, true
        log.write('DcsQvCull', log.WARNING, 'Head angle does not follow DCS view centering: ' .. tostring(why))
      end
      local function find()
        local module = require('Input')
        local actions = module.getEnvTable().Actions
        local set, any = {}, false
        for _, name in ipairs({'iCommandViewCenter', 'iHeadTrackerPosReset'}) do
          if actions[name] ~= nil then set[actions[name]], any = true, true end
        end
        if not any then error('DCS has no such command', 0) end
        if type(module.getInputActions) ~= 'function' then error('no input list', 0) end
        input, centers = module, set
      end
      local function poll()
        local now = clock()
        if wantedAt < 0 or now < wantedAt or now - wantedAt >= 0.2 then
          wantedAt, wanted = now, recenterWanted() == true
        end
        if not wanted then held = false return end
        -- The command repeats while held. Leave the queue for DCS to process.
        local down = false
        for _, event in ipairs(input.getInputActions()) do
          if event.action ~= nil and centers[event.action] then down = true break end
        end
        if down and not held then recenter() end
        held = down
      end
      cb.onSimulationStart = function()
        if start then start() end
        held, wantedAt = false, -1
        if input or failed then return end
        local okI, err = pcall(find)
        if not okI then fail(err) end
      end
      cb.onSimulationFrame = function()
        if frame then frame() end
        if not input then return end
        local okP, err = pcall(poll)
        if not okP then fail(err) end
      end
    end
    if aglTick then
      local before = cb.onSimulationFrame
      cb.onSimulationFrame = function()
        if before then before() end
        aglTick()
      end
    end
    if cpuOptTick then
      local frame = cb.onSimulationFrame
      local lastTick
      cb.onSimulationFrame = function()
        if frame then frame() end
        local now = clock()
        if not lastTick or now < lastTick or now - lastTick >= 1 then
          lastTick = now
          pcall(cpuOptTick)
        end
      end
    end
    pcall(DCS.setUserCallbacks, cb)
  end
end

-- The CPU optimizations' tick when the module did not load (with it, the callbacks above carry the tick).
if not ok and cpuOptTick and DCS and type(DCS.setUserCallbacks) == 'function' then
  local clock, lastTick = os.clock, nil
  pcall(DCS.setUserCallbacks, {onSimulationFrame = function()
    local now = clock()
    if not lastTick or now < lastTick or now - lastTick >= 1 then
      lastTick = now
      pcall(cpuOptTick)
    end
  end})
end

-- Unload menu hangar in flight (docs/INTERFACE.md): DCS keeps the VR main menu's hangar and its aircraft loaded during a
-- mission. With the option on, DCS Control puts an empty scene next to the module, and the module gives it to DCS when
-- a mission begins to load (before DCS's own clean-up there) and the menu's own scene again when it ends (src/menu_scene.h: DCS's own function for a change
-- of the menu theme, which this Lua state does not have). No DCS file changes; the module's log says what was done.
local function menuHangar()
  if not isFile(lfs.writedir() .. [[Scripts\DcsQvCull\empty-menu-scene.lua]]) then return end
  local okE, monitor = pcall(function() return os.getenv('DCSC_MONITOR_START') end)
  if okE and monitor == '1' then return end  -- Launch in 2D: DCS shows no VR menu
  local function say(level, msg) log.write('DcsQvCull', level, 'menu hangar: ' .. msg) end
  local out, back = native('DcsQvCull_MenuSceneOut'), native('DcsQvCull_MenuSceneBack')
  if not ok or not out or not back then say(log.WARNING, 'kept: the native module does not have it') return end
  local away = false
  local cb = {}
  function cb.onMissionLoadBegin()
    if away then return end
    local okS, done = pcall(out)
    away = okS and done == true
    if away then say(log.INFO, 'unloaded for the mission') else say(log.WARNING, 'kept (DcsQvCull.log says why)') end
  end
  cb.onSimulationStart = cb.onMissionLoadBegin  -- a mission that did not announce its loading
  function cb.onSimulationStop()
    if not away then return end
    away = false
    local okS, done = pcall(back)
    if okS and done then say(log.INFO, 'loaded again') else say(log.ERROR, 'not loaded again (DcsQvCull.log says why)') end
  end
  cb.onNetDisconnect = cb.onSimulationStop  -- a server left before its mission started
  local okC, err = pcall(DCS.setUserCallbacks, cb)
  if okC then say(log.INFO, 'ready') else say(log.ERROR, 'kept: no simulation callbacks: ' .. tostring(err)) end
end
if DCS and type(DCS.setUserCallbacks) == 'function' and log and type(log.write) == 'function' then
  pcall(menuHangar)
end

-- Test rig only: start a single-player mission past its briefing without a click, in DCS's own GUI state (the FLY
-- button's function), so no window focus or mouse is involved. Off unless DCS was started with the environment
-- variable DCSC_RIG_AUTOSTART naming a file that exists (tools/rig/run-scenario.ps1 sets it on the DCS it starts);
-- deleting that file disarms it. Each mission load presses FLY once the briefing is shown, checks that the
-- simulation runs, and tries again (at most 3 times); a mission with no briefing that stays paused is started with the
-- same calls. Every step is logged as "DcsQvCull rig autostart:" in dcs.log. Under the same gate, DCSC_RIG_EXT may
-- name a rig extension script (below).
local function rigAutostart()
  local okE, flag = pcall(function() return os.getenv('DCSC_RIG_AUTOSTART') end)
  if not okE or type(flag) ~= 'string' or flag == '' then return end
  local function armed()
    local f = io.open(flag, 'r')
    if f then f:close() return true end
    return false
  end
  if not armed() then return end
  local function say(msg) log.write('DcsQvCull', log.INFO, 'rig autostart: ' .. msg) end
  local function now()
    local okT, t = pcall(DCS.getRealTime)
    if okT and type(t) == 'number' then return t end
    return os.clock()
  end
  local function paused() local okP, p = pcall(DCS.getPause) return okP and p == true end
  local function modelTime() local okM, m = pcall(DCS.getModelTime) if okM and type(m) == 'number' then return m end return nil end
  local function briefing()
    local b = package.loaded['BriefingDialog']
    if type(b) ~= 'table' then  -- (2.9.31 live, 2026-11-22: not found there; GameGUI holds it from require)
      local okR, r = pcall(require, 'BriefingDialog')
      b = okR and r or nil
    end
    if type(b) ~= 'table' then return nil end
    return b
  end
  local function visible(b)
    local okV, v = pcall(b.getVisible)
    return okV and v == true
  end
  local st = {phase = 0, t = 0, tries = 0, waitSince = 0}
  local cb = {}
  function cb.onMissionLoadEnd()
    if not armed() then st.phase = 0 return end
    local mp, track = false, false
    pcall(function() mp = DCS.isMultiplayer() == true end)
    pcall(function() track = DCS.isTrackPlaying() == true end)
    if mp or track then say('not single-player (multiplayer ' .. tostring(mp) .. ', track ' .. tostring(track) .. '): off') st.phase = 0 return end
    st.phase, st.tries, st.waitSince, st.t = 1, 0, now(), now()
    say('armed, waiting for the briefing')
  end
  function cb.onSimulationStop() st.phase = 0 end
  function cb.onSimulationFrame()
    if st.phase == 0 then return end
    local t = now()
    if st.phase == 1 then  -- wait for the briefing (GameGUI shows it at the simulation start), then let it draw a frame
      local b = briefing()
      if b and visible(b) then
        if t - st.t >= 1 then
          st.tries = st.tries + 1
          local okF, err = pcall(b.Fly_onChange)
          say(string.format('FLY pressed (try %d): %s %s', st.tries, tostring(okF), tostring(err)))
          st.phase, st.t, st.m0 = 2, t, modelTime()
        end
      else
        st.t = t
        if t - st.waitSince > 10 then
          if paused() then  -- no briefing came: the FLY button's calls by hand
            st.tries = st.tries + 1
            local okS, err = pcall(function()
              if b and type(b.hide) == 'function' then b.hide() end
              DCS.spawnPlayer()
              DCS.setPause(false)
            end)
            say(string.format('no briefing after 10 s, paused: spawn and unpause (try %d): %s %s', st.tries,
                              tostring(okS), tostring(err)))
            st.phase, st.t, st.m0 = 2, t, modelTime()
          else
            say('no briefing after 10 s and not paused: nothing to do')
            st.phase = 0
          end
        end
      end
    elseif st.phase == 2 and t - st.t >= 3 then  -- the check: model time runs, briefing gone
      local b = briefing()
      local m = modelTime()
      local runs = st.m0 and m and m - st.m0 > 1
      if not paused() and runs and not (b and visible(b)) then
        local unit = nil
        pcall(function() unit = DCS.getPlayerUnit() end)
        say(string.format('flying (model time %.1f s, +%.1f s in %.1f s real; player unit %s)', m, m - st.m0, t - st.t,
                          tostring(unit)))
        st.phase = 0
      elseif st.tries >= 3 then
        say('still paused after 3 tries: giving up')
        st.phase = 0
      else
        st.phase, st.t, st.waitSince = 1, t, t
      end
    end
  end
  -- Test rig only: a rig extension (a validation flight's own Lua, e.g. a camera program in the external view), named
  -- by the environment variable DCSC_RIG_EXT and loaded only here, so only under the autostart's gate above. The file
  -- is run with this hook's environment and gets one argument, {say = log a "rig ext:" line, flag = the flag's path,
  -- armed = whether the flag still exists}; it returns a table of callbacks, each called after the autostart's own of
  -- that name, in pcall (the first error of each is logged, the others counted).
  local okX, ext = pcall(function() return os.getenv('DCSC_RIG_EXT') end)
  if okX and type(ext) == 'string' and ext ~= '' then
    local xcb, why = nil, nil
    local chunk, lerr = loadfile(ext)
    if chunk then
      if type(setfenv) == 'function' and type(getfenv) == 'function' then pcall(setfenv, chunk, getfenv(1)) end
      local api = {flag = flag, armed = armed,
                   say = function(m) log.write('DcsQvCull', log.INFO, 'rig ext: ' .. tostring(m)) end}
      local okR, r = pcall(chunk, api)
      if okR and type(r) == 'table' then xcb = r else why = okR and 'it returned no callback table' or tostring(r) end
    else
      why = tostring(lerr)
    end
    if xcb then
      local names = {}
      for name, f in pairs(xcb) do
        if type(name) == 'string' and type(f) == 'function' then
          local own, errors = cb[name], 0
          cb[name] = function(...)
            if own then own(...) end
            local okC, e = pcall(f, ...)
            if not okC then
              errors = errors + 1
              if errors == 1 then say('extension ' .. name .. ' failed: ' .. tostring(e)) end
            end
          end
          table.insert(names, name)
        end
      end
      table.sort(names)
      say('extension loaded (' .. ext .. '): ' .. table.concat(names, ', '))
    else
      say('extension not loaded (' .. ext .. '): ' .. tostring(why))
    end
  end
  pcall(DCS.setUserCallbacks, cb)
  say('on (' .. flag .. ')')
end
if DCS and type(DCS.setUserCallbacks) == 'function' and log and type(log.write) == 'function' then
  pcall(rigAutostart)
end
