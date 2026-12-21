-- Test rig only (never in a package): the rig copies this folder to Saved Games\DCS\Mods\tech\DcscRigMenu before a start
-- with -MenuStart and takes it away when DCS has closed. No binaries, no units: it is here for Options\optionsDb.lua alone,
-- which DCS runs in its menu's own Lua state at the start (Options/Data.lua, loadPluginsDb).
declare_plugin("DcscRigMenu",
{
	installed     = true,
	dirName       = current_mod_path,
	displayName   = "DCSC rig menu start",
	shortName     = "DcscRigMenu",
	fileMenuName  = "DcscRigMenu",
	version       = "1",
	state         = "installed",
	developerName = "test rig",
	info          = "test rig: loads one mission from the main menu",
	Options =
	{
		{
			name   = "DcscRigMenu",
			nameId = "DcscRigMenu",
			dir    = "Options",
		},
	},
})
plugin_done()
