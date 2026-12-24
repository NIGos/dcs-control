-- Offline test of Unload menu hangar in native/dcsqvcull/lua/DcsQvCull.lua (no DCS): stand-ins for DCS's GUI state.
--   <DCS>\bin\luae.exe tools\rig\test_menu_hangar_hook.lua native\dcsqvcull\lua\DcsQvCull.lua
local hook = arg and arg[1] or 'native/dcsqvcull/lua/DcsQvCull.lua'
local fails, checks = 0, 0
local function check(ok, what)
  checks = checks + 1
  if not ok then fails = fails + 1 end
  print((ok and 'PASS ' or 'FAIL ') .. what)
end
local EMPTY = [[SG\Scripts\DcsQvCull\empty-menu-scene.lua]]

-- opts: on (the empty scene is there), old (a module without the two functions), fail (the module kept the scene)
local function session(opts)
  local files = {}
  local s = {calls = {}, logs = {}, cbs = {}}
  if opts.on then files[EMPTY] = true end
  if opts.cpuOpt then files[ [[SG\Scripts\DcsQvCull\cpu-opt\dcs_cpu_opt.dll]] ] = true end
  local env = setmetatable({}, {__index = _G})
  env._G = env
  env.lfs = {writedir = function() return 'SG\\' end, attributes = function(p) return files[p] and 'file' or nil end}
  env.os = setmetatable({getenv = function(n) if n == 'DCSC_MONITOR_START' then return opts.monitor end end}, {__index = os})
  env.io = {open = function() return nil end}
  env.package = {loaded = {}, loadlib = function(_, name)
    if opts.cpuOpt and name == 'luaopen_dcs_cpu_opt' then return function() end end
    if opts.cpuOpt and name == 'DcsCpuOpt_Tick' then return function() s.ticks = (s.ticks or 0) + 1 end end
    if opts.cpuOpt then return nil, 'none' end
    if name == 'luaopen_DcsQvCull' then return function() end end
    local scene = name:match('^DcsQvCull_MenuScene(%w+)$')
    if scene and not opts.old then return function() table.insert(s.calls, scene) return not opts.fail end end
    return nil, 'none'
  end}
  env.log = {INFO = 1, WARNING = 2, ERROR = 3, write = function(_, level, m) table.insert(s.logs, level .. ' ' .. m) end}
  env.DCS = {setUserCallbacks = function(cb)
    if opts.noCallbacks and cb.onSimulationStart then error('no callbacks') end
    table.insert(s.cbs, cb)
  end}
  local chunk = assert(loadfile(hook))
  setfenv(chunk, env)
  s.ok, s.err = pcall(chunk)
  s.call = function(name) for _, cb in ipairs(s.cbs) do if cb[name] then cb[name]() end end end
  s.logged = function(text) for _, l in ipairs(s.logs) do if l:find(text, 1, true) then return true end end return false end
  s.did = function() return table.concat(s.calls, ' ') end
  return s
end

local s = session({})
s.call('onSimulationStart') s.call('onSimulationStop')
check(s.ok and s.did() == '' and not s.logged('menu hangar'), 'off (no empty scene): nothing is touched')

s = session({on = true})
check(s.ok and s.did() == '' and s.logged('ready'), 'on: nothing is loaded at the menu')
s.call('onMissionLoadBegin')
check(s.did() == 'Out' and s.logged('unloaded for the mission'), 'a mission begins to load: the empty scene')
s.call('onSimulationStart')
check(s.did() == 'Out', 'its start loads nothing again')
s.call('onSimulationStop')
check(s.did() == 'Out Back' and s.logged('loaded again'), "mission end: the menu's own scene")
s.call('onSimulationStop')
check(s.did() == 'Out Back', 'a second stop loads nothing again')
s.call('onSimulationStart') s.call('onSimulationStop')
check(s.did() == 'Out Back Out Back', 'a mission without a loading call: at its start')
s.call('onMissionLoadBegin') s.call('onNetDisconnect') s.call('onSimulationStop')
check(s.did() == 'Out Back Out Back Out Back', "a server left while loading: the menu's own scene, once")

s = session({cpuOpt = true})
s.call('onSimulationFrame') s.call('onSimulationFrame')
check(s.ok and s.ticks == 1, 'CPU optimizations run when the engine module does not load, once a second')

s = session({on = true, old = true})
s.call('onSimulationStart')
check(s.ok and s.logged('does not have it') and not s.logged('ready'), 'a module without the functions: kept, logged')
s = session({on = true, fail = true})
s.call('onSimulationStart') s.call('onSimulationStop')
check(s.ok and s.did() == 'Out' and s.logged('says why'), 'kept by the module: logged and nothing is restored')
s = session({on = true, noCallbacks = true})
check(s.ok and not s.logged('ready') and s.logged('no simulation callbacks'), 'refused callbacks: logged, not ready')
s = session({on = true, monitor = '1'})
s.call('onSimulationStart') s.call('onSimulationStop')
check(s.ok and s.did() == '' and not s.logged('menu hangar'), 'Launch in 2D: nothing is touched')

print(string.format('%d checks, %d failed', checks, fails))
os.exit(fails == 0 and 0 or 1)
