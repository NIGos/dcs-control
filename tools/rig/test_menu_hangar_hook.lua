-- Offline test of Unload menu hangar in native/dcsqvcull/lua/DcsQvCull.lua (no DCS): stand-ins for DCS's GUI state.
--   <DCS>\bin\luae.exe tools\rig\test_menu_hangar_hook.lua native\dcsqvcull\lua\DcsQvCull.lua
local hook = arg and arg[1] or 'native/dcsqvcull/lua/DcsQvCull.lua'
local fails, checks = 0, 0
local function check(ok, what)
  checks = checks + 1
  if not ok then fails = fails + 1 end
  print((ok and 'PASS ' or 'FAIL ') .. what)
end
local THEME, DEFAULT = 'theme/DemoScenes/sceneVR.lua', 'Scripts/DemoScenes/sceneVR.lua'
local EMPTY = [[SG\Scripts\DcsQvCull\empty-menu-scene.lua]]

-- opts: on (the empty scene is there), noFn (no setMainVRSceneTheme), noManager, themeScene (the theme has its own), fail
local function session(opts)
  local files = {}
  local s = {loads = {}, logs = {}, cbs = {}, files = files}
  if opts.on then files[EMPTY] = true end
  if opts.cpuOpt then files[ [[SG\Scripts\DcsQvCull\cpu-opt\dcs_cpu_opt.dll]] ] = true end
  if opts.themeScene then files[THEME] = true end
  local env = setmetatable({}, {__index = _G})
  env._G = env
  env.lfs = {writedir = function() return 'SG\\' end, attributes = function(p) return files[p] and 'file' or nil end}
  env.os = setmetatable({getenv = function(n) if n == 'DCSC_MONITOR_START' then return opts.monitor end end}, {__index = os})
  env.io = {open = function() return nil end}
  env.package = {loaded = {}, loadlib = function(_, name)
    if opts.cpuOpt and name == 'luaopen_dcs_cpu_opt' then return function() end end
    if opts.cpuOpt and name == 'DcsCpuOpt_Tick' then return function() s.ticks = (s.ticks or 0) + 1 end end
    return nil, 'none'
  end}
  env.log = {INFO = 1, WARNING = 2, ERROR = 3, write = function(_, level, m) table.insert(s.logs, level .. ' ' .. m) end}
  env.DCS = {setUserCallbacks = function(cb)
    if opts.noCallbacks and cb.onSimulationStart then error('no callbacks') end
    table.insert(s.cbs, cb)
  end}
  -- DCS defines the function (and the manager) after the hooks are loaded
  local function define()
  if not opts.noFn then
    env.setMainVRSceneTheme = function(p) if opts.fail then error('refused') end table.insert(s.loads, p) end
  end
  if not opts.noManager then  -- as Scripts/UI/ManagerDemoScene.lua: base and curDirSkins are upvalues of setSkin
    local base, curDirSkins = env, 'theme'
    env.package.loaded.ManagerDemoScene = {setSkin = function(d) curDirSkins = d base.setMainVRSceneTheme(d .. '/x.lua') end}
  end
  end
  env.require = function(n) if env.package.loaded[n] then return env.package.loaded[n] end error('no ' .. n) end
  local chunk = assert(loadfile(hook))
  setfenv(chunk, env)
  local ok, err = pcall(chunk)
  s.ok, s.err, s.env = ok, err, env
  define()
  s.call = function(name) for _, cb in ipairs(s.cbs) do if cb[name] then cb[name]() end end end
  s.logged = function(text) for _, l in ipairs(s.logs) do if l:find(text, 1, true) then return true end end return false end
  return s
end

local s = session({})
s.call('onSimulationStart') s.call('onSimulationStop')
check(s.ok and #s.loads == 0 and not s.logged('menu hangar'), 'off (no empty scene): nothing is touched')

s = session({on = true, themeScene = true})
check(s.ok and #s.loads == 0 and s.logged('ready'), 'on: nothing is loaded at the menu')
s.call('onSimulationStart')
check(#s.loads == 1 and s.loads[1] == EMPTY, 'mission start: the empty scene')
s.call('onSimulationStart')
check(#s.loads == 1, 'a second start loads nothing again')
s.call('onSimulationStop')
check(#s.loads == 2 and s.loads[2] == THEME, "mission end: the theme's own scene")
s.call('onSimulationStop')
check(#s.loads == 2, 'a second stop loads nothing again')
s.call('onSimulationStart') s.call('onSimulationStop')
check(#s.loads == 4 and s.loads[4] == THEME, 'the next mission the same')

s = session({on = true})
s.call('onSimulationStart') s.call('onSimulationStop')
check(s.loads[2] == DEFAULT, "a theme without a scene: DCS's default one")

s = session({on = true})
s.env.package.loaded.ManagerDemoScene.setSkin('other')
check(#s.loads == 1 and s.loads[1] == 'other/x.lua', 'a theme chosen at the menu loads at once')
s.call('onSimulationStart')
s.env.package.loaded.ManagerDemoScene.setSkin('third')
s.files['third/DemoScenes/sceneVR.lua'] = true
s.call('onSimulationStop')
check(s.loads[#s.loads] == 'third/DemoScenes/sceneVR.lua', 'a theme set during a mission is the one loaded at the end')

s = session({cpuOpt = true})
s.call('onSimulationFrame') s.call('onSimulationFrame')
check(s.ok and s.ticks == 1, 'CPU optimizations run when the engine module does not load, once a second')

s = session({on = true, noFn = true})
s.call('onSimulationStart')
check(s.ok and s.logged("DCS has no setMainVRSceneTheme"), 'no such function in DCS: kept, logged')
s = session({on = true, noManager = true})
s.call('onSimulationStart')
check(s.ok and #s.loads == 0 and s.logged("menu's scene is not known"), 'menu scene unknown: kept, logged')
s = session({on = true, fail = true})
s.call('onSimulationStart') s.call('onSimulationStop')
check(s.ok and #s.loads == 0 and s.logged('not unloaded'), 'a refusal is logged and nothing is restored')

s = session({on = true, noCallbacks = true})
check(s.ok and not s.logged('ready') and s.logged('no simulation callbacks') and #s.loads == 0,
  'refused callbacks: logged, not ready')

s = session({on = true, monitor = '1'})
s.call('onSimulationStart') s.call('onSimulationStop')
check(s.ok and #s.loads == 0 and not s.logged('menu hangar'), 'Launch in 2D: nothing is touched')

print(string.format('%d checks, %d failed', checks, fails))
os.exit(fails == 0 and 0 or 1)
