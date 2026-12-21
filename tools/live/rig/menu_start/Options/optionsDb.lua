-- Test rig only: starts the first mission from DCS's main menu, as a pilot does, instead of with --mission (rig -MenuStart).
-- Runs in the menu's Lua state (gui), not in the one of Scripts\Hooks: only here are START_PARAMS, the menu and its windows.
-- Nothing happens unless DCSC_RIG_MENU names a file that exists. The runner (run-scenario-fgdiag.ps1) writes it:
--   mission=<full path of the .miz>    stable=<s the menu has to stand before it counts as up, default 10>
--   via=run | play                     run: the mission file itself (as --mission); play: the menu's copy, tempMission.miz
-- and, when it wants the load, <that file>.go; when it wants DCS to end, <that file>.quit (from the mission: the call of the game menu's
-- "exit to desktop"; from the menu: the one of its exit button). A window close is no use here: DCS started with its menu answers it with a
-- question nobody sees in the mission (runs\20261216-1225: flew on until it was killed). This script writes <that file>.state about once a second, whole:
--   phase = wait (no menu yet) | menu (up, not yet long enough) | ready | blocked (why) | loading | leaving | failed (why)
--   t, ticks, menuSince (s of os.clock), login, note, why, last line end=1
-- It never clicks, never answers a window and never touches the sign-in: a window that asks something is named and left.
local ID = 'DcscRigMenu'
local flag = os.getenv and os.getenv('DCSC_RIG_MENU')
local f = flag and flag ~= '' and io.open(flag, 'r')
-- openMainMenu exists only in the menu's state (MissionEditor.lua sets it before it loads the plugins' options)
if not f or type(START_PARAMS) ~= 'table' or openMainMenu == nil or DCSC_RIG_MENU_ON then
	if f then f:close() end
	return {}
end
DCSC_RIG_MENU_ON = true
local want = {}
for line in f:lines() do
	local k, v = line:match('^%s*(%w+)%s*=%s*(.-)%s*$')
	if k then want[k] = v end
end
f:close()

local okL, L = pcall(require, 'log')
local function say(m)
	if okL and type(L) == 'table' and L.write then pcall(L.write, 'DcsQvCull', L.INFO, 'rig menu: ' .. m) else print('rig menu: ' .. m) end
end
-- A local of a menu module, by name (its window is local in some of them); nil when debug is not there or it has none.
local function upvalue(fn, name)
	if type(fn) ~= 'function' or type(debug) ~= 'table' or type(debug.getupvalue) ~= 'function' then return nil end
	for i = 1, 60 do
		local ok, n, v = pcall(debug.getupvalue, fn, i)
		if not ok or n == nil then return nil end
		if n == name then return v end
	end
end
local function shown(w)
	if w == nil then return false end
	local ok, v = pcall(function() return w:getVisible() end)
	return ok and v == true
end
local function mod(name) return package.loaded[name] end
local function textOf(w)
	local ok, t = pcall(function() return w:getText() end)
	return ok and type(t) == 'string' and (t:gsub('%s+', ' ')) or ''
end

-- DCS saves options.lua right after the plugins' options are loaded: our empty entry is taken out first, so the pilot's file
-- is written as without us.
do
	local okD, D = pcall(require, 'Options.Data')
	local okC, C = pcall(require, 'Options.Controller')
	if okD and okC and type(C.saveChanges) == 'function' then
		local orig = C.saveChanges
		C.saveChanges = function(...)
			C.saveChanges = orig
			local p = upvalue(D.getPlugin, 'plugins_')
			if type(p) == 'table' then p[ID] = nil end
			return orig(...)
		end
	end
end

-- What stands in the way: the login page, or a message window (MsgWindow) with what it says.
local function blockedBy()
	local a = mod('me_authorization')
	if a then
		if shown(upvalue(a.show, 'window')) then return 'the login page is open' end
	end
	local m = mod('MsgWindow')
	if m then
		local pools = upvalue(m.getWindow_, 'windowPools_')
		if type(pools) == 'table' then
			for _, pool in pairs(pools) do
				for _, w in ipairs(pool) do
					if shown(w) then return 'a message window is open: ' .. textOf(w) .. ': ' .. textOf(w.editBoxMessage) end
				end
			end
		elseif m.handlerLastMsg and shown(m.handlerLastMsg.window) then
			return 'a message window is open: ' .. textOf(m.handlerLastMsg.window) .. ': ' .. textOf(m.handlerLastMsg.window.editBoxMessage)
		end
	end
	return nil
end
-- The sign-in, only read: ok | offline | going on | none (nobody is signed in, and no page asks for it).
local function login()
	local a, web = mod('me_authorization'), mod('DcsWeb')
	local okS, s = false, nil
	if web then okS, s = pcall(web.get_status, 'dcs:login') end
	if okS and s == 200 then return 'ok' end
	if okS and s == 102 then return 'going on' end
	local okO, off = false, nil
	if a then okO, off = pcall(a.getOfflineMode) end
	if okO and off == true then return 'offline (' .. tostring(s) .. ')' end
	return 'none (' .. tostring(s) .. ')'
