# 0.8.4 preview

Turn DLSS 5 on and off in flight, fly with ReShade and the largest optimizations, and see a more natural glare around lights.

## New

- **DLSS 5** can be turned on and off in flight, even when you started DCS with it off.
- **Turn off Color Grading**, under Color: your DCS preset is off while you fly from DCS Control and comes back afterwards (GitHub #117).
- The largest **Engine Optimizations** now run with ReShade, and Checks lists the parts that stay off (GitHub #119).
- **Last flight** shows the frame rate of DCS itself, on any headset and on a monitor (GitHub #121).
- Home suggests turning Quad Views on or off when that suits your headset better.

## Improved

- **Light glare** has a more natural size: small cockpit lamps no longer glow like landing lights.
- **Far depth** reaches its full strength on high-resolution headsets with DLAA, also away from the center.
- **DLSS 5** and **Foveated Super Resolution** keep DLAA if you chose it in DCS (GitHub #114).
- **Helmet symbols** need less graphics card time with frame generation.
- **Read settings from this PC** finds a Pico connected with PICO Connect (GitHub #80).

## Fixed

- A crash after using a VR controller in the DCS menu, with **Unload the menu hangar** on (GitHub #120).
- Black surroundings on Virtual Desktop when you switch foveated frame generation to **Native** (GitHub #113).
- Cockpit displays that looked double with **Depth boost** (GitHub #114).
- Wrong colors through night vision goggles with **Fix** or **Enhanced**.

# 0.8.3 preview

Frame generation needs much less video memory, Depth boost and Pupil shift are steadier, and Pico headsets get the VR features.

## New

- **PICO Connect** in the headset menu: Quad Views, frame generation and DLSS 5 for a Pico without SteamVR. **Experimental** (GitHub #80).
- **Picture for the headset**, under Quad Views: choose between a sharper picture and less video memory, and see how much it needs.
- **VR add-ons** has its own page. If you turn your view with VectorXR, Home offers to keep it working.
- Home suggests **Foveated frame generation** when your graphics card was at its limit in the last flight.
- Home tells you when OpenXR Toolkit or Process Lasso gets in the way of Quad Views or CPU Boost.
- **DLSS 5** shows the name of the file you still need, with a **Copy** button, and which version suits your graphics card.
- The **user manual** starts with a quick page about flying without VR and on AMD cards, and explains the optimizations with new diagrams.

## Improved

- **Low-memory frame generation** is on by default and saves up to about 4 GB of video memory for a few percent of GPU time. It applies to normal frame generation, not to the foveated one. Under Flight helpers.
- **CPU Boost** no longer causes stutter on processors without Hyper-Threading, or with it turned off (GitHub #86).
- **Pupil shift** follows your eyes smoothly while you turn your head.
- **Depth boost** no longer pulses when you look back and forth, and shows thin aircraft at the right distance.
- **Depth boost** keeps your own weapons at the right depth in slow flight and when you look away from them.
- **Far depth** comes back gradually instead of in steps.
- **G vision** and **Eye-focus blur** stay smooth when you blink or turn your head.
- **3D headphone audio** follows quick head turns more closely.
- **Fast head-turn compensation** keeps the edges covered right after the frame rate changes.
- Frame generation at 3× recovers faster after late frames and follows a refresh rate you change in flight.
- The app now says that the headset panel needs **Launch DCS** (GitHub #90).

## Fixed

- Flicker at the border of the focus area with foveated frame generation when the graphics card is very busy (GitHub #100).
- Ghost images with MSAA and **Skip unused effects** (GitHub #101).
- A headset picture softer than the **Focus resolution** you set above 100% (GitHub #94).
- SteamVR not being found when Windows still lists an old folder for it (GitHub #108).
- The missing orange dot on the **Night vision and glare** tab when one of the two is on (GitHub #109).

# 0.8.2 preview

City lights and stars that look right with Quad Views, better DLSS 5 colors, and support for more headsets.

## New

- **Light fixes:** city lights, stars and sun glare now match inside and outside the Quad Views focus area. This was a DCS bug.
  On by default, under Color and vision. With Pimax's own Quad Views, a small difference in the stars remains.
- **Compare** for city lights and stars: drag the slider to see the picture with and without the fix.
- **SteamVR headsets:** Quad Views, frame generation and DLSS 5 for Bigscreen Beyond, Valve Index, HTC Vive, PlayStation VR2
  and others. **Experimental.**
- **Meta Quest (Link):** the same features for a Quest with the Link cable or Air Link, a Rift or a Rift S. **Experimental.**
- **DLSS 5 model:** with version 310.9, choose between **Original** and **Faster**, the default, which needs less GPU time.
- **Low-memory frame generation:** saves up to about 2 GB of video memory for a little more GPU time. Under Flight helpers.
- **Unload the menu hangar:** removes the VR menu hangar from memory while you fly and brings it back afterwards. Under Flight helpers.
- **Fast head-turn compensation:** fewer black edges when you turn your head quickly. Under Picture.
- **Move focus with head angle:** the fixed focus area shifts as you turn or tilt your head. For Meta Quest and SteamVR
  headsets, under Quad Views, Advanced (GitHub #84).
- **From Pimax Play** now also copies the position of your focus area.
- **User manual in the app:** open it from Help, or click **?** next to a page's title.
- **Digitally signed setup:** Windows now shows who published it.

## Improved

- **Checks** warns about more settings that conflict: GPU upscaling, Center Rendering and the half refresh rate lock on Pimax,
  DLSS turned off in DCS, and MSAA with Helmet symbols or Sharp HUD.
- The app tells you when the focus area is very large or when the eye tracker sends no data.
- **Pimax through SteamVR** uses Sboys 1.3.1, with fewer black screens and crashes. To update, press **Download and verify**,
  then **Install driver** in the Sboys tool.
- **Multi-threaded shadows** and **Multi-threaded G-buffer** use up to 1 GB less video memory on AMD graphics cards (GitHub #92).
- Quad Views uses about 40 MB less video memory.
- **Leave out empty terrain items** now works only on the ground and in a hover, where it helps.
- If a DCS update does not work with **Depth boost** or **Color mode** yet, they switch off and the app tells you.
- In-flight keys are shown with the names on your own keyboard.
- Diagnostic packages contain more details about stalls and startup problems.

## Fixed

**Frame generation:**

- Double helmet symbols in head turns with Pimax native Quad Views.
- Crew menus, such as George's in the AH-64D, appearing twice with Pimax native Quad Views.
- Broken cockpit edges in the right eye with Pimax native Quad Views.
- Blocky edges around the AH-64D's monocle in head turns.
- Helmet symbols shaking in head turns, such as the ones that mark the nose, the weapon or a target.
- The view lagging behind or running ahead of your head for a few seconds after a stutter.
- A one-second pause whenever a kneeboard or another overlay opened.
- **Smoothness buffer** turning off while a kneeboard was open.
- Uneven rhythm at fixed 2× and 3× after a missed frame on SteamVR and Virtual Desktop.
- Missing frames at fixed 2× when the graphics card was at its limit.
- A blurred right eye when its image is larger than the left one.
- Freezes, black frames and lost picture improvements after changing a setting in flight.
- NVIDIA frame generation switching to FidelityFX on RTX 20 cards.

**DLSS 5:**

- Blue skies turning pale green and green HUD symbols turning white.
- An unsteady picture at dusk and at night.
- F8 and Alt+Shift+F8 opening a window that took the mouse and keyboard away from DCS.
- DLSS 5 pausing while the SteamVR dashboard or a headset menu was open.
- Without Quad Views, the sharp area no longer following your eyes from the second mission on.
- Without Quad Views, changes made in flight, the DLSS 5 key and **Match brightness** doing nothing.

**Quad Views and picture:**

- A focus area that sat too far outward in each eye. If you set **Horizontal position** yourself, your focus area stays where
  you put it.
- A small focus area turning into a very large one with Pimax Play in Fine (Detail) mode (GitHub #85).
- Different focus areas in the two eyes with a lens offset in Pimax Play (GitHub #78).
- Performance options and DLSS presets doing nothing with very large or very small focus areas.
- Short jumps of the focus area after a bad reading from the eye tracker.
- **Far depth** dropping out in fast head turns with frame generation.
- **Fix canopy and aircraft trails** switching on and off at dusk.
- **Cull hidden distant trees** switching on and off on slower graphics cards.
- **Light glare** and **Night softness** doing nothing at very high resolutions.
- **Sharp HUD** missing or cut off after you centered the view.
- **G vision** going on while DCS was paused.
- **Enhanced** colors staying too dark for some seconds after a mission restart.
- Your own aircraft drawn at the wrong depth after a jump into another one.

**Stability and memory:**

- Freezes with Turbo mode, during startup before the headset was tracked, and when the headset software stopped answering.
- A frozen picture or a crash when video memory ran out for a moment.
- Crashes and a lost picture with some overlays, recorders and mods.
- **Foveated Super Resolution** and **Foveated frame generation** holding on to video memory.

**App and setup:**

- Setup and shortcut problems when your Windows account name has letters such as Ł or Cyrillic ones.
- Setup failing right after DCS was closed.
- In-flight keys not working with AltGr or with another window in front of DCS.
- A blank window until the app was opened again.
- Wrong **Live** tags, and waiting changes missing from the list in flight.
- **Pupil shift**, **Depth boost** and **3D headphone audio** staying off when you turned them back on in the app.
- **Last flight** leaving out time in Native, assuming 90 Hz for every headset and missing some crashes.
- Your profile replaced by the default settings after updating from 0.5.8 or a version before 0.5.0.
- Focus settings replaced with another headset's by Guided setup or **Read settings from this PC**.
- **Go back to the previous version** failing after an interrupted setup.
- **Back to stock DCS** leaving a DCS setting or your own `dxgi.dll` (ReShade) behind.
- Presets that could not be opened again when a setting was listed under **To fix**.
- The Steam edition starting without your profile when DCS was chosen through a link to its folder.
- Wrong information on Home, Checks and VR add-ons with some Windows languages, such as Finnish, Thai and Arabic (GitHub #90).

# 0.8.1 preview

A small holiday update. Flying is the same as in 0.8.0.

## New

- **Holiday snow** falls over the app until 6 January and settles on a few buttons. It stops while DCS runs, and you can
  turn it off under Help, Updates and notices.
- **Video tour:** the 10-minute tour of the whole app is on the Help page.
- **Support** has its heart back.

Happy holidays, and thank you for all your reports this year.

# 0.8.0 preview

Better performance in heavy scenes, smoother frame generation and a redesigned interface.

## Performance

Savings are per frame, compared with 0.7.8. Graphics card figures were measured on NVIDIA RTX cards.

- Terrain that is empty or out of view is no longer sent to the graphics card. With a lighter DCS Control, this saves about
  0.6 ms of processor time in heavy scenes, on a monitor or in VR, and less when you fly low and fast.
- Fixed 2× frame generation is up to about 2 ms faster in heavy scenes, with fewer late frames.
- Frame generation no longer pauses for a moment when the graphics card is busy.
- Distant trees hidden behind hills or other trees are no longer drawn. Saves 0.2 to 0.3 ms of graphics card time over
  forests. Not available on Caucasus, Nevada and Persian Gulf.
- Faster cockpit reflections: about 0.2 ms less graphics card time.
- Quad Views skips terrain detail too small to see outside the sharp area: about 0.2 ms less graphics card time. Uses
  156 MB of video memory and turns on only if your card has room.
- Foveated frame generation uses about 0.5 GB less video memory on NVIDIA RTX cards.
- DLSS 5 frees its video memory when you restart or change mission.
- CPU Boost now also keeps Razer software and SimHaptic off the cores DCS renders on. If SimHaptic runs as administrator,
  turn on Administrator rights in CPU Boost.

## New

- Redesigned interface with fewer pages. Settings you rarely need are under Advanced. Nothing was removed.
- In flight: a new page with the settings you can change while flying. Back to take-off settings restores them all.
- Home shows which features ran in your last flight.
- Undo for your latest changes.
- Compare presets side by side.
- Meta Quest Pro support through Virtual Desktop, with eye tracking. Turn on Forward tracking data to PC in Virtual Desktop.
  We don't have this headset, so your feedback is welcome.
- Clearer names for some settings. Search still finds the old ones, and words like stutter or shimmer.
- Last flight reports now include frame generation: mode, frame rates, late frames and errors.

## Fixed

**Frame generation:**

- Double images on the AH-64D's helmet symbols when `HUD_MFD_after_DLSS` was not set in `autoexec.cfg` (GitHub #64).
- Helmet symbols double far less at 3× when you turn your head (GitHub #64).
- The headset could go black after a single failed frame.
- The smooth mouse cursor and cleaner cockpit edges turned off when you changed a motion setting in flight.
- FidelityFX frame generation did unnecessary work when DCS was already keeping up with the headset.

**DLSS and Quad Views:**

- DCS closed right after starting with DLSS 5 or Foveated Super Resolution on some PCs (GitHub #80).
- DLSS 5 was shown as applied when it had failed to start, and as not loaded in the headset panel when it was running.
- Motion errors with DLSS 5 and Foveated Super Resolution, and traces of older frames with Foveated Super Resolution.
- Video memory not released after a mission.
- Lower performance after a DLSS feature failed to start.
- A Quad Views setting changed in flight and then changed back was not applied at the next launch.
- The sharp area moved when the headset briefly lost tracking.

**Engine Optimizations:**

- DCS could freeze when two optimizations started at the same moment.
- Packed distant trees could stay off for a whole flight, or skip some grass on maps such as Iraq.
- Faster object culling could stay off for a whole flight after a loading screen.
- Skip hidden water: water appeared late after the camera jumped, and could be drawn with old data.
- Skip unused effects stopped saving after heat haze had been in view, without Quad Views.

**App and setup:**

- Window, frame limit and V-sync changes made in DCS were lost with Launch in 2D.
- A preset could be overwritten when your last changes couldn't be read.
- Updates blocked by an antivirus now show a clear message (GitHub #83).
- Updates and uninstall failed after the PC's clock was set back.
- Setup could stop while checking for Microsoft WebView2.
- Free video memory showed the wrong amount for running programs.
- 59 Hz monitors did not return to their own mode after a flight.
- The Tobii service was not always restarted after a flight.
- Ultraleap and VectorXR's Quadviews loaded in the wrong order.
- 3D headphone audio was still shown as off after switching the sound output back to stereo.

# 0.7.8 preview.2

## New

- Checks warns when frame generation runs on DCS's DLSS with DLSS improvements off: the trails DLSS leaves behind
  canopy frames and aircraft can then turn into smearing when you turn. Its Open button goes to the switch (GitHub #79).

# 0.7.8 preview

## Compatibility

- Verified with DCS World 2.9.34.31370.

## New

- The Helmet symbols setting under Frame generation works with Sharp HUD on or off.
  Best (default) covers the whole sharp area of Quad Views. Faster uses less video memory.
  Off restores the 0.7.7 behavior.
- It now also covers the A-10C II's HMCS and the OH-58D's ODA.
- VR add-ons, a new page under Setup, lists the programs that add to VR in every game,
  such as OpenKneeboard or OpenXR Toolkit, and says whether each works with your settings.
  Off for DCS turns one off for DCS only. Other games keep it.

## Fixed

- Double images on the AH-64D’s IHADSS during head turns with 2× frame generation
  (Helmet symbols Best or Faster, GitHub #64).
- Sharp HUD and Helmet symbols now also work without Quad Views when an eye's image is larger than 4096 pixels.
- With Quad Views off, your own Quad Views (Quad-Views-Foveated) no longer runs its Turbo mode under frame generation.
  While Turbo is on it is turned off for DCS, as before 0.7.7, and Checks says how to keep it.
- VectorXR's Quadviews runs again next to its Pivot: with Keep VectorXR head rotation on and Quad Views off, DCS's quad
  views option is turned on for it (#82).
- The engine test suite runs on a monitor too, without waiting for a headset.

# 0.7.7 preview

## Compatibility

- Verified with DCS World 2.9.34.31370.

## New

- Frame generation key: one key or joystick button switches between Native (no generated frames), Auto and 2× in
  flight, and the headset panel shows the new mode for a moment (#68). Off until you set it under In-flight keys;
  once set, Match refresh sets DCS's frame limit to the full refresh rate, even for a fixed 2×, so Native is not held
  at half.
- Generated frames has a Native choice: DCS's own frames only, at the full refresh rate, until you switch to Auto or
  2× with the key or in Live mode (#68).
- The headset panel key can be a joystick or HOTAS button (#71).

## Improved

- The headset panel names an engine optimization that turned itself off, for 10 seconds under the Engine line, and
  the Engine line keeps the count while it stays off (#73).
- When DCS was started without Launch DCS, Home says which parts of your profile are not active in that flight, such as
  Quad Views, DLSS 5 and frame generation, and the DLSS 5 status says it too (#78).
- The engine test suite's report shows frame pacing: the worst frame, the slowest 1% and 0.1%, and how many frames came
  late, with each part on and off. It explains its change figure and gives none when there are too few values (#77).
- Packed distant trees: when the processor limits the frame rate and the graphics card has room, distant trees are
  drawn with less processor work, about 0.4 ms less per frame in a heavy mission without frame generation. The
  image is the same.
- Engine Optimizations: fewer repeated texture bindings when DCS draws, about 0.1 ms less per frame on the render
  thread (on with State filter).
- Frame generation recovers cleanly after a stall: no wait that could hang, and no reset of work the GPU still runs.
- Small memory leaks fixed in the glare, distant tree buffer and submit thread paths.

## Changed

- Importing a profile no longer brings paths that DCS loads code from (OpenXR runtime, DLSS 5 runtime, alternative
  Quad Views provider, engine developer payload). The status line says what to select again.
- The diagnostic package removes more personal details: IP addresses, SteamVR lighthouse serials and more forms of your
  user name.
- Support links point to the Patreon page.

## Fixed

- The parts of 0.7.6 that turned off on DCS 2.9.34 work again: Sharp HUD, Cache distant shadows, the exact cockpit outline
  in generated frames, and Depth boost's symbols on the cockpit screens (MFDs, DED).
- DLSS 5 stayed off with Bundled Quad Views when the headset's two eyes have images of different sizes; the headset
  panel said "focus views not identified" (#78).
- On such headsets the Periphery and Focus DLSS presets reached the left eye only. Far depth still does not work on
  them; the diagnostic report now says so.
- Frame generation in Auto could stay at 3× after a mission load while a kneeboard or a performance panel was shown
  in the headset and Smoothness buffer was on (#79). It now goes back to 2×.
- Packed distant trees could draw some trees and grass with the wrong one of DCS's tree shaders, so grass on Iraq and
  Marianas 1944 gave DLSS and frame generation no motion of its sway (since 0.7.5).
- DLSS 5 could stay off until DCS was restarted when Windows loaded its Direct3D 12 library or an NVIDIA DLSS library at
  an unusual address.
- Match refresh could set DCS's frame limit from half the headset's refresh rate, or from the last session's. It now uses
  only the rate the headset runs at; while that is not known, DCS keeps your own limit and the app says so.
- A steady frame rate near 60 FPS on a 90 Hz headset was taken for a frame limit, so Packed distant trees could stay
  undecided.
- A change made in the DLSS overlay was lost when another program held its settings file open; it is now saved as soon as
  the file is free.
- Shadows of some objects could flicker for a frame while textures streamed in after a mission loaded or a slot change.
- Sharp HUD could stay off until DCS restarted after switching the colour mode to Off in flight.
- Engine Optimizations could cancel a Windows timer setting that a frame limiter relies on (#34).
- A rare crash when another tool hooks the same DCS graphics functions as the engine optimizations.
- The Engine page said a CPU optimization was On after you switched it off; it now says it turns off at the next DCS
  start (#76).
- Last flight counts fixed 2× to 3× changes made in flight.
- With Quad Views off, your own Quad Views (Quad-Views-Foveated) now keeps running when a feature adds DCS Control's
  layers, such as Visual realism's eye-focus blur, G vision following your eyes or frame generation: it is loaded in
  its right place among them, with your own settings. DLSS 5 and Foveated Super Resolution in stereo still turn it off
  (#65).
- The DLSS 5 file picker lists NVIDIA's DLSS files and says which file it needs when the folder has no
  nvngx_dlssnr.dll, or why a file was refused (#70).
- After an update, a DCS started another way than Launch still ran the old engine files: Home now says so and the
  diagnostic summary names it (#72).
- Back to stock DCS follows a renamed or moved DCS or Saved Games folder instead of recording DCS Control's own values
  as originals.
- Cockpit overlays install again when another tool already hooks the same DCS function.
- A failed Undo save no longer detaches a later preset; clicking End DCS while the app is busy keeps the offer.
- Live mode no longer reports a frame generation mode as applied when the running session cannot take it; the change
  waits for the next launch.
- Last flight no longer counts your own in-flight mode changes as adaptive switches.
- CPU Boost on Ryzen 7950X3D and 9950X3D moves background work off DCS's cores again, instead of only raising DCS's
  priority.
- CPU Boost: launching another profile right after a flight no longer keeps the previous profile's priority, Tobii
  pause or monitor mode, and programs closed by Free VRAM no longer reopen while the new flight loads. A declined
  administrator prompt is now reported, and if DCS fails to start the monitor and desktop eye tracker come back within
  30 seconds instead of 5 minutes.
- Read settings from this PC keeps a focus area you set yourself instead of replacing it with Pimax Play's.
- A launch that fails after writing files no longer leaves Home showing the state from before it. Switching to
  Quest 3 VD and back gives your focus values back even after other actions in between.
- Go back keeps your draft and presets through a power cut, and a damaged settings file is set aside instead of
  blocking every settings change.
- Several rare crash risks inside the engine optimizations removed.

## Known issues

- With frame generation, helmet symbols (AH-64 IHADSS) can still double when you turn your head. A fix is in the
  works (#64).

# 0.7.6 preview

## Compatibility

- Verified with DCS World 2.9.33.31054.
- Engine and CPU optimizations now find DCS's code by its contents instead of checking for a known DCS build. After a DCS update, only a part whose code actually changed turns off, and the log says which part and why.
- On 2.9.33, all engine optimizations take a heavy CPU-bound mission from 28.8 to 20.0 ms per frame, about 44% more frames (frame generation off).

## New

- Redesigned Home page (formerly Overview): status at the top, then Quad Views, DLSS 5 and frame generation with one switch each, performance, and your last flight. The side cards (What's new, Help, tips) can be hidden, and Support in the sidebar opens a links menu.
- Notices on Home, for example when a DCS update needs a new DCS Control version. They are signed and fetched from GitHub; nothing about your PC is sent. Turn them off under Help & support.
- Home tells you when some engine optimizations are off on your DCS build, and when your DCS build hasn't been checked with this version yet.
- Foveated Super Resolution has its own Periphery resolution, Focus preset and Periphery preset, independent of Quad Views.
- Frame generation mode (Auto, 2X, 3X) can be changed in flight with Live mode (#68).

## Improved

- Less app overhead while you fly: no process or GPU polling during flights, hidden pages stop refreshing, and DLSS 5 logging no longer runs on DCS's render thread.
- Frame generation does less work on DCS's frame thread.
- The DLSS 5 transport worker is on by default again and no longer slows mission loading.
- Canopy frame and aircraft trails uses about 80 MB less video memory per focus view in daylight.
- Faster distant trees does slightly less CPU work.
- The first live change after restarting the app is faster.
- The pre-flight video memory warning counts only programs you can close, and names WSL and virtual machines.
- Last flight explains why frame generation stayed on, showing DCS's CPU frame time against the limit.
- Quad Views Turbo mode is available again without Developer options while frame generation is off (#66).

## Changed

- Engine Optimizations with every part off now count as off and install nothing (#34).
- With Quad Views off and one of DCS Control's layers running, DCS's own quad views option is turned off too, so DCS doesn't pick up Pimax's quad views. Back to stock DCS restores it.
- Faster terrain lookups is renamed Alternative terrain lookup and is off by default: it was slower than DCS's own lookup in testing.
- Skip hidden water is no longer experimental.
- Cache distant shadows, Optical flow quality Slow, Bidirectional flow and Low-power frame pacing (AMD) are now under Developer options, since they showed no benefit. Profiles that use them keep them and still show them.
- Measurement-only engine diagnostics are off by default.

## Fixed

- A crashed or frozen DCS shows as such on Home, with End DCS, instead of "Flying now" (#21).
- A Quad Views you installed yourself is no longer turned off when a profile uses none of DCS Control's layers (#65).
- When an engine optimization turns itself off, the status gives the reason (#67).
- Last flight counts 1X, 2X and 3X time from the frames actually shown (#60).
- Packed distant trees now work on a standard DCS install, not only with shader mods.
- Pupil shift handles eye-tracker data correctly after a long pause or a restart.
- Changes made just before closing the app are no longer lost.
- Undo changes no longer overwrites the active preset.
- A failed save now stops a preset switch instead of losing your change.
- Live changes made while the app is busy are applied once it's free.
- End DCS only ends the DCS it warned about.
- Back to stock DCS lists which files it restored and which it left alone.
- A damaged setup file now says to download it again.
- The Pimax Vertical Offset setting says when bundled Quad Views doesn't use it.

## Saved profiles

- On first start, profiles using Foveated Super Resolution without Quad Views keep their periphery resolution in the new setting (minimum 0.2). All other profiles start at 0.75.
- Profiles saved with the new Foveated Super Resolution settings don't open in 0.7.5 or earlier. Go back handles this for you.

# 0.7.5 preview

## Compatibility

- Verified with **DCS World 2.9.32.30490** on Steam.

## Added

- **Faster distant trees** (Engine page, GPU savings, on by default): DCS's distant tree billboards are drawn from a faster memory layout, with the same image. About 0.8 ms less GPU time per frame in the cockpit on a ramp with forest around, 0.35 ms outside (RTX 5090).
- Faster and Packed distant trees cost about 0.6 ms of DCS's render-thread time per frame together (F-4E ramp) for their 1 to 2 ms of GPU time. Where the render thread holds DCS back and the graphics card does not, turning them off on the Engine page can give more frames.
- Faster distant trees skip more of DCS's other draws without reading them back, so the render thread does a little less, with the same image.
- **Faster distant trees** also draws the flat shadows of distant trees the same fast way on every DCS start: DCS's own speed for that pass changes from one start to the next, so the saving is 0 to about 0.6 ms in the cockpit (RTX 5090; three DCS starts measured).
- **Packed distant trees** also packs the flat shadows of distant trees, with the same image: about 0.16 to 0.33 ms less GPU time in the flat shadow pass in the F-14B and F-4E cockpits (RTX 5090; NVIDIA graphics cards only).
- **Packed distant trees** (Engine page, GPU savings, on by default; needs Faster distant trees): the distant trees and their flat shadows are drawn 16 at a time instead of one by one, with the same image. It checks itself against DCS's own drawing and turns itself off if anything ever differs. About 0.4 ms less GPU time in the cockpit on a ramp, on top of Faster distant trees; 0.1 to 0.3 ms less in low flight.
- **Faster object culling** (Engine page, GPU savings, on by default): one of DCS's culling steps is sized to the objects actually present, with the same result. About 0.4 ms less GPU time per frame in low flight, 0.8 to 1.1 ms on a ramp.
- **Fix canopy and aircraft trails** (DLSS page, DLSS improvements, Parts fold, right under Canopy frame and aircraft trails): when that fix runs, **Low light only** (default) or **Always**. See Changed.
- **Horizontal offset** (Quad Views page, Set here, fixed focus): moves the focus area sideways in both eyes as a mirror image, inward toward the nose or outward. The preview shows it and presets keep it; 0, the default, changes nothing (GitHub #58).
- **Keep VectorXR head rotation** (DCS & headset page, off by default): VectorXR's Pivot stays on in DCS, so your view can turn further than your head. Checks reads VectorXR's settings and says when another of its modules is on for DCS, and when Pimax Quad Views is chosen. XRNeckSafer now has its own line in Checks.

## Changed

- **Canopy frame and aircraft trails** (DLSS improvements) now runs only in low light by default. By day DLSS handles these edges itself, and the fix could leave a faint trail behind an aircraft taking off. It turns on as the scene gets dark and off again in daylight; by day the DLSS image is left as DLSS made it, which saves about 0.3 to 0.4 ms per frame. **Always** brings back the 0.7.4 behaviour.
- **DLSS improvements** cost less, with the same image: the canopy and trail fix about 0.23 ms less per frame, the masks about 0.12 ms less in the F-14B cockpit (RTX 5090).
- **DLSS auto exposure** (DLSS improvements, Parts fold) now says under its name that it applies at the next mission load.
- **Skip unused effects** (Engine page) is on by default and no longer experimental. The saving is small (up to about 0.2 ms over open sea), with the same image. Profiles saved by 0.7.4 and earlier get it on once (see Saved profiles).
- **Skip hidden water** no longer leaves the water undrawn at the edge of the view for a few frames when you turn towards the sea; it skips the water a little less often.
- **Sharp HUD**, with eye tracking, keeps the symbols' window where you look in the focus views.
- A profile or preset saved by 0.7.5 with one of the new options changed may not open in 0.7.4 (Go back handles your own files).
- **DLSS auto exposure off:** DLSS now receives DCS's own exposure, so night scenes are no longer handed to it about 30 times too dark, and night trails with auto exposure off are reduced. With auto exposure on, the default, nothing changes.
- **Mission start:** the focus views' DLSS is prepared while the mission loads instead of in the first 3D frame, so the first frame after loading is shorter; DLSS 5 in the focus views starts about 2 s after the first frame.
- **External view (F2):** DCS's camera moving in small steps no longer counts as a scene cut, so periphery stability and far depth keep their history while you orbit or zoom.
- **NVIDIA checks** (MFAA, a forced DLSS preset) read the driver when you press Launch DCS instead of while DCS starts; a change made in the NVIDIA panel during a flight shows in the checks when DCS exits.
- **Engine tuning:** when the graphics card cannot reach the frame-generation cadence anyway, the automatic tuning holds its first stage instead of switching back and forth.
- **Engine Optimizations** do less work on DCS's render thread, with the same image. The cockpit is now prepared on DCS Control's worker threads like the outside world (about 0.15 ms less render-thread time per frame in the F-4E cockpit; it uses 16 worker threads instead of 12). Smaller exact savings add about 0.15 ms (a faster scan of your own aircraft and lighter work on draws only the DLSS masks use) and about 0.1 ms (lighter checks in DCS Control's own code). You see this as more frames only when the render thread is what holds DCS back.
- With frame generation on, the engine's automatic tuning keeps working: it judges DCS's own GPU time per frame and the render thread's time per frame, so it no longer takes a busy render thread for spare room, and it uses only the steps that leave the image the same.
- **Foveated frame generation** frees video memory it no longer uses during a mission load, instead of only after the load.
- **No longer marked experimental**: Anticipate the end of a glance, Smooth return to center, Soft focus edge, Periphery stability, Cache distant shadows, Far depth and Eye-focus blur.
- **Generate both eyes in parallel** (frame generation, Advanced fold) is turned off and shows only with Developer options, or while a profile still has it on so you can turn it off: in DCS the two eyes never ran at the same time on the GPU, and it cost slightly more GPU time. Profiles that had it on get it off once (see Saved profiles).
- **Prepare in the background** (frame generation) moves from the Diagnostics fold to the Advanced fold, after Smoothness buffer. Still off by default.
- **GPU savings** (Engine page) lists first the two that change the image slightly and are off by default (Cache distant shadows, Skip hidden water), then the ones that keep the same image.
- **Cache distant shadows** (off by default) now says what it really does: it saves GPU time only while the view is still (paused, F11 camera). In flight the light moves every frame, so it reuses almost nothing and costs about 0.08 ms. If you turned it on, you can turn it off with no loss.
- **Red-out** (Visual realism, G vision) is greyed out unless G vision draws the full effect (Mode Full, or Auto while DCS's own G-effect is off): with Complement DCS draws its own red, so the switch did nothing. It is greyed out too when DCS Control can't read that DCS setting, and says what to choose.

## Fixed

- **Helmet symbols with frame generation** (GitHub #64): the helmet display's symbols are now handed to frame generation separately whenever frame generation runs, also with Sharp HUD off, so generated frames keep them fixed to your head instead of moving them with the cockpit or the world. Fast head turns no longer make frame generation lose the cockpit for a few frames. Verified on the AH-64D's IHADSS; the F/A-18C and F-16C JHMCS are not verified yet, and the A-10C's HMCS is not covered. With a helmet display in view it costs about 0.16 ms of GPU time and 97 MB of video memory; without one, nothing measurable.
- **From Pimax Play** no longer says "Pimax Play settings not found" when Pimax Play has a Quad View preset (Performance, Balanced, Quality or Extreme) and never saved Custom values. The preset is read and used (GitHub #63).
- A **DCS dedicated server** started as `DCS.exe --server` (or `--norender`) no longer counts as "DCS running": Launch DCS starts next to it and End DCS leaves it alone, as with `DCS_server.exe`. Only changes to DCS's bin folder, or to the server's own Saved Games folder, wait until it is closed. CPU Boost never takes the server for the game (GitHub #62).
- **Crash at mission load** with DLSS improvements on a monitor and ReShade (or another D3D wrapper) in DCS's bin folder: under such a wrapper the masks for lights, wing vapour and cockpit glass are left out, and the rest of DLSS improvements keeps working (GitHub #61).

## Saved profiles

- At the first start, profiles and presets saved by 0.7.4 and earlier get the new defaults once: **Skip unused effects** on and **Generate both eyes in parallel** off. You can change them back; they are not changed again.

# 0.7.4 preview

## Compatibility

- Verified with **DCS World 2.9.32.30490** on Steam.

## Added

- **DLSS improvements** (DLSS page): one switch for cleaner DLSS when you move, mostly at dusk and at night. Its parts are in a fold below it and each works on its own. The switch is off by default; turning it on turns on all its parts. Works in flight, except DLSS auto exposure.
  - **Canopy frame and aircraft trails**: far fewer trails of copies behind canopy frames and aircraft when you turn your head, mostly at dusk and at night. About 0.3 ms per frame on an RTX 5090.
  - **Light and afterburner trails**: formation lights, navigation lights and afterburner flames move with their aircraft instead of staying behind as dots.
  - **Wing vapour trails**: wing vapour and LERX vortices move with the aircraft instead of smearing behind it.
  - **Cockpit glass trails**: the edges of the canopy and HUD glass move with the cockpit when you turn your head.
  - **DLSS auto exposure**: DLSS sets the exposure itself instead of taking it from DCS. Applies at the next mission.
- Checks says when DCS does not upscale with DLSS, which DLSS improvements need.

## Changed

- **Periphery DLSS preset** offers **M** again: fewer trails behind canopy frames, at a higher GPU cost than E or F.
- **Frame generation Fine-tune** is gone from the Framegen page: DLSS improvements removes the trails it was for.
- **DLSS improvements** no longer need Engine Optimizations, and also work on a monitor (the DLSS page then shows only them). The engine optimizations' in-flight key no longer switches them off.
- **Periphery and Focus DLSS presets** work without Engine Optimizations, and each one works on its own.
- **Pupil shift**, **eye-focus blur** and **G vision** can use the headset's own eye tracking on the Sboys route too, and **foveated frame generation** is available there.
- **CPU optimizations** work without Engine Optimizations.
- **Live mode:** turning on Pupil shift, Depth boost, eye-focus blur or G vision's eye tracking in flight now waits for the next launch when DCS was started without eye gaze for them (before, it was shown as live but could not apply).

## Fixed

- **A renamed `nvngx_dlss.dll`** (DLSS Super Resolution) is refused as the DLSS 5 runtime, with a message that says what the file is. Before, it was accepted and NVIDIA rejected every DLSS 5 frame (0xBAD00005) (#56).
  - The DLSS 5 diagnosis no longer says "Applied" when DLSS 5 stopped after repeated failures. For 0xBAD00005 it names the likely wrong file, and it shows the real version of the deployed file.
- **Crash at VR start** when the headset runtime or another OpenXR layer reported eye tracking that could not start. Quad Views now uses fixed focus instead.
- **Crash at start** when a DCS setting or the name of an OpenXR add-on contained a `%`.
- **DLSS improvements** keep working when the engine optimizations switch themselves off, for example after a DCS update. Before, they went off with them.
- **Custom IPD** stays when you turn Pupil shift or Depth boost off in flight.
- **Frame generation 2X/3X** no longer switches by itself when `ofxr_bridge.ini` is briefly held by another program, such as a virus scanner.
- **Engine module:**
  - When it cannot hook DCS, only the engine optimizations switch off. Pupil shift, Depth boost, colour, 3D audio and live changes keep working. An error inside the module switches it off for the flight instead of risking DCS.
  - DCS's own thread limit for preparing the scene comes back when the optimizations stop.
  - Its performance line no longer takes a snapshot of every process on the PC (a possible stutter source, #34).
  - The GPU readings come from the card DCS renders on, on PCs with more than one graphics adapter.
  - Rare crashes when a part stops or DCS exits were removed (Pupil shift, 3D audio, DLSS masks).

# 0.7.3 preview

## Compatibility

- Verified with **DCS World 2.9.32.30490** on Steam.

## Added

- **Off near the ground** for Depth boost. The boost fades out below a height you choose and comes back when you climb, so landings and taxiing look normal. It also works in flight.
- **Configured vs ran** on Help & support. A table shows what was set and what actually ran in the last flight, with a Copy button. The same table goes into the diagnostic package.
- **Video memory check.** Checks warns when frame generation or DLSS 5 is on with a card that has 16 GB or less, and suggests what to turn off first.
- **Other OpenXR add-ons are named.** OpenKneeboard and other harmless layers get a short note. OpenXR Toolkit and motion compensation get their own warnings. Unknown layers keep the general warning.
- **Launch in 2D**, next to Launch DCS. It starts DCS on the monitor with your own window, frame cap and vertical sync, and keeps your VR profile applied (also `DcsVr.Cli launch --2d`).

## Changed

- **Dual camera.** Stores under the wings, pods and the Apache monocle now follow the aircraft in every view. This works for any loadout. Stores that are jettisoned leave the aircraft.
  - Pausing or stopping the dual camera returns the world to normal at once, so the cockpit no longer jumps.
  - Far depth now uses the eye distance that Depth boost actually renders.
- **The diagnostic package** puts the important logs first. It adds DCS crash reports, Windows error reports, graphics driver resets and the other VR tools that were running. It shows its size and warns above GitHub's attachment limit.
- **Lighter app while you fly.**
  - In-flight changes no longer re-read about 300 MB of files.
  - The app window uses about 480 MB less video memory while DCS runs.
  - Status pages read only the new part of each log.
- **Pupil shift** reads its settings and writes its log away from DCS's render thread.
- **Launch DCS** passes `-w` when your Saved Games folder is not the default one.
- **CPU Boost** keeps the Pimax and Tobii services off the slower cores on Intel CPUs with mixed core types.
- **Engine page.** It shows the state of the CPU optimizations, and it names the engine parts that switch themselves off.

## Fixed

- **Windows user names with accents or other non-English letters** (for example José, Łukasz or a Chinese name). DCS could not load the OpenXR layers from that folder. That meant no Quad Views, Pupil shift or frame generation, and no error message. The layers now go to an ASCII folder under ProgramData that only you can change. Nothing changes for other users.
- **Motion smoothing check.** It reads Pimax Smart Smoothing correctly (#37).
- **Crash at start** when 3D headphone audio or "Update head tracking between frames" loads Pupil shift with Quad Views and another OpenXR layer, such as motion compensation, OpenXR Toolkit or OpenKneeboard (#43, #52, #54).
- **DCS that had already exited.** It no longer counts as running, for example while OpenKneeboard still held it (#49).
- **ReShade and other graphics add-ons** are named in Checks (#50).
- **Graphics cards** that were removed are no longer counted.
- **Shadow material hook** restored on DCS 2.9.32 (#45).
- **OpenXR startup** hardened, with clearer reasons when something is refused (#46).
- **Terrain prefetch fix** could slow distant terrain streaming at high altitude, which showed as water patches on the ground (#52). Its pause is now a real 1 ms, and a thread that is loading new terrain is no longer paused.
- **Engine timer cache** deferred until a feature needs it, which may help stutter with every part off (#34, #47).
- **Desktop Tobii pause** now works on Windows in any language.
- **Far depth with MSAA.** Far depth can't run while DCS uses MSAA, and the panel only said "waiting for engine". Checks now says so and asks for DLAA, DLSS or no anti-aliasing (#53).
  - The headset panel shows "Far depth: off with MSAA".
  - The same Checks warning names the color modes, Eye-focus blur and G vision, which MSAA also stops, and Depth boost's lighting.
- **Choppy mirrors with frame generation.** Checks points out DCS's mirrors drawn every other frame and suggests Mirrors every frame (#55).
- **DCS_server and DCS_updater** count as DCS running before files in DCS's folder are changed. An open DCS_server no longer blocks Launch DCS.
- **Experimental sound optimization** reads the sound lists on DCS's sound thread. This removes a rare possible crash.
- **In-flight changes with frame generation** reach the headset in under half a second (before: 1.6-2.8 s).
- **Helmet anchor** comes back after the dual camera restarts.
- **The diagnostic package** hides your Windows account ID, no longer hides today's date as a "serial number", and reads Windows events on Windows in any language.
- **Uninstall** also removes the ProgramData layer folder.
- **Frame generation** keeps showing frames when it leaves 1X while a frame is still being prepared. Before, the headset could get no new frame for up to about 150 ms in that moment.
- **Frame generation at 2X** keeps the headset fed when DCS is late with a frame: the last frame is shown again instead of no new frame for up to about 150 ms.

# 0.7.2 preview

## Compatibility

- Verified with **DCS World 2.9.32.30490** on Steam.
- The experimental terrain, ground-route and sound optimizations require matching Steam game binaries.

## Added

- Added five switches contributed by Rolln-dev under **Engine Optimizations → Experimental CPU optimizations**. Each is off by default and takes effect at the next DCS start.
  - Faster decompression for supported texture and model archives.
  - Faster terrain lookups.
  - Faster ground vehicle route searches.
  - Low-power frame pacing for supported AMD CPUs.
  - A 60 Hz cap on sound updates and less frequent checks for distant, silent sources. 3D headphone audio takes priority.

## Changed

- Shortened setting labels and descriptions across the app. Updated the User Guide to match.

## Fixed

- Fixed setup failing after the application folder was moved. Setup can recover missing program files at the new location.
- Preserved profiles for rollback after a moved installation is updated. Uninstall clears shortcuts and the Apps entry for the verified former location.
- Fixed cockpit reverb continuing after DCS audio was muted.
- Fixed HRTF filters being released too early during rapid profile changes or audio output switches.

# 0.7.1 preview


**DCS World 2.9.32.30490.** Updated the engine module and headphone audio for the [November DCS update](https://www.digitalcombatsimulator.com/en/news/changelog/release/2.9.32.30490/). Restored multi-threaded G-buffer recording, shadow texture handling and distant shadow caching on the new renderer.

**3D headphone audio.** Experimental and off by default. Hear directional sounds in VR or on a monitor, including sounds above and behind you. Radio and intercom keep their original mix. Start with the included KU100 profile, adjust for your head size or import your own SOFA measurement. **Cockpit space** adds short reflections shaped for your aircraft. Press **Alt+Shift+F6** in flight to compare.

**Cleaner NVIDIA frame generation.** Experimental and off by default. New **Fine-tune** controls address halos around aircraft, HUD stability against the sky and moving edges around the cockpit. **Keep distant aircraft whole** is also available and takes effect at the next DCS launch. Results vary by scene.

**AMD engine optimizations.** Multi-threading without driver support now defaults to Automatic, which enables it on AMD-only systems. Existing 0.7.0 profiles move to Automatic once. (#27)

**Ultraleap hand tracking.** Fixed a startup crash when Ultraleap, Quad Views and frame generation were installed together. Changes to the Ultraleap layer are applied when you next launch DCS. (#35)

**Launch and diagnostics.** Launch DCS and in-flight changes skip redundant file work. Diagnostic packages anonymize imported HRTF names. Pupil shift preserves the headset's display timing when eye tracking is unavailable.

Profiles that leave the new settings at their defaults can still open in 0.7.0.

# 0.7.0 preview

0.6.7 was never released, so everything it was going to bring is in 0.7 too.

**Foveated frame generation (experimental).** A new switch on the Frame generation page, off by default. The focus area and the rest of the view get their generated frames separately: less than half the GPU time for generated frames (3.9 instead of 9.75 ms on the test PC) and about 3 GB less video memory.
- The two are joined into one image before the headset gets it, so there is no line or flicker at the edge of the focus area (about 0.14 ms of GPU per frame).
- It helps most with a small focus area; with a very large one it can cost more than it saves.
- It needs bundled Quad Views, NVIDIA frame generation and the Pimax or Quest 3 VD route. It gets ready on the loading screen, which pauses once for half a second.

**Quest 3 through Virtual Desktop.** A new route in the top bar, **Quest 3 VD**, for a Meta Quest 3 streamed by Virtual Desktop (VDXR), contributed by @Mav87th in GitHub PR #29 and flown with an RTX 5070 Ti.
- Quad Views uses a fixed focus in the centre (the Quest 3 has no eye tracking), 55% × 75% of the view to start with, so the instruments stay sharp.
- Frame generation and the engine optimizations work as on the other routes; the features that follow your eyes are off.
- Refresh rate 72, 80, 90 or 120 Hz, as set in Virtual Desktop. Keep Synchronous Spacewarp off there; Checks reminds you.
- The route is new: DLSS 5 and foveated frame generation are offered but have had less testing on it, so feedback on GitHub is very welcome. **Read settings from this PC** finds the route when VDXR is the active OpenXR runtime.

**Hide the focus edge.** On by default, in the Focus area card of the Quad Views page, and it applies in flight. When you look somewhere else, the short flash at the edge of the focus area is much smaller.
- Its parts are under **Fine-tune**: Smooth small moves (eye jumps are never delayed), Soft focus edge, Fade in, Steady periphery through eye jumps, and Match brightness (and color) at the edge. Fade in and the matching need foveated frame generation.
- With DLSS 5, Local tone 0 removes most of what is left, at the cost of some local contrast.

**Eye-tracking options from @Heartbreak-1 (GitHub PR #26).**
- **Soft focus edge** (experimental, off by default; under Hide the focus edge > Fine-tune): in the edge band the focus area first drops to the periphery's resolution, then fades out, so the ring around where you look is harder to see. It works with foveated frame generation too.
- **Stay ahead until your eyes land** (experimental, on by default): during a fast eye movement the focus area stays ahead of your eyes until they land.
- **Slide back when tracking is lost** (experimental, on by default): when the eye tracker loses your eyes for more than a moment, the focus area slides to the centre over 150 ms instead of jumping.
- These two join Focus ahead of fast eye movements and Steady focus while looking in a new **Eye-tracking options** fold. All four work with frame generation.

**Go back to the previous version.** If an update gives you trouble, **Go back** (Help & support, under Updates) puts DCS back to stock, installs the version you had before from its own signed setup, and restarts.
- Your settings return to how they were in that version; the ones you changed since are kept in `%LOCALAPPDATA%\DcsControl\versions`, and presets saved since come back when you update again.
- One step back only, and not to versions before 0.6.3. The update you left is not offered again on its own; **Check now** still shows it.
- From 0.7 on, the previous setup stays on your PC for a month. Going back to 0.6.6 or earlier downloads its setup again.
- An earlier version cannot open a profile or preset saved by 0.7. Go back gives it the copy taken when 0.7 was installed, or its defaults. A file exported from 0.7 cannot be imported into an earlier version.

**Less CPU from the terrain prefetch fix.** With the fix on, DCS's terrain threads could spin on the skipped calls. A thread that keeps hitting skips now pauses for 1 ms every 600 of them; the render thread never does. In the release test flights (Germany and Caucasus, with and without ATMOSX) the render thread was 6 to 11% faster instead of up to 18% slower, and DCS used about 45% less CPU.

**Smooth mouse cursor works in the cockpit.** It rarely found DCS's yellow cockpit cursor, so generated frames still showed it faded between two places. It now follows the mouse to find it. It works with foveated frame generation too.

**Pimax's Quad View presets with bundled Quad Views.** With Focus area values on *From Pimax Play* and Pimax Play on a preset (Performance, Balanced, Quality or Extreme), bundled Quad Views now renders that preset at its centre and peripheral resolution. Before, a preset fell back to the profile's own values.
- Eye tracked: 27% × 30% of the view (Performance), 31% × 32% (Balanced), 33% × 33% (Quality), 39% × 33% (Extreme). Fixed focus: 46% × 45% for all four. The eye-tracked sizes come from Pimax's runtime logs and have not been checked in a worn headset yet.
- If Pimax Play is on a preset, the first Launch DCS after the update writes the new values and says so. With Custom nothing changes.
- The Quad Views page, the Coverage preview and the Overview show the focus size in percent of the view.

**Vertical offset for the focus area (GitHub #24, requested by @jeffgreenhut).** With Focus area values on *Set here*, **Vertical offset** moves the focus area below (negative) or above where you look. About -10 to -20 keeps the gauges sharp while you look outside. It uses Pimax Play's scale (100 is a quarter of the view's height).

**A stuck DCS shows on every page (GitHub #21).** The status at the top of every page says **DCS has no window**, **DCS is not responding** or **DCS has crashed** (its crash window is still open), with **End DCS** next to it. End DCS also works on a DCS running with administrator rights: it asks Windows once.

**GPU savings on the Engine Optimizations page.** A new fold with Faster terrain and shader paths, Cache distant shadows and two new experimental switches, both off by default:
- **Skip hidden water**: DCS skips its water work for an eye that sees no water. When water comes into view it can appear a few frames late.
- **Skip unused effects**: skips water shading that changes nothing, and the heat-haze passes when nothing is hot. Same image, small saving (about 0.2 ms over open sea).
- **Faster terrain and shader paths** stays on and gives the same image. It can now be turned off, to rule a problem like GitHub #28 in or out.

**Lighter pages.** Each card shows its main settings; the rest are in folds whose closed line says what is set ("14 of 14 on", "Defaults"). Texts are shorter and plainer on every page, and experimental settings carry an **EXPERIMENTAL** tag.

**Both eyes at once (experimental).** Off by default, under Advanced on the Frame generation page. Each eye's generated frame is made on its own GPU queue, so it is ready about 1 ms sooner, with the same image. It has had less testing than the rest.

**Match brightness for DLSS 5.** Off by default, in Advanced image controls on the DLSS page. It keeps the DLSS 5 area as bright as the view around it. In a test flight the darker disc some setups show became much fainter but did not go away.

**Shaders are prepared with one thread while you fly.** After a DCS or app update the engine module prepares its shaders again: now with one thread in flight and all of them in the main menu and on loading screens. The engine's test suite pauses it while it measures.

**More settings apply in flight.** With Live on: Hide the focus edge and its parts (not Soft focus edge), the four eye-tracking options, Far depth's strength and key, the headset panel's position, the FPS and VRAM counters, Faster terrain and shader paths, Skip hidden water and Skip unused effects. Another Focus or Periphery DLSS preset is used from the next mission start. The Quad Views settings, Far depth and the headset panel apply live once the profile has been launched from 0.7.

**Fewer requirements.**
- **Sharp HUD** no longer needs Depth boost.
- Sharp HUD, **Far depth** and frame generation's use of DCS's cockpit outline, depth and motion also work with Engine Optimizations off. The engine module is then installed for them alone, with none of the optimizations running.
- **Pupil shift** and **Eye-focus blur** also work on Pimax with a fixed focus area or without Quad Views, from the headset's own eye tracking. Not flown yet.
- Eye-focus blur is off in DCS's main menu.

**Fewer options.**
- **Free unused DLSS memory** is gone: on DCS 2.9.31 it frees nothing. A profile that has it still loads.
- Settings for working on DCS Control itself are hidden: Turbo mode, the Alternative Quad Views provider, DLSS 5's Depth convention and Motion scale, the terrain prefetch fix's Observe choice and the Engine page's Developer options. A profile with one of them changed loads it at its safe value.
- **Periphery DLSS preset** offers Off, E and F. A profile saved with K or M uses E.

**Fixes:**
- End DCS: a DCS running with administrator rights is no longer taken for "not responding", and End DCS says why if you decline Windows' prompt (GitHub #21, reported by @whitedear).
- A crashed DCS no longer counts as running and keeps the app waiting. A DCS without a window is pointed out after a minute, so one that is only slow to close is left alone. End DCS only looks at DCS in your own Windows session.
- The GPU-bound guard no longer takes a steady frame rate near half or a third of the refresh rate for a frame-rate cap (GitHub #27, reported by @deamonesque). A guard step taken without a measured gain is undone when a mission loads, you change slot or the mission ends.
- With Smoothness buffer on, a short run of heavy frames (opening the F10 map) could hold DCS at about 41 FPS instead of 45 for up to a minute. Frame generation now recovers at once.
- Adaptive frame generation leaves 3× sooner when 2× would hold (Balanced and Prefer refresh rate).
- The engine's test suite no longer stops at once on a headset without quad views. It compares whole frames there, and the report says so (GitHub #32, reported by @Mav87th).
- AltGr+Shift+F11 works as the in-flight switch, and AltGr no longer counts as Ctrl+Alt (GitHub #32).
- Diagnostic package: a PC named after its user ("JOHN-PC") shows as `<pc>`, not `<user>-PC` (GitHub #31, reported by @Mav87th).
- Diagnostic package: the headset serial number is also removed where a log writes it right next to other letters.
- With FidelityFX frame generation, a damaged optical flow value no longer blocks Launch DCS with a link to a setting you can't see: those checks apply only to NVIDIA frame generation.
- Launch DCS after setting a live change back now says "settings changed live are set back", instead of a reason that read like an app update.
- The DLSS page and the guide say plainly that NVIDIA does not offer `nvngx_dlssnr.dll` on its own and that DCS Control cannot provide it. With a patched copy on an RTX 50 card, the page says to use NVIDIA's original file (GitHub #33, reported by @Mav87th).
- For developers: the OFXR build script works with CMake 4.3 (GitHub #30, reported by @Mav87th).
- With DLSS 5 (Cheeky) hooked into DCS's DLSS first, the Focus and Periphery DLSS presets could stay at DCS's own preset. Both work now.
- Cheeky no longer starts in the helper processes of DCS's built-in browser.
- After an update, Launch DCS installs the new component files even when your settings are unchanged.
- After a DCS update, Status in DCS on the Engine page says when some frame timing helpers are off because this DCS version has not been checked yet.
- Checks: a new **DCS version** line names the parts that did not recognise the DCS build at the last start. The HUD after DLSS check names the autoexec.cfg of the Saved Games folder you use (DCS.openbeta too).
- On the Quest 3 VD route, Pimax's logs and Pimax Play's version are no longer read, and leaving the route gives back the focus values you had before.
- Back to stock DCS also removes the engine module's new 0.7 log files, and keeps a DCS setting you changed yourself after DCS Control set it (Max FPS, for example).
- If DCS Control's record of the files it changed is damaged or deleted, it uses its last good copy. If both are damaged, the Stock DCS page says so, and Back to stock DCS removes only DCS Control's own files. After going back and forth with 0.6.6, an outdated copy of the record is no longer used.
- A backup that went missing (quarantined by an antivirus, for example) can no longer cost the newer original of another program's file, such as ReShade's dxgi.dll.
- Uninstalling the ZIP version puts DCS back to stock first, and stops with a clear message if it can't. The setup's uninstaller also offers Back to stock DCS when DCS Control's files are in DCS without a record. Uninstalling also removes the setups kept for Go back.
- Importing a profile or preset no longer turns on Developer options or their file paths unless your current profile has them. Developer files on a network share are refused.
- Diagnostics: the text report is cleaned like the package. Steam IDs, headset serial numbers and network and MAC addresses are removed. The package includes DLSS 5's crash log.
- Without DLSS 5, the color modes no longer show DCS's own tone map in a view for a frame now and then, and Skip unused effects works there too.
- Skip unused effects could drop the heat haze while something hot was drawn, and Skip hidden water could lose some of DCS's uploads in rare frames.
- Far depth: turning it off while DCS is busy can no longer crash Quad Views (rare).
- Other hardware: CPU Boost no longer lists headset services as moving on CPUs too small to move them, and Move VR runtime is for the Pimax route only. DLSS 5 says when NVIDIA's original file cannot run on an RTX 20-40 card. Read settings from this PC tells Index, Varjo, Reverb and Meta users to choose Optimizations only.
- A long preset name copied in by hand no longer breaks the app's pages.
- DLSS 5's crash and runtime logs are rotated, so a real crash is still logged after a long session. DCS Control's modules load Windows DLLs only from System32.
- The terrain prefetch fix's spin cap also works when the engine's pass timing is not running (for example on AMD graphics without D3D11 command lists).
- Foveated frame generation: the width of the focus area's soft edge can be set in Quad Views' settings file (`dcsvr_two_layers_opaque_ramp`) and changes in flight.

---

Versions 0.2.1 to 0.6.6: [archive/RELEASE_NOTES_0.2-0.6.md](archive/RELEASE_NOTES_0.2-0.6.md).