end
-- Pages of the menu that do not hinder a load: named; the two that lie over the menu are closed as their own X does.
local closed = {}
local function pages()
	local note = {}
	for _, name in ipairs({'me_start_here_missions_dialog', 'me_modulesOffers'}) do
		local m = mod(name)
		if m and shown(m.window) and not closed[name] then
			closed[name] = true
			local ok, err = pcall(m.show, false)
			say(name .. ' was open over the menu: closed ' .. tostring(ok) .. (ok and '' or ' ' .. tostring(err)))
		end
		if closed[name] then note[#note + 1] = name .. ' closed' end
	end
	return table.concat(note, ', ')
end

local st = {phase = 'wait', why = '', ticks = 0, menuTicks = 0, since = nil, written = -1, stable = tonumber(want.stable) or 10, logged = ''}
local function write(now, note)
	local h = io.open(flag .. '.state', 'w')
	if not h then return end
	h:write(string.format('phase=%s\nt=%.1f\nticks=%d\nmenuSince=%s\nlogin=%s\nnote=%s\nwhy=%s\nend=1\n', st.phase, now, st.ticks,
		st.since and string.format('%.1f', st.since) or '', login(), note or '', (st.why or ''):sub(1, 300)))
	h:close()
end
local function set(phase, why)
	st.phase, st.why = phase, why or ''
	local s = phase .. (st.why ~= '' and ': ' .. st.why or '')
	if s ~= st.logged then st.logged = s say(s) end
end

local function load()
	st.flying = true
	local params = {file = want.mission, command = '--mission'}
	set('loading')
	write(os.clock())
	say('load ' .. tostring(want.mission) .. ' (' .. (want.via == 'play' and 'play' or 'run') .. ')')
	local M, wait = require('me_mission'), require('me_wait_screen')
	if music and music.stop then pcall(music.stop) end
	-- as every "start mission" of the menu does it: the wait screen, then on the next frame the call
	wait.setUpdateFunction(function()
		local ok, res
		if want.via == 'play' then
			ok, res = pcall(M.play, params, '', want.mission, true)   -- unchanged options, not saved: the file as it is
			if ok and res == false then ok, res = false, 'the menu refused the mission' end
		else
			START_PARAMS.SupervisorRun = nil
			ok, res = pcall(M.runMission, params, '')                 -- what play ends with, on the mission file itself
		end
		if not ok then st.flying = false set('failed', 'the load call: ' .. tostring(res)) write(os.clock()) end
	end)
end

local function leave()
	set('leaving', st.flying and 'from the mission' or 'from the menu')
	write(os.clock())
	local ok, err = pcall(function()
		if st.flying then
			START_PARAMS.returnScreen = 'quit'      -- GameMenu.lua, QuitToDesktop_onChange
			DCS.exitProcess()
		else
			START_PARAMS.command = '--quit'         -- MainMenu.lua, onExit
			Gui.doQuit()
		end
	end)
	if not ok then set('failed', 'the exit call: ' .. tostring(err)) write(os.clock()) end
end

local function exists(p)
	local h = io.open(p, 'r')
	if h then h:close() return true end
	return false
end

local function tick()
	st.ticks = st.ticks + 1
	local now = os.clock()
	local up = openMainMenu == true
	if up then st.menuTicks = st.menuTicks + 1 end
	if now - st.written < (st.flying and 1 or 0.5) and now >= st.written then return false end
	st.written = now
	if exists(flag .. '.quit') then leave() return true end
	if st.flying or st.phase == 'failed' then return false end   -- from here on only the way out
	if not exists(flag) then say('off (the flag is gone)') return true end
	if not up then
		st.since, st.menuTicks = nil, 0
		set('wait')
		write(now)
		return false
	end
	local note = pages()
	local why = blockedBy()
	if why then
		st.since, st.menuTicks = nil, 0   -- the menu has to stand free again for the whole time
		set('blocked', why)
		write(now, note)
		return false
	end
	st.since = st.since or now
	local signing = login() == 'going on' and now - st.since < 60   -- a sign-in under way: waited for, at most 60 s
	if now - st.since >= st.stable and st.menuTicks >= 30 and not signing then set('ready') else set('menu') end
	write(now, note)
	if st.phase == 'ready' and exists(flag .. '.go') then
		load()
	end
	return false
end

require('UpdateManager').add(function()
	local ok, res = pcall(tick)
	if not ok then
		set('failed', 'the rig\'s menu script: ' .. tostring(res))
		pcall(write, os.clock())
		return true
	end
	return res
end)
say('on (' .. flag .. ')')
return {}
