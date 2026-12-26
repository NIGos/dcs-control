# 0.8.2 preview

City lights, stars and sun glare fixed with Quad Views, better DLSS 5 colors, and the VR features on more headsets.

## New

- **Light fixes:** city lights, stars and sun glare look the same inside and outside the Quad Views focus area. This fixes a
  DCS bug: outside the focus area, city lights were too bright and stars too large, and sun glare was cut off at its edge. On by
  default, under Color and vision. With Pimax's own Quad Views, stars come much closer in size but do not match fully.
- **Compare** shows city lights and stars with the fix off and on, in one picture with a slider.
- **SteamVR headset:** Quad Views, frame generation and DLSS 5 for the Bigscreen Beyond, Valve Index, HTC Vive,
  PlayStation VR2 and other SteamVR headsets. **Experimental.**
- **Meta Quest (Link):** the same for a Quest or Rift with the Link cable or Air Link. **Experimental.**
- **DLSS 5 model:** with version 310.9 of the DLSS 5 file you can now choose **Original**, the model of version 310.8.
  **Faster**, the default, is the model 310.9 already used and takes about 40 to 45% less GPU time than Original.
- **Low-memory frame generation:** up to about 2 GB less video memory for a little more GPU time, with the same picture. Off by
  default, under Flight helpers.
- **Unload the menu hangar:** removes DCS's VR menu hangar while you fly and brings it back after the mission. No DCS file is
  changed. Off by default, under Flight helpers.
- **Fast head-turn compensation:** fewer black edges when you turn your head quickly. Under Picture, off by default.
- **Move focus with head angle:** the fixed focus area shifts as you turn or tilt your head. For a Quest 3, a
  Quest with Link and SteamVR headsets, off by default, under Quad Views, Advanced (GitHub #84).
- **From Pimax Play** also takes over the position of your focus area: Vertical Offset, and Fine (Detail) sliders that differ
  from side to side.
- **Digitally signed setup:** Windows shows who made it instead of an unknown publisher.
- **User manual in the app:** open it on the Help page, or click the **?** next to a page's title to read about that page.
- **Checks** warns about three Pimax settings: GPU upscaling on top of DLSS, Center Rendering on top of Quad Views in SteamVR,
  and the half refresh rate lock.
- **Pimax through SteamVR** uses Sboys 1.3.1, which fixes black screens, a few crashes and the older Pimax P2 headsets. To
  update, press **Download and verify**, then **Install driver** in the Sboys tool.
- The app tells you when DLSS is off in DCS, when MSAA in DCS stops Helmet symbols and Sharp HUD, when the focus area is very
  large, and when no gaze arrived from the eye tracker.
- Quad Views uses about 40 MB less video memory.
- Diagnostic packages show long stalls in DCS, whether the headset panel was loaded, and which known tools run as administrator.

## Fixed

**Frame generation:**

- With Pimax native Quad Views, generated frames had wrong cockpit edges in the right eye's focus area, and helmet symbols
  and Sharp HUD in the wrong place.
- With Pimax native Quad Views, crew menus such as George's in the AH-64D could appear a second time and follow your eyes.
- After a hitch, the world could stay slightly ahead of or behind your head for up to 30 seconds, mostly on **Auto** with
  a Pimax.
- With **Helmet symbols** on **Best**, symbols were doubled away from the middle of very large focus images, mostly with
  Pimax native Quad Views.
- The black rim of the AH-64D's monocle broke into blocks when you turned your head.
- Changing a setting in flight turned off some picture improvements until DCS was restarted.
- Changing **Motion resolution** or **Motion in both directions** in flight could freeze the picture.
- Frame generation paused for a second whenever a kneeboard or another overlay opened.
- The **Smoothness buffer** switched itself off while a kneeboard or panel was open.
- Fixed 2× and 3× could lose their rhythm after a missed frame on SteamVR and Virtual Desktop.
- Foveated frame generation at a fixed 2× could leave out many generated frames while the graphics card was at its limit.
- On SteamVR, frame generation missed SteamVR's own timing when SteamVR's folder has letters such as ü, or your Windows user
  name has letters such as Ł or Cyrillic ones.
- Foveated frame generation drew the right eye too soft when its image is larger than the left one.
- Changing a setting could show one black frame, the headset panel could show an old picture, and the smooth mouse cursor
  came back late after a pause.
- On RTX 20 cards, NVIDIA frame generation could turn to FidelityFX when **Motion resolution** was too large for the card. It
  now uses the next lower one that fits.
- The headset panel said frames were not generated while DCS held the full frame rate by itself.

**DLSS 5:**

- With DLSS 5 or Foveated Super Resolution, F8 and the Far depth key (Alt+Shift+F8) opened a settings window that took the
  mouse and keyboard away from DCS. Without Quad Views, Alt+Shift+. and Alt+Shift+/ switched the two features off. That
  window and those two keys are gone.
- With Quad Views, DLSS 5 paused while the SteamVR dashboard or a headset menu was open.
- Bright colors lost their hue: the sky turned pale and greenish, and green HUD symbols turned white.
- The picture was less steady at dusk and at night.
- Without Quad Views, the sharp area stopped following your eyes from the second mission on, until DCS was closed.
- Without Quad Views, changes made in flight were shown as applied but did nothing. The DLSS 5 key and **Match brightness** now
  work there too.

**Quad Views and picture:**

- The sharp area sat about 4 degrees too far outward in each eye, tracked or fixed. A **Horizontal position** you set yourself
  is converted once, so your focus area stays where you put it.
- With Pimax Play in Fine (Detail) mode, or after switching between Quick and Fine, a small focus area became a very large one
  (GitHub #85). The size is corrected at the next launch. If that would make your focus area larger, you keep yours.
- With eyes of different image sizes, as with a lens offset in Pimax Play, the two eyes got different focus areas, and Far
  depth and several performance options did nothing (GitHub #78).
- Several performance options did nothing with a very large focus area, or with a small one such as Pimax Play's
  **Performance** preset. The DLSS presets for focus and periphery did nothing with that small one, or with a DCS
  **Pixel Density** other than 1.
- With frame generation, Far depth could drop out for moments in fast head turns.
- With Quad Views, **Fix canopy and aircraft trails** on **Low light only** could switch on and off at dusk with where you
  looked. It now goes by the brightness of the whole view.
- **Leave out empty terrain items** cost frame time in flight. It now works only while you stand, taxi or hover.
- **Cull hidden distant trees** kept turning itself on and off on slower graphics cards.
- Light glare and night blur did not work at very high resolutions (more than 2560 pixels per view).
- Sharp HUD could be missing when your headset's forward was far from the cockpit's, or cut after you centered the view.
- **G vision** went on darkening while DCS was paused.
- With **Enhanced** colors, the picture could stay too dark for some seconds after a mission restart.
- After a jump into another aircraft, your own aircraft was drawn at the wrong depth.
- After a DCS update that does not fit them, Depth boost and Color mode now switch off and say so.
- The focus area could jump for a moment after a faulty reading from the eye tracker.
- The picture and the focus area did not follow when the headset changed its field of view while DCS ran.
- When video memory ran out for a moment, the picture in the headset could freeze until DCS was restarted, or DCS could
  close.
- Turbo mode could freeze DCS for a second or hang it.
- DCS could hang at the start while the headset was not tracked yet, and freeze or not close when the headset software
  stopped answering.
- With Pimax native Quad Views, the app did not notice when Quad View was turned off on a game's page in Pimax Play.

**Video memory:**

- On AMD graphics cards, the multi-threaded shadows and G-buffer took up to about 1 GB of video memory. They now take far
  less (GitHub #92).
- Foveated Super Resolution without DLSS 5 kept some of its video memory after each mission until DCS was closed.
- Foveated frame generation could use more video memory for the rest of the flight after one late image.
- When the headset software gave no more image buffers, frame generation could keep the video memory it had already taken.

**App:**

- DCS could close or lose its picture with some overlays, recorders and mods.
- The setup could fail at its last step when your Windows account name has letters such as Ł or Cyrillic ones: no working
  shortcuts, and no entry in Settings → Apps.
- With AltGr, or with another window in front of DCS, some in-flight keys did nothing. A key with Shift and Ctrl or Alt now
  always works, a simpler key such as Home only while DCS is in front.
- DCS Control's window could stay blank until you opened the app again. It now comes back by itself.
- The **Live** tag was wrong for some headsets and setups, and a new key set in flight said it waits for the next launch.
- Changes that wait for the next launch disappeared from the list while you fly.
- Greyed-out settings did not always name what is missing.
- Pupil shift, Depth boost and 3D audio stayed off when you switched them on in the app after turning them off with their key.
- **Last flight** left out some time in Native, and judged the frame rate as if every headset ran at 90 Hz.
- In a long flight, the Engine page and Checks forgot a part that had turned itself off early on.
- Home's video memory line stayed after you closed the programs it names.
- In-flight keys were shown with the names of a US keyboard.
- The Steam edition started without your profile when you had chosen DCS through a link to its folder.
- With **Optimizations only**, In flight showed settings that do nothing there.
- **Go back** did not work after a setup that was interrupted at the very end and run again.
- Home did not say that the headset panel is missing when DCS was started without **Launch DCS** (GitHub #90).
- **Back to stock DCS** could leave a changed DCS setting behind after an interrupted launch, or not put your own `dxgi.dll`
  (ReShade) back when the file was in use.
- In some Windows languages, such as Finnish, Thai or Arabic, the app could not tell how DCS was last started. VR add-ons said
  the wrong thing about Ultraleap, OpenXR Toolkit and a frame generation layer of your own.
- After updating from a version before 0.5.0, or straight from 0.5.8, your profile could be replaced by the default settings.
- A preset with a setting listed under To fix could not be opened again.
- Guided setup, **Read settings from this PC** and a change of headset could replace your focus settings with another headset's.
- After a crash that DCS caught itself, **Last flight** said that DCS had closed normally.
- After a DCS update, the app did not always say which engine optimizations were off.
- Choosing **Fixed** focus, or turning Quad Views off, for the next flight also changed the one you were flying.
- Installing right after closing DCS could fail while CPU Boost was still putting its changes back.
- Diagnostic packages could contain a long PC name, or a Windows user name with accents.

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

# 0.6.6 preview

**Fixes:**
- With Pimax native Quad Views, the headset panel followed your gaze and was smaller (GitHub #22). It is back in its corner, the same size as with Bundled Quad Views.
- A DCS that was ended from Task Manager but stayed in the background kept the app waiting, and only a restart of the PC helped (GitHub #21). When DCS has no window, or has not responded for several minutes, the Overview now says so and offers **End DCS**.
- With frame generation on **Auto** and **Smoothness buffer** off, DCS could stay at a third of the refresh rate (30 FPS at 90 Hz) in scenes where it can hold half, and drop to a quarter (22.5 FPS) with Pimax native Quad Views (GitHub #23). Auto now returns to half the refresh rate when the load allows. With Pimax native Quad Views it holds a steady third, and the Checks suggest turning Smoothness buffer on, which holds half in most scenes.
- When an update fails, the setup now says why instead of showing a technical line. An update that was interrupted half-way is noticed the next time DCS Control starts, and files left behind by an interrupted setup are cleaned up.

# 0.6.5 preview

**A new interface.** The window has two columns instead of three. The left rail names every page and shows which features are on. The top bar holds how you fly (Pimax, Sboys, Optimizations only), the status in one line and **Launch DCS**; the arrow next to it opens **Review files**, **Apply without launching** and **Back to stock DCS**. The feature switches moved to the Overview, under **What runs**. Colors now mean one thing each: orange is the main action and the current choice, green is working, yellow is a warning or an experimental setting.

**Presets.** A new **Presets** page keeps named copies of all your settings: one for day flying, one for night, one for a heavy mission. Save the current settings under a name, then **Use**, **Rename**, **Duplicate** or **Delete** each preset from its card, which also says what it runs and when it last changed. The **Preset** button on the Overview switches between them without leaving the page. Every change you make is saved as you make it, into the active preset too, so there is no Save button. **Import from a file** and **Export to a file** (before: Load and Save as) are on the Presets page.

**Lighter pages.** Each setting shows one sentence; the rest is behind **More**. Controls take only the room they need, and a setting that cannot be changed now says only why.

**Move the headset panel.** A new **Position** setting on the Keys & headset panel page puts the in-headset panel in any corner of your view (upper right, as before, by default).

**Renamed pages.** *Framegen* is now **Frame generation** and *In flight* is **Keys & headset panel**. Nothing moved inside them.

**Free unused DLSS memory is on by default.** DCS leaves an unused copy of DLSS in video memory after every mission load, about 0.7–1.4 GB each time; Engine Optimizations now free it unless you turned the setting off. Profiles saved with it off keep it off.

**Fixes:**
- With Ultraleap hand tracking installed, the bundled Quad Views rendered only two views (GitHub #20). For the DCS that Launch DCS starts, Ultraleap's layer is now loaded below Quad Views; other games and the Windows registration are not touched. Not tested with an Ultraleap here.
- Quad Views **Turbo mode** is now off while frame generation is on: together, on the Pimax route, DCS could drop to a few FPS with an idle GPU. Your Turbo choice is kept and comes back when frame generation is off.
- The diagnostic package now includes the Quad Views layer's own log.

# 0.6.4 preview

**Engine Optimizations warm up faster and keep their shader cache.** The shader variants the engine prepares after a load are now compiled on up to 4 background threads (about half the time on the test PC). They are kept in DCS Control's own folder, so **Back to stock DCS** and updates no longer throw them away. From the main menu on, variants made stale by a DCS update are prepared again before you fly.

**See the warm-up.** The headset panel shows "Engine Opt.: warming up 60%". While DCS runs, the DCS Engine page shows the progress and the size of the shader cache, with a **Clear cache** button. Two new options: *Prepare shaders in the main menu* and *Compile threads*.

**Last flight says what the engine did.** The Overview's Last flight card has an **Engine Optimizations** row: how many were on, any that turned themselves off for safety, the time they were off from the in-flight key, and the warm-up time.

**Only when needed: Stop generating.** A new choice under Only when needed decides how readily frame generation steps back to plain frames when DCS keeps up: Steady (the rule of 0.6.3), Balanced (the new default) or Prefer refresh rate. On a scene that just holds 90 FPS with frame generation off, Balanced and Prefer refresh rate showed DCS's own 90 FPS most of the time in every test flight, where Steady stayed at 45. The Last flight card says why frames stayed generated (DCS's frame time against the limit). After a failed attempt at plain frames it no longer drops to 3×.

**Fixes:**
- Pimax Quad View presets (Performance, Balanced, Quality, Extreme) are now recognised. Pimax does not save their values, and DCS Control read the leftover Custom values instead: a far too large focus area and about half the FPS. It now uses the profile's own focus values and says so.
- DCS no longer risks staying open after you quit because of two engine threads.
- The requirements now say what changes on AMD Radeon cards: the multi-threaded shadows and G-buffer usually stay off there. On AMD (or when the module finds no driver command lists) the DCS Engine page offers **Multi-threaded shadows and G-buffer without driver support**, off by default: it runs them on lists Windows emulates, with a smaller gain than on NVIDIA. Not yet tested on Radeon.
- Checks no longer warns about NVIDIA's *Threaded optimization* Off: a live test (RTX 5090) showed it does not take the driver's command lists away. MFAA On still does, and Checks still warns about it.

# 0.6.3 preview

**Install this version by hand, just this once.** DCS Control has a new release signing key. From 0.6.2 or earlier, the in-app **Install** button refuses this update ("the signature does not match DCS Control's release key") and installs nothing; that's expected. Download `DcsControl-0.6.3-preview-Setup.exe` from the Releases page and run it: your settings and profiles are kept. From 0.6.3 on, updates install from the app again.

**Back to stock DCS also after a lost record.** The record of what DCS Control changed lives in `%LOCALAPPDATA%\DcsControl`. When it was lost (Windows reinstalled, a cleaning tool), the DLSS 5 loader stayed in DCS's `bin` and kept running even from Steam, and Back to stock DCS found nothing to undo. DCS Control now recognises its own files in DCS by their exact bytes (every version it ever shipped), lists them on the Stock DCS page, warns on Checks, includes them in the diagnostic package, and Back to stock DCS (also from the uninstaller) removes them; a `dxgi.dll` of your own that was chained as `dxgi2.dll` gets its name back. Files you installed yourself (Cheeky, ReShade, other mods) are never touched: Cheeky's loader and stereo runtime are byte-identical to its public release, so they count as DCS Control's only next to a runtime it built or the small `DcsControl.txt` mark it now writes beside them. A Cheeky you installed by hand under a DCS Control profile is backed up and comes back with Back to stock DCS.

**User Manual (PDF).** A printable manual is now attached to the release: a three-page Quick Start, every page of the app with numbered screenshots, the Engine Optimizations explained one by one, and troubleshooting.

**Fixes:**
- The status line no longer stays on "Close DCS to apply changes…" after DCS closes, and an error from before the flight no longer hides Live mode's messages while you fly. The DCS row and the "DCS is closed" check follow DCS starting and closing without a new scan.
- The setup, update and uninstall no longer stop on PCs with an older Microsoft C++ runtime (version text like "14.29.30139.0 built by: …").
- Launching again within 30 seconds of closing DCS starts that flight's own CPU Boost with the new profile, instead of the last flight's helper carrying on with the old settings.
- Programs an earlier flight closed for Free VRAM are reopened after the next flight, not while DCS is loading.
- Choosing another DCS.exe (a release and an open beta) also picks that install's own Saved Games folder.
- The Engine page's status refresh no longer freezes the window while Launch, Apply or Back to stock DCS is working.
- The headset panel shows the frame generation multiplier frames really use with Only when needed (1x, 2x or 3x, over the last second): it said "2x" while frames went out at 3x.
- Eye tracking on Pimax setups that report the gaze direction reversed (seen on a Crystal Super) works again: Pupil shift and the headset panel read it as a gaze behind your head and showed "no gaze".
- Range messages show "0.1", not "0,1", on Windows set to a language with a decimal comma.
- The setup and package import install exactly the bytes they verified, and the setup keeps its own file locked while it runs.
- **Updates no longer pile up copies of older versions.** Each update kept a full copy of the version before it (about 180 MB) in the install's `.installer` folder, forever. Now an update keeps one record of the installed files and no copies, leaves files that did not change as they are, and the first update to this version clears the copies earlier ones left. Uninstalling still removes everything the app installed.

# 0.6.2 preview

**Live changes while DCS runs.** Settings tagged **LIVE** now apply in about a second while you fly, without restarting DCS: Engine Optimizations (now also the Model allocator, and Diagnostic hooks when turned on), Visual realism, Pupil shift and Depth boost, Quad Views sharpening, edge blending and periphery stability, optical flow resolution and bidirectional flow of NVIDIA frame generation, and the DLSS 5 tuning. DLSS 5 style and intensity changes and optical flow changes give a short hitch. Optical flow quality waits for the next launch: changing it in flight froze DCS for several seconds. Everything else waits for the next launch, and the status line says which. The **Live** switch in the right panel turns it off. Quad Views, frame generation and DLSS 5 apply live once this version has launched the profile.

**Only when needed sets the frame limit for you.** Frame generation only when needed works only when DCS may render the full refresh rate. With the DCS frame limit on *Keep*, DCS Control now sets it to the refresh rate while Only when needed is on, so frames are no longer generated all the time because of a lower limit left in DCS. A *Custom* or *300 FPS* limit stays as you chose it; DCS's own value is backed up and comes back with Back to stock DCS.

**DCS 2.9.31 ready.** Engine Optimizations and the Depth boost cockpit symbols were checked against DCS 2.9.31.29434 and updated where DCS moved code; 2.9.30 keeps working. On a DCS version it does not know, a part that depends on exact DCS code switches itself off instead of risking a crash. After a DCS update, the first launch rebuilds DCS's shader cache and takes longer.

**ReShade.** Engine Optimizations recognise ReShade's graphics wrapper: they log it, keep one optimization off that could disturb ReShade's own drawing, and no longer risk a rare crash when two threads update ReShade's tables at once. If ReShade does not load with DLSS 5 on, choose *Keep it working* when Launch DCS asks about another program's dxgi.dll.

**Fixes:** Last flight no longer reports DCS as still open after a normal exit on DCS 2.9.30 and later; the Live status line names exactly the settings that wait.

# 0.6.1 preview

**NVIDIA's newer DLSS 5 runtime (310.9).** DCS Control now also accepts `nvngx_dlssnr.dll` version 310.9, NVIDIA's newer and faster DLSS 5 model (it first shipped with NBA 2K27). It keeps 310.8's interface, so nothing else changes: select it with Browse on the DLSS page, and switch back the same way. 310.8 stays the version tested most; 310.9 has not been flown much with DCS yet, so compare the two in your own flights (the DLSS 5 key toggles it to check the image). As before, only NVIDIA-signed files, or NVIDIA's file patched for RTX 20, 30 and 40 cards, are accepted.

**UI rework.** The same settings and the same behaviour, easier to find and to read:
- **Clearer menu.** The left rail is grouped into *Every pilot*, *VR*, *Before you fly* and *If something goes wrong*. **Troubleshooting** is now **Help & support** (the diagnostic package, the text report, what the headset panel messages mean and app updates), **OSD** is now **In flight** (every in-flight key and the headset panel), and the **DLSS 5** page is now **DLSS** (the feature is still DLSS 5).
- **Keyboard:** Ctrl+1 to Ctrl+0 open the pages, **Ctrl+Shift+C** opens Checks, Ctrl+K finds a setting.
- **Greyed-out settings say why**, under their name, often with a button to the setting they wait for.
- **Getting started:** **Guided setup** is on the Overview (and on DCS & headset); **Detect my setup** is now **Read settings from this PC** on the DCS & headset page. Guided setup uses the same words as Checks: *Must fix* and *Check yourself*.
- **Tidier pages:** the Overview says whether you are ready to fly and what the next launch runs; Framegen has the frame limit next to Image quality and one Diagnostics fold; Quad Views has its own Sharpness card; Perception and Visual realism show what each feature still needs, with a button to fix it; in-flight keys have a **Default** button; CPU Boost shows the flight helpers first; Checks has its own **Review files** button.
- In the right panel, **Load…** and **Save as…** sit next to the profile name.
- **More compact:** short choices are buttons instead of drop-down lists, runs of switches sit in one compact list, closed folds show their current value, long help texts keep one line with **More** for the details (warnings and requirements always stay visible), and program lists fold into one summary line.
- **Coverage preview to scale:** one eye's view with the focus area at its real size and shape, and a grid that is finer where the image is sharper.
- **Color fine-tuning** shows only for the color mode you chose, and brightness is in stops, explained in plain words (+1 is twice as bright).

**Fix:** building DCS Control from its sources on Windows no longer depends on how Git checks out line endings.

# 0.6.0 preview

**Frame generation only when needed** (on by default, with Generated frames on Auto). DCS now renders at your headset's full refresh rate, and frames are generated only while DCS falls behind. While DCS keeps up, its own frames go straight to the headset: no added latency and no generated-frame artifacts. When it can't keep up, Auto 2×/3× takes over, and it switches back once there is headroom again. It needs the DCS frame limit at **Match refresh** (90 FPS at 90 Hz); Checks tells you when your limit is lower. The Last flight summary shows how much of the flight needed no generated frames.

**Steadier frame generation.** Auto no longer jumps back and forth between 2× and 3×. In 2×, the Smoothness buffer now really holds its extra frame in DCS (before, it didn't): far fewer late frames, for the one refresh of latency (about 11 ms at 90 Hz) the buffer always had. The frame-generation log no longer slows DCS's render thread. Leaving the F10 map and changes of refresh rate are handled more smoothly.

**Cleaner nights in VR.** DCS's nights in the headset had greyish, raised blacks and visible banding in dark skies. With **Color mode** on *Fix* or *Enhanced* (Visual realism page), blacks are black again and a fine dither makes the banding much less visible. Color mode is off by default, so turn it on to get this.

**Visual realism** (new page, everything off by default):
- **Color mode** (with an optional in-flight key; Alt+Shift+F9 is free): *Fix* corrects DCS's VR color faults (greyish blacks, a brightness step in the left eye); *Enhanced* adds richer, filmic color and eyes that adapt to light and dark.
- **Panel color correction** for the Crystal Super's wide-gamut panels, which make DCS's colors look over-saturated.
- **Night vision**: at night, dim areas lose color as your eyes do in moonlight; lights, instruments and the HUD keep theirs.
- **Light glare**: a soft halo around the sun, landing lights, strobes, fires and afterburners.
- **Eye-focus blur** (EXPERIMENTAL): what is nearer or farther than where you look goes slightly soft, and turns sharp the moment your eyes move. Needs Quad Views with eye tracking.
- **Realistic G vision loss**: grey-out, tunnel vision and blackout under G, centered on your gaze, without doubling DCS's own G effect.

Each costs about 0.04 to 0.18 ms of GPU time. They run for VR flights. They were built and tested offline and have not been flown much in a headset yet: try them one at a time and tell us what you see.

**Sharp HUD** (EXPERIMENTAL, Framegen page, off by default): HUD and helmet symbols no longer smear in generated frames; they move at DCS's own HUD rate (about 20 times a second). Needs Depth boost; costs about 0.15 ms of GPU and 160 MB of video memory.

**DLSS presets** (DLSS 5 page): **Focus DLSS preset** picks the DLSS model for the sharp focus area (K, L, M or E). **Periphery DLSS preset** (off by default) uses a lighter model outside the focus area: about 0.3 ms faster per frame, with a little more shimmer at the edge of view on head turns. If the NVIDIA App forces a DLSS preset for DCS, it is hidden from DCS for this option only, inside DCS; no NVIDIA setting is changed. Checks now shows which DLSS preset the NVIDIA driver forces for DCS.

**Engine Optimizations: two new options, both off by default.** **Free unused DLSS memory**: every mission load leaves an unused copy of DLSS in video memory (about 0.7 to 1.4 GB each time); this frees it, which helps long sessions with many mission restarts. **Cache distant shadows** (EXPERIMENTAL): reuses the shadows between about 70 m and 1.5 km for a few frames, about 0.7 ms less GPU time; distant tree shadows then sway a little less smoothly.

**Pimax Play's new version.** Pimax Play changed its Center Resolution scale (now 50 to 300%). DCS Control reads it the new way: Center Resolution 120% is 1.2× pixel density, as Pimax's runtime log confirms; Peripheral Resolution is converted the same way. The focus area of bundled Quad Views is now exactly the percentage Pimax Play shows: Horizontal FOV 25% gives a sharp area 25% of the view wide. **If you used Pimax Play's values before, your focus area may now be smaller than in 0.5.10**: raise Horizontal and Vertical FOV in Pimax Play if you want it bigger. Pimax's own (native) Quad Views sizes its focus differently from the same sliders.

**Clearer pages.** Option texts were rewritten to say plainly what each one does and costs. The Framegen and DLSS 5 pages are grouped into Image quality and DLSS presets; developer options moved under Advanced; Ctrl+0 opens the OSD page. The Feature guide has cards for the new options.

**Fixes**:
- Updating DCS Control re-applies your profile when the new version writes different settings, so new defaults reach existing profiles.
- Last flight counts frame-generation results correctly.
- Frame-generation logs rotate instead of growing; a DCS shutdown no longer risks a crash while the log closes.
- Old test and log folders are pruned safely.

**Honest limits**:
- Still an early beta, flown mostly on one PC (Pimax Crystal Super, RTX 5090, Windows 11, single player).
- Visual realism, Sharp HUD, Eye-focus blur and Cache distant shadows are new and lightly flown.
- Multiplayer and server integrity checks are still untested; use Back to stock DCS before joining a server or updating DCS.
- Frame generation still adds latency whenever frames are generated, more in 3× than in 2×.

# 0.5.10 preview

**DLSS 5 on RTX 20, 30 and 40 cards (GitHub #4)**: NVIDIA's DLSS 5 runtime runs only on RTX 50 cards; on older cards DLSS 5 showed "ON but not applied". Community patches rewrite the runtime's GPU code for RTX 20, 30 and 40 cards, which breaks NVIDIA's signature, so DCS Control refused the patched file. Now a file you select with Browse is accepted when it is still NVIDIA's x64 nvngx_dlssnr.dll, version 310.8, with no signature or NVIDIA's own (now invalid) one; the saved copy says "NVIDIA's file changed by a compatibility patch". A file validly signed by anyone else is still refused, and Detect my setup only ever picks files with a valid NVIDIA signature. The patched file is not an NVIDIA release: use it at your own risk.

**Video tour**: a five-minute narrated tour of DCS Control, with real footage of Engine Optimizations off and on at a busy airfield, is linked at the top of the README.

# 0.5.9 preview

**Depth boost, now with the dual camera** (experimental, off by default, Perception page): the world outside is rendered with your eyes a little further apart, following where you look and changing slowly, while the cockpit, its displays and its lighting stay at your real eye distance. The HUD stays where DCS draws it. Before, Depth boost widened the eye distance for the whole view and returned it to normal when you looked back into the cockpit; that step is gone. Realistic and Enhanced stay; the Gradual/Predictive choice and its Alt+Shift+F9 key are gone (the depth now always changes smoothly). Alt+Shift+F10 still turns it off and on in flight, and the in-headset panel shows "(dual camera)" on the Depth boost line.

**Own aircraft at true depth** (on by default with Depth boost, experimental): in helicopters and two-seaters, the other crew station or the front seat outside your cockpit keeps its real distance instead of looking closer. It keeps the multi-threaded G-buffer running in views where your own aircraft fills the picture (the F-14's rear seat looking back, for example).

**Depth boost without Engine Optimizations**: Depth boost needs DCS Control's engine module, which now also runs in a Perception-only mode: with Engine Optimizations off it is installed for Depth boost alone and none of the optimizations, the test suite or the engine keys run. Far depth still needs Engine Optimizations.

**Feature guide** (new page, right under Overview): every feature in a few lines, with what you get, what to expect, what it costs, what it needs and its in-flight key, and whether it is on in your profile.

**Tidier pages**: Eye distance moved to the Perception page, next to the features that build on it; Periphery stability moved to the Quad Views page, next to the other periphery settings; the Diagnostics page is now called Troubleshooting, so it is not mixed up with Checks. Texts across the app were reviewed: shorter, and no internal names where they don't help. The Ctrl+1 to Ctrl+9 page shortcuts follow the new order (Ctrl+2 is the Feature guide).

**Fix (GitHub #3)**: switching Engine Optimizations off and back on in flight (Alt+Shift+F11) could turn the multi-threaded G-buffer off for the rest of the session. A late re-record of part of a frame could read objects DCS was already recycling; it now stops as soon as its frame is done, a fault there costs only that piece of one frame, and switching back on waits for the next full frame before the recorders start.

# 0.5.8 preview

**Far depth** (off by default; Perception page): distant aircraft, ships and terrain get more depth, between about 50 m and 2 km, while the cockpit stays exactly as it is. The bundled Quad Views shifts each eye's image using the depth DCS drew, which Engine Optimizations measure; under 0.1 ms per frame. Subtle, Default or Strong. The OSD shows "Far depth: ON".

**In-headset panel without frame generation**: the status panel (Alt+Shift+F12) no longer needs frame generation. Turn on *In-headset panel* on the new **OSD** page, which also lists every in-flight key: OFXR is loaded only to draw it and passes your frames through untouched. The panel now shows the eye distance DCS renders with Depth boost and a Periphery stability line.

**Perception page** (renamed from Pupil shift): Pupil shift, Depth boost and Periphery stability together, with shorter descriptions. **First-start tour**: a short tour shows where everything is; take it again from the Diagnostics page.

**Pupil shift**: the cockpit no longer jitters up and down. The gaze that moves the pupils is smoothed against the eye tracker's noise (more on a noisier tracker), follows smooth eye movements without steps and holds through blinks.

**Eye distance** (Headset runtime card): DCS now renders with the eye distance your headset measured or was set to (Pimax Play, SteamVR), the realistic one, and DCS's custom IPD is turned off while a profile is applied (Back to stock DCS turns it on again). Choose *DCS's custom IPD* to keep the old behaviour, or *Set here* for a value of your own.

**Periphery stability** (off by default; Perception page, bundled Quad Views only): steadies the shimmer that the enlarged periphery shows on thin lines (canopy frame, power lines, horizon) outside the sharp focus area, where the eye is most sensitive to flicker. Each periphery frame is blended with the previous one, moved with your head, with no effect inside the focus area; a jump of the eyes, a pause or a large head turn starts it over. One switch and a Strength slider. It costs about 0.03 ms of GPU time for both eyes. Offline it cut the periphery's frame-to-frame flicker by about 30 % (3X) to 40 % (2X) between 28 and 45 degrees. On scenery that moves on its own, such as the ground while the aircraft rolls, it can leave a faint trail. How it works and the measurements: docs/PERCEPTION.md.
**Depth boost** (off by default, on the Perception page): while you look outside, both eyes are rendered gradually further apart (up to ×1.4 of your eye distance by default), so a wingman, a tanker or a target shows more stereo depth; when you look back into the cockpit it returns to your normal eye distance within about a second. Where you look is measured from the angle between your two eyes' gaze, read from the eye-tracked Quad Views focus views, in the Pupil shift layer, which now runs for either feature (each has its own switch). While the boost is up the world looks somewhat smaller; keep it off for landings for now. In-flight switch Alt+Shift+F10; the diagnostic panel shows the current scale. It acts only once it has seen you look both into the cockpit and outside; when both focus areas follow one shared gaze (the bundled Quad Views does this), it stays at the normal scale and the page says so. Not yet flown: docs/PERCEPTION.md has the design, the offline validation and the test plan.

**Depth boost: Realistic and Enhanced, scene depth.** Depth boost now has two modes. **Realistic** (the default) keeps normal depth up to 150 m, where the headset already shows depth as well as your eyes would, and adds only the depth its pixels cannot show farther out (up to ×1.25 from 400 m): a wingman or a rejoin keeps its true distance. **Enhanced** is the previous behaviour (more depth from 3 m, ×1.4 from 50 m): more depth, not realistic. With Engine Optimizations the engine module measures the distance you look at in DCS's depth buffer around your gaze; edges such as the canopy frame, the glareshield or an MFD bezel never switch the boost, the HUD keeps normal depth, and a change happens only as your eyes land after a jump. On Pimax the layer also reads each eye's own gaze from the runtime's PVR client. Without Engine Optimizations Realistic stays at normal depth (the page says so) and Enhanced works on your eyes' vergence as before. docs/FIXATION_DEPTH.md has the rules and their validation.

**Perception features are marked EXPERIMENTAL**: Pupil shift, Periphery stability, Far depth and Depth boost carry the tag on the Perception page. They are all off by default and still being tuned; tell us how they look in your aircraft.

**Far depth keeps the HUD out**: the HUD and symbology that aircraft such as the F-16 draw after DLSS are now found in the HDR image, before and after they are drawn, so they are never shifted with the world behind them.

**Last flight: eye tracking**: when the bundled Quad Views reports that eye tracking did not reach it, the Last flight page says so and suggests restarting the headset in Pimax Play (desktop Tobii software can hold the headset's tracker).

**Fixes**:
- Open Sboys tool and Back to stock DCS no longer stay greyed out after another command.
- Cancelling Import, or Back to stock DCS, no longer brings back an older draft over unsaved changes.
- The guided setup asks about another program's dxgi.dll before it launches, like Launch DCS, and a cancelled guided setup leaves nothing behind.
- Back to stock DCS: a failed write of options.lua no longer forgets an original setting; another program's dxgi.dll reached through two paths (a junction, a subst drive) is recognised as one file; a damaged backup no longer blocks every later Apply.
- Ctrl+Alt+F8 to F12 and Page Up/Down, with or without Shift, are refused for every in-flight key while Engine Optimizations run (the module's own keys).
- Alt+F4 no longer closes DCS Control in the middle of Launch, Apply or Back to stock DCS.
- An options.lua outside Saved Games\DCS\Config gets a warning; the write-access check says the same thing in Checks and in the profile check.
- The OSD fields are greyed out for the monitor route; Checks link every key and range problem to its setting; the tour closes with Esc.
- The release no longer contains the build machine's folder names (Quad Views' compiled-in source paths and symbol path); every file of both packages is checked.

- Pupil shift layer: a NaN focus FOV no longer reaches DCS as a NaN eye position; views with a NaN FOV are restored at `xrEndFrame` too.
- OFXR patch 0017: the panel's Pupil shift line carries Depth boost.

# 0.5.7 preview

**Engine optimizations on a GPU-bound PC**: when the graphics card is the limit (a fast CPU with a high headset resolution), the multi-threaded shadows and G-buffer used a little GPU time for no gain. The module now steps them down while the GPU is the limit and back up when the CPU is, keeping each step only when a paired 20-second test shows it raises FPS by more than 2 %. The image never changes.

**Easier to tell what happens**:
- **Test suite** (Run test suite, or Ctrl+Alt+F11 in DCS) now compares all the optimizations off against on, in about 3 minutes, and stops with a plain message when it sees no headset frames.
- The module's log says at start which GPU, driver, VRAM, OpenXR runtime and layers, streaming apps (Virtual Desktop and others) and view layout it found, then every 10 seconds the FPS, frame times and whether the frame was CPU- or GPU-bound, and which optimizations are on, idle or off and why.
- The diagnostic package keeps the start of a long log as well as its end, so the start-up lines survive a long flight.
- **Multi-threaded shadows and G-buffer unavailable on an NVIDIA card?** Checks now warn before the flight when NVIDIA Control Panel's *Threaded optimization* is Off for DCS (a common DCS VR tweak: with it off the driver gives DCS no command lists) and say where to set it back to Auto. The app reads the setting and never changes it. When the module still cannot use them, the DCS Engine page names the reason: that setting, DCS running on integrated graphics, or a program hooked into DCS.

**Fix**: the Pupil shift page and the diagnostic package can read the Pupil shift log while DCS runs (the layer kept it locked).

**Docs**: install, uninstall and updates described for the setup; technical notes on the setup, the uninstaller and the updater.

# 0.5.6 preview

**One-file setup**: `DcsControl-0.5.6-preview-Setup.exe` installs DCS Control for your Windows user, in `%LOCALAPPDATA%\Programs\DcsControl` or a folder you choose (it shows the space needed and free), with the Start menu and desktop shortcuts you tick and an entry in Settings → Apps. **Uninstall DCS Control** (Settings → Apps, or `Uninstall DCS Control.exe` in the folder) is a window too: it can put DCS back to stock first and, if you ask, delete your profiles and settings. No administrator rights, no console windows; WebView2 and the Visual C++ runtime come from Microsoft when they are missing, and an installed copy is updated in place (a failed update rolls back). It waits until DCS and DCS Control are closed. The ZIP stays available for a portable copy.

**Updates from the app**: when a newer release is on GitHub, the Overview shows "DCS Control 0.5.x is available" with **What's new** (the release notes) and **Update**. Update downloads the setup, checks its signature against the release key built into the app (a file that does not match is deleted and nothing is installed), closes DCS Control, installs and starts the new version. It refuses while DCS runs. From an unzipped copy the update installs DCS Control in the standard folder and says that the old folder can be deleted.
- The download can be cancelled, stops by itself when nothing arrives for a minute, and never starts while Launch DCS, Apply or Back to stock DCS is working. The setup must be the version announced, and a failed update gives you back the DCS Control you had.
- The check asks GitHub at most every 6 hours (30 minutes after a failed check) and never sends anything about your PC; it can be turned off on the Diagnostics page (**Check for updates when DCS Control starts**), where **Check now** asks at once.
- Without internet nothing changes: no update is shown.

**What's new**: the first start after an update shows that version's release notes once; click the version number at the bottom of the left rail to see them again.

# 0.5.5 preview

**Terrain prefetch fix moved into Engine Optimizations**: the fix for DCS's terrain workers, which ask Windows to prefetch the same memory ranges about a million times a second, now runs inside the engine optimizations module instead of a separate DLL. It is an option on the Engine Optimizations page (Off, Observe, Skip repeats; Skip by default) and no longer part of CPU Boost. Measured in an A/B: about 4 % less DCS CPU, more on CPU-bound scenes.
- **No more files in DCS's install folder unless DLSS 5 is used**: without DLSS 5 or Foveated SR, nothing goes to DCS's `bin` folder (no `dxgi.dll` loader, no `dxgi2.dll`, no `DcsControlPrefetchFix.ini`), so Optimizations only never needs write access to Program Files.
- **Works from Steam and shortcuts** like the rest of the module: its settings are in `DcsQvCull.ini` ([Prefetch]), its statistics in `Saved Games\DCS\Scripts\DcsQvCull\DcsQvCullPrefetch.log`, read by the Last flight card.
- **Migration is automatic**: saved profiles keep their setting, and the next Launch DCS (or Apply) removes the `dxgi.dll` and `dxgi2.dll` an earlier version put in `bin` and puts back your own `dxgi.dll` if you had one.

**ReShade (or another dxgi.dll mod) keeps working with DLSS 5**: Checks names it, and Launch DCS asks once. Keep it working loads it after the DLSS 5 loader as dxgi2.dll; Set it aside keeps it off while the profile is applied. It is backed up either way and Back to stock DCS puts it back. Before, it was replaced without a question beforehand.

# 0.5.4 preview

**DCS under Program Files works**: Windows protects Program Files, so Launch DCS stopped with "Access to the path … is denied" when DCS was installed there. DCS Control now checks before writing anything and, when a folder it needs is protected, asks Windows once (its own prompt) to give your account Modify permission on that folder only, then carries on. Back to stock DCS does the same. Checks shows it as "Write access to game folders" with a Grant access button, and names Windows Security's Controlled folder access when it is on.

**Sturdier file writes**: a file an antivirus, Windows Search or OneDrive holds for a moment no longer stops Launch or Back to stock DCS (the write waits up to about 2 s), and a file you made read-only (options.lua) is updated and stays read-only. Windows is asked for permission only when a write is actually refused, with one prompt for all folders, and never when the block is an antivirus, Controlled folder access or a read-only or network drive (those are named instead).

**Pupil shift**: with DCS's custom IPD on, DCS reset each eye's sideways position after the layer, so the pupil's sideways move (the main part of the correction) never reached it. The layer now applies the same IPD itself and DCS's own option is off while the profile is applied (Back to stock DCS turns it on again). Straight ahead is taken between the two eyes' views, so headsets whose views are canted outwards no longer shift both pupils towards the nose. The page says what Pupil shift corrects and what not, and shows the measured cant and the eye distances.

**Bug fixes and cleanup**:
- Frame generation (OFXR patch 0016):
  - a frame naming a swapchain could make OFXR's presenter thread use DCS's own D3D11 context;
  - a GPU stall over 2 s could reuse a copy list still in use;
  - a removed device was taken for work in progress;
  - the panel could call the engine optimizations' module after Lua unloaded it;
  - `visibility_mask=0` was ignored when DCS enabled the extension itself;
  - several smaller fixes.
- Engine optimizations: the module's authors fixed races at start and shutdown, a busy wait, leaks when a hook cannot install and log paths with accented letters. The shadow cache no longer turns itself off for the session when an antivirus holds a file for a moment. On graphics drivers without D3D11 command lists (common on AMD) the multi-threaded shadows and G-buffer are reported as not supported instead of failed; on CPUs with 8 logical cores or fewer the shadows use one helper thread.
- Pupil shift: the switch's beep can't outlive the layer; a non-number in its settings file is ignored. Quad Views: a saccade right after a pause no longer reuses the previous saccade's look-ahead. The prefetch fix also catches lookups made through KernelBase. The launcher passes on "Run: Minimized".
- The app:
  - the diagnostic package and Grant access use the draft on screen;
  - no timeout while a Windows dialog or prompt waits for you;
  - the Framegen page shows the frame limit that is actually written;
  - Undo changes clears fields left invalid;
  - the checks page no longer redraws everything on every keystroke;
  - CPU Boost and its checks protect the same processes;
  - a failing Windows service command can't stop CPU Boost;
  - boost.log rotates at 1 MB.
- Removed: unused code and styles, obsolete profile settings (old profiles still load), and a planning document with a developer path that shipped in the release.

**More PCs and setups**:
- AMD and Intel graphics: DLSS 5, Foveated Super Resolution and NVIDIA frame generation are refused with a clear message (they need an NVIDIA RTX card), and frame generation starts as FidelityFX.
- Pimax without eye tracking: a desktop Tobii eye tracker no longer counts as the headset's; a Pimax without eye tracking gets a fixed focus area.
- Pimax Play installed outside Program Files is found through Windows' OpenXR registration.
- DCS standalone found also through Eagle Dynamics' own registry entry; the Saved Games folder DCS really uses (DCS or DCS.openbeta, from dcs_variant.txt) is chosen; a DCS that was never started is told to start once.
- Saved Games in OneDrive works (cloud files are no longer taken for links).
- Paths with accented or Cyrillic letters: the frame-generation and engine settings files are written so their readers keep them intact.
- CPU Boost keeps a DCS core pinning you set yourself (Process Lasso), never puts background apps on DCS's render cores and leaves the headset's services alone on small CPUs; a dcs.log from a previous CPU is no longer used.
- 3× frame generation at 72 or 75 Hz no longer asks DCS for a frame limit below its minimum (30); refresh rates from 50 Hz are accepted.
- User Account Control turned off: the app says what to do.
- Only one DCS Control window at a time; an elevated CPU Boost helper is seen by the installer.
- Decimal comma accepted in number fields; page shortcuts work on AZERTY and other layouts; switches stay visible in Windows high contrast.
- An options.lua saved in another encoding, or a file an antivirus removed, gets a message that says what to do.

# 0.5.3 preview

**Diagnostics page**: explains the panel's "DLSS 5: ON but not applied" from the last DCS session (Cheeky's log): whether DCS's DLSS on the Quad Views focus views was identified and, if not, why in plain words (for example DCS running DLSS only on images that are not the focus views, another Quad Views layer in the way, DLSS used on more images than the four views) with what to check. **Create diagnostic package…** saves one ZIP with the app's report and the logs and settings of DCS, DLSS 5, frame generation, Quad Views, Pupil shift, the engine optimizations, CPU Boost and the headset software, the DLSS and DirectX file versions in DCS's bin folder, the OpenXR runtime and layers, and the Windows, CPU and GPU driver versions. Text only, each file cut to its last 8 MB; the Windows user name, PC name, e-mail addresses, and the account tokens, account ids and headset serial number in Pimax's logs are removed.

**Fixes**: the refresh rate read from Pimax Play ignores seconds where the compositor missed frames (it takes the steady rate of the last reports); Pupil shift no longer holds its lock while the runtime finishes a frame, beeps without stalling the render thread, and gives the runtime its own poses back also when DCS asks for the views twice in a frame; the Pupil shift page judges a finished flight by the whole flight; status pages no longer start extra refresh timers; page shortcuts beyond Ctrl+9 are no longer advertised.

# 0.5.2 preview

**Pupil shift (experimental)**: when your eyes turn, each pupil moves a few millimetres, but DCS renders both eyes from fixed points, so near objects shift slightly against far ones as you look around. With eye-tracked Quad Views, a new OpenXR layer renders each eye from where its pupil is for your gaze, then hands the headset its own poses back, so the image is placed exactly as before. About 0.2-0.4 degrees at 25 degrees of gaze, no GPU cost. It has its own page: settings, an in-flight switch (Ctrl+Shift+F10), what the profile still needs for a gaze, and the layer's status from its log. Off by default; not yet confirmed in flight. See [PUPIL_SHIFT.md](PUPIL_SHIFT.md).

**Diagnostic panel**: an Engine line says whether all the engine optimizations are working, only some, none, or that you switched them off; recorders that are on but idle count as not working, so the panel shows when a scene keeps them from helping. A Pupil shift line shows its state.

**Refresh rate read from the headset**: the Pimax refresh rate is read from Pimax Play's runtime as it runs (it changes within a second when you switch it in Pimax Play), and SteamVR's on the Sboys route. The number field is only for setting it by hand.

**Engine optimizations**: scenes with more than 64 views per frame (the F-4) no longer leave them idle; the multi-threaded G-buffer follows DCS's render graph and matches its passes by the view's volume, which brought it from 22-33 % to 99.8-100 % of the passes in the F-4 mission. The G-buffer uses the 0.5.0 pass mapping by default (GBufferRecorderByOrdinal=1) after a scene where the newer one stayed idle.

# 0.5.1 preview

**Sturdier multi-threaded G-buffer**: every place where it runs on DCS's render thread is now protected, so a fault turns it off for the session ("exception … contained" on the Engine Optimizations page) and DCS keeps running; worker counts are bounded; the frames it records are recognized by what they are rather than by their order, so in the cockpit (F1) MFD frames no longer shift it. Verified pixel-identical live, also in F1 (F-14B, F-16C).

**Faster multi-threaded shadows**: up to three helper threads per cascade, adaptive, with finer work items: at a heavy view, late shadow passes fell from about 0.4 to 0.1 per frame.

All together, same airfield scene: 42.9 → 62.7 FPS (+46.0 % ±1.1) and 41.9 → 62.7 (+49.9 % ±3.7), p95 −34 %, the GPU 96-97 % busy (it is now the limit). About +50-60 % depending on the scene.

**CPU Boost follows DCS's launcher**: when DCS ends and starts again within 30 s (DCS's own launcher after Play, the Steam restart), CPU Boost moves to the new process instead of restoring everything.

**Fixes**: uninstalling from the installed copy works (it stopped half way on its own files); Optimizations only keeps the VR settings for the next VR flight and is never blocked by them; the interface is reorganized (Every pilot / VR / Setup & safety) with clearer wording. See the commit history for details.

# 0.5.0 preview

**DCS VR Control is now DCS Control.** It is no longer only for VR: the CPU optimizations are for every pilot, on a monitor or with any headset. The app is `DcsControl.exe`, installed under `%LOCALAPPDATA%\Programs\DcsControl`; `Install DCS Control.cmd` replaces an earlier DCS VR Control install and its Start menu entry. An existing state folder (`%LOCALAPPDATA%\DcsVrControl`, with the record of original files and the applied profile) keeps being used, so Back to stock DCS keeps working; new installs use `%LOCALAPPDATA%\DcsControl`. The repository moved to github.com/NIGos/dcs-control (the old address redirects).

**A tidier download**: the release folder now holds only `DcsControl.exe`, `Install DCS Control.cmd`, `README.txt` and a `files` folder with everything else; `DcsControl.exe` is a small launcher that starts the app in `files`. It runs from any folder.

**Engine Optimizations first**: the right panel and the Overview list Engine Optimizations and CPU Boost first, then the VR features. Engine Optimizations is now a feature row of its own, and "How you fly" (Pimax, Sboys, Optimizations only) replaces "Headset route".

**Optimizations that stay on without the app**: Engine Optimizations were already loaded by DCS itself from Saved Games; the CPU Boost prefetch fix now also reads its settings from `bin\DcsControlPrefetchFix.ini` (written when the profile is applied, removed by Back to stock DCS), so it works when DCS starts from Steam or a shortcut too. A launch from the app still overrides it.

**Multi-threaded G-buffer** (Engine Optimizations): DCS's G-buffer model draws are recorded on worker threads in DCS's exact order and replayed by DCS (pixel-identical live; +21.7 % ±1.8 and +23.7 % ±2.2 FPS on its own). Multi-threaded shadows now split all four cascades. All together about +60 % FPS at a busy VR airfield (+59.7 % ±3.6, 37.1 → 59.2 FPS), p95 −39 %, and the GPU becomes the limit (59 → 92 % busy).

**Optimizations only, for any other headset or no VR** (right panel, under Pimax and Sboys; also in Guided setup): DCS runs exactly as the user set it up, with any headset or on the monitor, using the PC's own OpenXR runtime and layers; the app sets no OpenXR variable, needs and checks no runtime, and leaves DCS's VR, frame limit and vertical sync options alone. It adds Engine Optimizations, CPU Boost with the prefetch fix and Free VRAM before flight. Quad Views, DLSS 5 and frame generation are off and their pages hidden; the Pimax-specific helpers (small DCS window, lower monitor mode, desktop Tobii pause, moving the VR runtime) keep their setting but do not run. Choosing Pimax or Sboys again restores the VR features.

# 0.4.2 preview

**Eye-tracked focus with frame generation** (Quad Views page, both on): DCS places the focus area once per rendered frame and, with frame generation, the image reaches the headset 55–88 ms later, so after a quick glance the eye could land outside the sharp area. The bundled Quad Views now detects saccades from the gaze's angular speed and, while one lasts (and for 40 ms after), extends the focus area along the eye's motion by its velocity times the display latency (25 / 55 / 85 ms without frame generation, in 2× and in Auto/3×, at most 0.35 of the view). At rest a 0.5° deadzone keeps the focus still against tracker noise. No GPU cost: the focus view keeps its pixel count. Offline tests simulate saccades at 2× and 3× frame times, fixation noise and blinks (tests/quadviews-gaze); the Quad Views log counts saccades and how often each acted.

**Pause the desktop Tobii eye tracker** (CPU Boost page → Flight helpers, off by default): with a Tobii Eye Tracker 5 or 4C on the same PC, Tobii Experience also opens the Pimax Crystal's Tobii eye chip (its log lists both devices) and Pimax eye tracking stops working. While DCS runs, the boost helper (elevated, one UAC prompt) stops the desktop tracker's services and starts them again when DCS exits; a helper ended early leaves a marker so the next one starts them. The headset's own runtimes are never touched.

**Back to stock DCS** (formerly Restore originals) on the **Stock DCS** page (formerly Recovery): the same one-step undo of every file and setting DCS Control changed, with a clearer name. Until it is used, the app's files stay active also when DCS is started from Steam (the Engine Optimizations hook in Saved Games and the dxgi.dll loader in bin).

**Engine Optimizations page (CPU, off by default)**: a native module, DcsQvCull, loaded by DCS from a Lua hook in `Saved Games\DCS\Scripts` (nothing in the DCS install changes), removes work from DCS's render thread without changing the image. The streaming timer cache answers the clock read DCS's DX11 backend makes on every texture bind (only to timestamp texture-streaming use) from a value refreshed every millisecond: +5 to +6 % FPS. The culling partition boost splits DCS's per-model culling work into 16 chunks instead of 12, so the render thread waits less for the slowest one: +2 % FPS, p95 −3 %. Eight more, each measured on its own, among them: per-thread blocks for the model data allocator (+6.2 % FPS, p95 −9 %), texture-streaming request dedupe (+2.3 %), and the effect constant-buffer skip with a statistics counter without a lock (+3.6 % together). The culling partition can also follow each object's measured culling cost (+2.75 % ±0.7, p95 −4 %). Per-thread blocks for the per-frame memory heap add +1.5 % (culling −9 %), and the task queue's frame-start drain reads the cached clock (render-thread drain 2.9 → 1.6 ms per frame while the camera moves fast). Shadow caster instancing draws identical shadow casters with one instanced draw per cascade, using instanced variants of DCS's own shadow shader compiled in the background (texel-identical in a live same-frame comparison, +2.8 % FPS), and skips the shadow texture sets those shaders never read (97.5 % of them; depth-identical); the grouping is planned off the render thread (+1.9 % FPS, texel-identical). Multi-threaded shadows record the shadow cascades' draws on 8 worker threads that DCS replays (texel-identical live, +3 to +5 % FPS, p95 −4 to −7 %, total CPU +4 to 7 % as the work moves off the render thread). A redundant state filter skips the graphics state DCS's renderer sets again although it is already set (about 228,000 calls a frame; verified exact live, about +0.5 to +1 % FPS, CPU −1.2 %). A multi-threaded G-buffer records DCS's G-buffer model draws on worker threads in DCS's exact order, which DCS replays (pixel-identical live, +21.7 % ±1.8 and +23.7 % ±2.2 FPS on its own). All together about +60 % FPS (+59.7 % ±3.6: 37.1 → 59.2 FPS), frame time −37.5 %, p95 −39 %, process CPU about unchanged, GPU busy 59 → 92 % (with everything on the GPU becomes the limit), measured with the module's own in-game A/B test (24 alternating 3 s blocks, 95 % confidence, the in-flight switch turning every optimization off, identical rendered objects off and on; F2 external view of a busy airfield) on a CPU-bound airfield in VR with Quad Views and no frame generation; not yet measured with DLSS 5 and frame generation. After a DCS update the module finds its hook sites again by signature (each one checked against the bytes it expects, otherwise left off with a warning), so the optimizations keep working when DCS only moved code around. A configurable in-flight key (Alt+Shift+F11 by default) turns both off and back on to compare. Developer mode (on the page, off by default, with a notice when on) makes DCS hot-reload a payload and a settings file kept elsewhere, for working on the module without touching Saved Games. The page shows what the module reports (loaded, which optimizations found what they need, warnings after a DCS update), runs the test suite and opens its report and log. Experiments that measured no gain or a loss (peripheral culling, more culling threads, a finer timer resolution, the first redundant-state filter, which hooked D3D11 itself instead of DCS's call sites) are not offered and stay off. Restore originals removes the hook, the module and the files it wrote. Tested on DCS 2.9.30, single player.

**Round, soft focus area** (Quad Views): the border between the sharp focus area and the periphery stayed visible because upstream Quad Views fades the focus view only from 100 % down to 50 % and then cuts it off (`max(0.5, s.x * s.y)`), a 50 % step all around a rectangle. The bundled Quad Views now has `focus_view_shape` (DCS Control writes 2): the focus area is the circle (ellipse) inscribed in the focus view and fades out radially with a smooth curve over the width **Focus edge blending** sets, down to exactly nothing at its edge. With **Round focus area** off DCS Control writes 8 instead: a rectangle with slightly rounded corners that fades out to nothing the same way, so the rectangular focus area no longer shows a step either. **Sharpening fades at the edge** (on by default): the focus sharpening now fades out over the same band, so detail steps down gradually into the periphery (one extra texel read inside the band, checked by the composition test). With Pimax Play as the source and its Transition Mode Off the blending is 0, a sharp edge.

**Faster frame generation, less VRAM** (OFXR fork patch 0012, Cheeky): OFXR's composition samples both frames through the texture unit, 15 % less GPU time per pair at Crystal Super resolution with the same or lower error in the quality fixtures; 3X composes both generated frames in one pass (bit-identical, 3–5 % less); each eye's pair takes two submissions and a queue wait fewer. Cheeky's two focus views share their transport and DLSS-NR intermediate textures (about 90 MB), DLSS-NR's encode and decode take one texel where four gave the same bits, and Cheeky logs the video memory of each stage of its private path (`VRAM_STAGE`). Quad Views skips the focus calculations and the sharpening outside the focus area (identical image) and stops recreating its views every frame; Cheeky reuses its composite views. Measurements and what was looked at and left out, with the reasons: Performance, "Optimization round".

**Lighter on DCS's render thread**: OFXR's flight log no longer writes the per-image swapchain calls (about 50 lines per DCS frame, two thirds of the log, each a synchronous write on DCS's render thread) unless one took 250 µs or more or failed; the log cap is 256 MB, so a flight log no longer starts over after about 8 minutes. The composition takes one texel instead of four for its own pixel-centre fallback (identical result), and Cheeky's transport timing no longer flushes DCS's command buffer to read its queries. The optional Quad Views round focus area is on by default (**Round focus area** on the Quad Views page).

**Smooth cursor diagnostics**: with the OFXR log on, up to 8 captures a session of what the cursor matching sees (crops around each frame's match and the left eye at an eighth of its size) are saved next to the log. The menus' cursor is DCS's white dot (149), not the arrow.

**Video memory across missions** (Cheeky): DCS never releases its DLSS features; every mission load creates a new set and the previous mission's stay alive until DCS exits (flight 2026-10-06: 0 releases in the whole log, 16 live features at the second mission). With DLSS 5 each old focus view kept its private D3D12 upscaler, its DLSS-NR feature and its transport textures, about 0.5 GB per mission load. Now, whenever DCS creates a feature, every view idle for at least 5 s gives those back (`FEATURE_IDLE released private resources` in the Cheeky log); the game's handle stays valid and would be rebuilt on its next use, as on its first. The same flight's heavy second mission ran at 2–6 FPS for 85 s with the GPU nearly idle (process GPU load 0–27 %, the application's GPU work per frame 0.3–0.8 s) while DCS's resident video memory fell from 17.7 to 11.3 GB within a second: the video memory was oversubscribed and Windows had moved DCS's resources out. Just before, at the end of the first mission, another process had been holding about 7 GB (DCS's budget fell from 31.4 to 24.6 GB). To tell such flights apart, the OFXR log now records the in-headset VRAM figures once a second (`vram_status`, with **VRAM in the headset panel** on).

**Smooth mouse cursor, cockpit** (OFXR fork patch 0011): in the first flight only 87 of 8286 pairs were redrawn. In the cockpit DCS does not draw a sprite: it projects the current cursor image (the yellow cross or the green sight) as a spot about 2° across, lit by the scene and mixed in before tone mapping and DLSS, with 30 % of the panel still showing (about 65 px, twice the image, on a Crystal Super). The match now accepts the lit colour (yellow arriving orange), sizes up to 3.2 times the image, and places the redraw on each texel's whole footprint at those sizes; it searches only the yellow cross, the green sight and the menus' white dot (the switch markers last only while the mouse rests). A new log line gives the weak matches' scores and sizes. Offline tests draw the spot as DCS does and redraw it exactly at 2× in 2X and 2.5× in 3X.

**Smooth mouse cursor** (Framegen page, off by default until flown): DCS's VR mouse cursor is a small sprite that optical flow cannot follow, so generated frames showed it faded between its old and new place. With the option on, OFXR (fork patch 0010) finds the cursor in both real frames and both eyes while the mouse has moved in the last 5 s, removes it from both around its two positions and draws it once at its in-between position in every generated frame (½ in 2×, ⅓ and ⅔ in 3×), copied pixel for pixel from the newer real frame; real frames and where a click lands are unchanged. It matches DCS's own 16 cockpit cursors, read from the running game's `Visualizer.dll` (or DCS.exe's folder; a plain arrow otherwise), and leaves a pair exactly as without the option whenever the match is weak, ambiguous (an identical arrow 34 px away is rejected), inconsistent between the eyes, or impossible for the mouse movement. Offline tests on WARP and an RTX 5090: the cursor lands exactly on its in-between position in 2× and 3×, also while the head turns, with no copy left at either real position. GPU cost on an RTX 5090: about 0.05 ms per pair while tracking (0.17–0.22 ms when first found), running alongside the optical flow (+0.02–0.03 ms per pair); the redraw is not measurable. The OFXR log has one `smooth_cursor` line a second (see Frame pacing).

**Foveated Super Resolution** is now a stereo-only option ("Performance: DLSS at full quality only where you look, lighter in the periphery. For stereo without Quad Views."): with Quad Views it is hidden and off, imported and saved profiles are settled the same way, and a Quad Views profile never writes Cheeky `Enabled=1`. With Quad Views it made Cheeky redo the focus views' upscale privately instead of building DLSS 5 on DCS's own DLSS, which looked like DLSS 5 being off; Quad Views with Foveated Super Resolution alone is now simply DLSS off (no Cheeky deployed).

DLSS 5 with Quad Views no longer creates DCS's own DX11 DLSS features for the two focus views at mission start (NGX keeps their VRAM until DCS exits: about 255 MiB each once evaluated, about 0.5 GB for the pair). Until the Quad Views focus proof is ready, the focus views already run on Cheeky's private D3D12 DLSS, without DLSS 5, and DLSS 5 then starts on the same feature; with the DLSS 5 key off in flight they also stay on it. DCS's own feature is still created for the genuine fallbacks (no Quad Views layout after 3 s, a peripheral view, a transport that cannot run).

Three flight helpers on the CPU Boost page, all off by default and usable without CPU Boost. **Free VRAM before flight** closes a list of programs that hold video memory when DCS starts (NVIDIA Overlay, Edge, ChatGPT, Hue Sync, Razer Cortex and Synapse, Wallpaper Engine by default; Discord and OBS deliberately not): a normal close request first, ending after 5 s only if you allow it, never DCS, its launchers or system processes, no program or Windows setting changed, and optionally reopened as your user when DCS exits. What Boost will do shows each program's VRAM now and the total (approximate: per-process counters). **Small DCS window in VR** sets the DCS desktop window to 1280×720 windowed in options.lua, restored with the profile; the headset image is unaffected. **Lower the monitor while flying** switches the main monitor to a mode it reports (1920×1080 at 60 Hz suggested) for the flight only, never saved by Windows, and sets the exact previous mode back when DCS exits, when the helper is stopped, or at the next start after a crash. HDR is left alone. The old Close when DCS starts list became Free VRAM; profiles that used it keep their behaviour.

Recovery is one simple thing now, and existing files never block a launch. DCS Control keeps the **original files**: the first time it writes a path it backs up what was there (or notes that there was nothing); every later apply simply overwrites, over an earlier profile, leftovers or files you edited, with no restore step in between. Another mod's `dxgi.dll`/`dxgi2.dll` (ReShade, an overlay) is backed up and replaced instead of refused, and Launch says so. **Restore originals** (one card in Recovery, with the list of files and what happens to each) puts every path back whatever it holds now; in `options.lua` only DCS Control's own settings go back. Only a running DCS stops it. Root cause of the "File already exists … resolve the conflict" errors and of two profiles marked applied at once: the app had been started from inside another app's sandbox (an automation shell), where Windows redirects `%LOCALAPPDATA%` writes to that app's private `Packages\…\LocalCache` copy; that copy kept its own journals while the DCS files were shared, so the normally started app found files no visible journal owned. The app now restarts itself outside such a sandbox (the CLI refuses to use the default state there), and on first start converts every earlier journal, the sandbox copy included, into the originals (the oldest unrestored record of each path wins; the old folder is kept as `transactions.converted`, details in `originals\originals.log`). CLI: `status` and `restore` replace `transactions` and `restore --id`.

One click to fly: **Launch DCS** is now the only primary action and replaces Preview → Apply → Launch. It applies the profile shown when it differs from the applied one (restoring the previous profile first, with a fresh backup of the originals), does nothing but start DCS when nothing changed, and, when only Pimax Play's Quad View values changed, updates the focus area in place before starting DCS ("Pimax Play changed: focus updated to Quick 33% × 33% · 125% · 20%"); the applied journal records the new file hashes, so Restore stays clean, and an edited file falls back to a full apply that stops at the Recovery conflict instead of overwriting it. Validation and conflict checks run before anything is touched, any error stops before DCS starts, and DCS must be closed. **Review files** (read-only), **Apply without launching** and **Restore originals** are links under the button; the status line reads Ready to fly, Changes will be applied when you launch, or DCS is running. Guided setup ends on the same Launch DCS. `DcsVr.Cli launch` performs the same update before starting DCS.

Interface round: the **Frame rate** page is now **Framegen**. The Overview is a dashboard: what Launch DCS will do (Ready to fly or the changes it applies), the four features, and the **last flight** read from the logs after DCS exits (headset FPS, time at refresh, missed and discarded frames from Pimax's runtime log; time at 2× and 3× and DCS frame time from OFXR's flight log; DLSS 5, CPU Boost and the prefetch fix from their logs). **Checks** lists every finding once under Must fix, Check yourself and OK (folded), one line each with a link to the fix; the right-panel checklist shows each feature on one row with short notes only when they apply. The draft on screen is kept across restarts (`draft.json`, **Reset to applied** goes back). The DLSS 5 toggle and diagnostic panel keys are recorded by pressing them (any key with Ctrl/Alt/Shift, or an F-key, Pause and the like alone; Windows' own combinations and the other key's combination are refused; a DCS default binding is accepted with a note; earlier profiles' keys still work). The Framegen page has an optional VRAM counter for the diagnostic panel (`diag_vram` in OFXR's ini, off by default). The Reduce motion switch is gone; animations follow Windows' setting. Fixed: with **Show the DCS launcher** on, pressing Play did nothing. DCS's launcher restarts `DCS.exe --restarted` breaking away from the job object it runs in; when DCS Control itself had been started by another program inside a job that forbids breakaway (here, an automation shell), Windows refused with access denied, "error code 5" in dcs.log, so it never happens when the app is opened from the Start menu or Explorer. The app now detects such a job: the option is disabled and explained there, and Launch DCS refuses it before writing anything instead of starting a game that cannot open.

Pimax Play's Quad View values are shown exactly as Pimax Play shows them: its labels, order and rounding for the selected tab (Quick: Center Resolution 125%, Peripheral Resolution 20%, Horizontal FOV 33%, Vertical FOV 33%, Vertical Offset 0, Transition Mode; Fine: the six “→ Center” sliders, Transition Range and Alpha), read from Pimax Play's own interface rules (Peripheral 0.1919 → 20% is round(1 + 99 × value), not a 5% step). A desync between Pimax Play's sliders and its runtime values is flagged. The conversion for bundled Quad Views (focus share, pixel density, periphery factor, focus pixels per eye) is folded under “How bundled Quad Views reproduces this”; This profile is edited in Pimax Quick units mapped exactly like Pimax; summaries read “Pimax Quick 33% × 33% · 125% · 20%”. Transition Mode Linear (stored 0) now counts as on; only Off (−1) sets edge blending to 0.

Launcher-style interface: icon rail, flat charcoal option rows with label left and control right, orange sliders and switches, and a right-hand control panel (headset route Pimax/Sboys with a live indicator and mismatch warning, profile selector with Import/Save, Detect my setup, Guided setup, status, and large Preview → Apply → Launch buttons). Narrow groups stack the label above the control so choices are never truncated.

Detect my setup proposes a profile from what runs on this PC: the headset route (SteamVR with Sboys, or Pimax), SLAM tracking, eye tracking (Sboys 1.3 exposes eye gaze through SteamVR OpenXR, verified `supportsEyeGazeInteraction = 1`), SteamVR's preferred refresh rate, Pimax Play Quad View values (focus 1 + gaze_resolution_scale, periphery, focus fractions, transition) and a signed DLSS-NR 310.8 runtime. Every value lists its source and nothing changes until the user accepts. Readiness blocks a profile whose route differs from the running headset route. Edited presets are renamed "<route> · <preset> · custom". The peripheral minimum is 0.15 (Quad Views accepts 0.1).

Bug fixes in this round: route detection only trusts SteamVR's log (Pimax Play also runs underneath Sboys, so it no longer counts as evidence of the Pimax route, and readiness never blocks a Sboys profile because of it); the SteamVR log is read in full when its headset line is older than the tail; SteamVR paths come from openvrpaths.vrpath. Application update and uninstall tolerate an owned file that antivirus removed (the version.dll from 0.4.1 and earlier). Detect is read-only for the server plan, keeps the profile identity and the runtime override on the same route, and checks version and architecture before the costly signature check. The right-hand panel (route, profile, setup) locks while an operation runs, so a profile switch can no longer be overwritten by a pending reply; renamed drafts leave no stale entries; the route switch supports arrow keys; the status chip shows Edited before Applied. Sboys versions newer than 1.3.0 pass the version check, betas do not. Journals written with unqualified INI keys still match. Offline verification never reads this machine's headset state.

The DLSS 5 runtime file is selected once: a verified copy is kept in `%LOCALAPPDATA%\DcsControl\runtimes` and used by every profile without its own runtime file (DLSS 5 page: Change… / Forget).

DLSS 5 intensity now defaults to 1 (full model output); profiles saved with another value keep it. In flight, Quad Views turbo caused a visible pose mismatch ("old frames" when turning the head), especially below the frame-generation target; it stays off by default.

Quad Views turbo mode has a switch on the Quad Views page (off by default): DCS starts the next frame while the runtime still holds the previous one, which helps when the CPU limits frame rate; the image is unchanged. The OFXR fork handled turbo in the offline DCS reproduction.

Frame generation offers 2× (default) or 3× (the fork's triple_frame_gen: DCS renders at a third of the refresh, more latency and more artifacts in sideways motion); pacing and the cadence view follow the choice. The bundled Quad Views logs the composited stereo resolution at startup ("Composited stereo resolution: WxH") so the image size reaching frame generation can be checked from its log.

Detect my setup now reads Pimax Play's focus size from the Quick tab sliders (piplay_quadviews_quick_*_gaze_fov_scale, e.g. 33 %/33 %) instead of the runtime_*_fov_scale pair, which held stale values (0.26/0.37). Pimax's own runtime renders a much larger focus for the same percentages (33 %/33 % produced a 4088×4038 focus image per eye, about 75 % of the view, in Pimax's log, also in August before this tool), so the bundled Quad Views is roughly three times cheaper at the same settings.

Framegen VRAM: an offline soak (12 minutes, NVIDIA and FidelityFX, spiky and steady frame times) showed no leak in the OFXR fork; its memory is a fixed allocation sized by the stereo image it receives. Quad-Views-Foveated composited that image at focus_multiplier × the runtime's recommended size (6780×6695 per eye at focus 1.25 on the Crystal Super, which the runtime then scales down to the panel), so frame generation reserved about 10.7 GB and a DCS mission filled the 32 GB card. The bundled Quad Views build now accepts `stereo_output_multiplier`, and the app writes 1: the composited image matches the runtime's recommendation (5424×5356), focus views keep their own density, and OFXR's share drops by about a third (offline harness: 9.4 GB at 6780 vs 6.2 GB at 5424).

In-headset diagnostic panel (framegen profiles, drawn by OFXR): FPS, DLSS 5 state (ON with focus views and GPU ms, OFF, or ON but not applied with the reason), framegen backend and mode, app vs output FPS. Cheeky publishes a small status block (`Local\DcsVrControlStatus-<pid>`); OFXR draws it below its FPS counter. Shown or hidden in flight with a selectable key (default Alt+Shift+F12, session only) or visible from the start; the app rejects using the same key as the DLSS 5 toggle. Fork changes are kept in `patches/ofxr-djules75/*.patch` and applied by `scripts/build-ofxr-djules75.ps1` (fork tests 72/72, Cheeky 160/160). The DLSS 5 toggle now changes the setting for the session only (`set_session`), so every launch starts from the applied profile and restore no longer sees a hotkey change as a user edit.

The in-flight DLSS 5 toggle key is chosen on the DLSS 5 page (default Ctrl+Shift+F12; also Alt+Shift+F12 and Ctrl+Alt+Shift with F10, F12, Home, End or Insert, or Off). Every option was checked free in DCS's default keyboard bindings and in the user's own bindings; Scroll Lock (used to recentre VR here) and Pause are not offered. Cheeky receives it as DCSVR_NR_HOTKEY and reacts only to the exact combination.

In-flight result (2026-10-04): with the size-bijection proof the two focus views were mapped ("mapped focus accepted route=size-bijection"), DLSS-NR ran through the DX11→DX12 transport, and Scroll Lock toggled it. At "Process at render resolution" it evaluated at DCS's DLSS input size (1024×1440 for a 1764×2480 focus view with DLSS Balanced), which keeps the effect subtle. The DLSS 5 page now offers the model style (Standard, Natural, Cinematic; NrStyle), labels the processing-order switch by what it does, and no longer mentions or imports RenoDX (the same values are exposed directly). On opening, the editor shows the applied profile instead of a preset.

DLSS 5 on the Quad Views focus views: the first live run showed the focus adapter never engaged in DCS ("preserving unmapped/peripheral view" for every view). DCS draws its HUD and post-processing after DLSS, so the NGX output is never the focus swapchain image, and Cheeky records copy edges only for D3D12/Vulkan, so neither existing proof could succeed. The adapter now also accepts a conservative size-bijection proof: the Cheeky OpenXR layer exports the four submitted view sizes, and a feature is treated as a focus view only when the layout is fresh, focus and peripheral sizes differ, its output equals the focus size and exactly two focus-sized and two peripheral-sized features were evaluated in the last 250 ms. It is never used when eye identity matters (Foveated SR on or foveated NR). Every rejection is logged with its reason. Scroll Lock (unused by DCS's default bindings, checked across 110 input files) toggles DLSS 5 in flight; Alt+Shift+. stays available but is bound in Ka-50, Ka-50 III and Mi-24P. Cheeky tests 159/159.

OFXR now comes from the djules75 fork 0.2.9.1, built from source (`scripts/build-ofxr-djules75.ps1`, 69/69 fork tests) and used for every framegen profile. Upstream 0.2.1 deadlocks DCS: DCS waits for the next frame on a second thread while OFXR's second cycle calls the runtime's xrWaitFrame on the render thread, which the runtime cannot release until that same thread begins the frame. A new offline reproduction (a reproduction patch, since removed from the tree: fake runtime that holds xrWaitFrame until xrBeginFrame, DCS-style wait and render threads, Quad Views-style swapchains) deadlocks 0.2.1 with and without our deferral patch and passes with the fork (1500 frames, about 2× generated cadence, also with the D3D11→D3D12 bridge and Quad Views turbo emulation). The fork never starts a presenter thread for DCS-style D3D11 sessions, runs the runtime session on its own D3D12 device (`d3d11_bridge=1`), and creates private swapchains only for submitted swapchains, which replaces our defer-until-submitted patch. Written settings: `deep_pipeline=1`, `triple_frame_gen=0`, `d3d11_bridge=1`; NVIDIA Medium at 50% stays the default. Still to verify in the headset: that the Pimax runtime offers D3D12 for the bridge, generated-frame quality, and the Cheeky + Quad Views + OFXR chain.

Live headset results (Pimax Crystal Super, RTX 5090, Pimax runtime, 2026-10-03). Bundled Quad Views with Pimax Play's own Quad View values (periphery 0.19, focus 1.25×, focus area 0.26 × 0.37) ran at about 78 FPS with working eye tracking; the earlier defaults (periphery 0.75, focus 1.0×, 0.55 × 0.45) ran at about 37 FPS with the GPU at 99%. These are now the defaults, and "More headroom" never raises peripheral or focus resolution. OFXR frame generation does not work in DCS on this system: the NVIDIA backend reached the GPU hang (DEVICE_HUNG, nvlddmkm reset; one session ended in a 0x139 bug check), and the deferred build with FidelityFX froze at the first VR frames. OFXR's own compatibility chart lists DCS World as not working (black screen, hangs, freezes), and its README lists RTX 20/30/40 for the NVIDIA backend. options.lua is now changed only where the pipeline needs a different value (eye gaze is never changed), and not at all when nothing differs.

Launch DCS now starts the game directly: applying a profile sets `miscellaneous.launcher = false` in options.lua (restored with the profile). With the DCS launcher on, pressing Play makes DCS restart DCS.exe with `--restarted`, and that restart failed with access denied (error 5) for a process started with the profile environment, so nothing happened after the launcher.

The window has no Windows title bar, like the DCS launcher: minimize, maximize and close sit at the top of the right panel, the page heading, logo and wordmark drag the window (double-click maximizes; WebView2 non-client regions), and a 4 px frame keeps the resize edges. Maximizing fills the monitor work area exactly (WM_GETMINMAXINFO), without spilling past the screen edges or over the taskbar. The right panel is wider (360 px; 300 px on narrow windows) with even spacing, and its header shrinks on short screens.

The headset tracking type (SLAM or Lighthouse) is no longer asked for or checked: it does not change what is deployed, and the Sboys tool already owns tracking. Profiles saved with it still load.

Menus rebuilt around the three features: Overview, Quad Views, DLSS 5, Framegen & FPS (now Frame rate), Game & headset, Checks and Recovery (previously Flight setup, Frame pacing, Quality & budget, Neural tuning, Components). The DLSS 5 runtime file (nvngx_dlssnr.dll) is now the second item on the DLSS 5 page, directly under its switch, and Overview lists anything the pipeline still needs (runtime file, Sboys tracking, DCS paths) with a link to the setting. Labels are shorter and consistent: Focus movement, Focus width/height, Frame limit, Motion smoothing. Navigation shows text labels on wide windows.

Guided setup has three steps instead of five: Choose (headset route, pipeline and, with Quad Views, focus movement), Check (problems first; passed checks and file paths folded away and opened only when they need attention), and Fly (applied, with Launch DCS and the headset checks). An applied profile no longer blocks the wizard or a preview: while a profile is applied, existing destination files are not conflicts in the preview (they are checked again on the original files after the restore that Apply performs first), and a leftover file identical to ours, such as Cheeky's dxgi.dll, is never mistaken for another overlay. Switching the route to Sboys replaces Pimax native Quad Views, which Sboys cannot use, with the bundled provider. Apply restores it first, previews the new profile again on the original files, then applies it. A restore with conflicts stops before anything new is written. The service still refuses to apply over an applied profile; the replacing preview is for review only.

Pipelines are named by what they run: Quad Views + framegen, DLSS 5 + framegen (no Quad Views), and DLSS 5 + framegen + Quad Views (previously "combined focus pipeline"). Flow simplification: the headset route is chosen only with the Pimax/Sboys switch (the duplicate OpenXR runtime field is gone). The Profile menu is now a Pipeline menu that lists only the current route's pipelines without the route prefix; switching route keeps every setting and moves to the same pipeline on the other route. The panel no longer repeats the profile name or runtime as a title and chip. The Quad Views focus adapter is offered only with software Quad Views and DLSS 5 or Foveated DLSS. There is no experimental confirmation anymore: framegen, Cheeky and DLSS 5 profiles prepare without an extra switch or checkbox, and Guided setup no longer asks for consent (profiles saved with the old flag still load). The OFXR overlay and recorder moved to Frame pacing. The high-detail region is called Focus everywhere (Focus movement: Eye tracked / Fixed (centred); Focus width/height). After Preview a "Review N files" link opens the planned files; after Apply a "Restore originals" link opens Recovery.

Cheeky's `version.dll` fallback loader is no longer distributed (Microsoft Defender flags it); releases ship the three upstream Cheeky binaries instead of the archive.


Launch safety: the OpenXR loader ignores `XR_RUNTIME_JSON` and `XR_API_LAYER_PATH` in elevated processes while still honouring `XR_ENABLE_API_LAYERS`, so an elevated DCS would request layers it cannot find. Launch now refuses when the app is elevated or DCS.exe has a Run-as-administrator compatibility flag, and preflight reports it. Preflight also probes write access to the Saved Games Config folder and, when Cheeky is used, to the DCS bin folder (common under Program Files), warns about other enabled implicit OpenXR layers that load above the profile layers, and adds a manual Steam relaunch check.

Sboys gaze ordering: implicit layers always load above explicit ones, so OpenXR-Eye-Trackers sat above Quad Views and Cheeky and their gaze requests never reached it. Eye-tracked Sboys profiles now disable the implicit registration for the DCS process (its `disable_environment`) and load the same library explicitly, last in `XR_ENABLE_API_LAYERS`. A bridge without `disable_environment` is a preflight error. `scripts/test-loader.ps1` proves both orders with the real OpenXR loader and pass-through probe layers (registry redirected per process, nothing persisted): without the fix the chain is gaze → quad, with it quad → gaze. Real eye data on the Crystal Super still needs a headset test. Pimax profiles with software Quad Views now state that they replace Pimax's native quad views.

Robustness: junctions above a selected game or Saved Games folder are accepted (links inside managed folders are still rejected). An unreadable backup journal no longer breaks every command; it is reported and blocks only new deployments. A failed rollback reports both errors. Preview deletes its verified package extractions and stale ones. The neural DLL is deployed from the exact verified bytes and its signer must be organisation `NVIDIA Corporation`. Inventory matches the DCS uninstall entry by name, ignores empty install locations and accepts installs with only bin-mt. Lua parsing handles `\ddd`, `\x` and `\z` escapes, hexadecimal and leading-dot numbers, and compares numbers by value during restore. The WebView2 host name is now `dcs-vr.example`.

Build: the product version comes only from Directory.Build.props (`scripts/version.ps1`, `scripts/product_version.py`); the released distribution policy always names the matching corresponding-source archive. msvc.cmd locates Visual Studio with vswhere. The WIL package is hash-pinned. The OFXR toolchain patch appends linker flags instead of replacing them. patch-cheeky.py reads sources as UTF-8 and limits its focus-view rewrite to the target function (output verified identical).

Live DCS test without a headset (DCS 2.9.30 Steam, SteamVR null HMD, Pimax combined focus profile with fixed focus; no mission flown):
- Fixed: the Steam edition restarted itself through Steam and the new process had no profile environment (`Available Layers: (0)`, Pimax runtime). Steam-edition launches now pass `SteamAppId`/`SteamGameId`; DCS then keeps its PID, loads all three layers and uses the selected runtime.
- Fixed: Cheeky rewrites `CheekyFoveatedDLSS.ini` on first start (defaults, float32 formatting), which blocked every later launch check and made restore report a conflict. Owned INI keys are now compared by value.
- Fixed: restore left Cheeky's runtime logs and an empty `CheekyFoveatedDLSS` folder in `bin`. Declared component logs are now removed with the component.
- Verified in DCS: the Cheeky loader and host load and hook NGX; Quad Views reports "Session is using quad views" and DCS creates four swapchains (1392×1544 peripheral, 1020×928 focus); with Cheeky + Quad Views the VR session submits frames without errors.
- Fixed: Quad Views + OFXR failed on SteamVR. OFXR created three private runtime swapchains for every application swapchain, including the four quad views that Quad Views composites itself, so Quad Views' full-FOV stereo swapchain returned `XR_ERROR_LIMIT_REACHED` and every frame then failed. `patches/ofxr/defer-until-submitted.patch` adds `[ofxr] defer_until_submitted=1`: private swapchains are created at the first `xrEndFrame` that submits a swapchain to the runtime. Profiles with software Quad Views and framegen deploy this source-built layer (`components/ofxr`, hash-verified) and set the option; other profiles keep the official OFXR build. Verified in DCS: three layers, 10 swapchains deferred, generation prepared only for the submitted stereo pair, 0 frame errors over about 8,900 frames. OFXR's 38 native tests pass (option off by default).
- Review follow-ups: deferred OFXR never creates generation for unsubmitted swapchains, also after a menu change, and creates nothing while framegen is off or manually stopped. Journal entries record their authorized root, so links below bin/Config/managed folders are refused again at apply and restore time. The neural DLL is verified from a private copy of the bytes that are deployed. Runtime-log cleanup is best effort. Steam-edition launches require Steam to be running. A missing Sboys gaze bridge is a visible warning (Quad Views then keeps a fixed focus region). Lua escapes follow DCS's Lua 5.1. INI comparison is section-aware.
- Re-verified through the product path (`apply`, `launch`, `restore` from the rebuilt release): DCS stays the launcher's child (no Steam restart), SteamVR runtime, three layers, 0 frame errors over about 26,800 frames; restore completed without conflicts and removed Cheeky's logs and folder.
- Stability (0.4.2 release, product `launch`, DCS main menu in VR on the SteamVR null HMD): 31 minutes, DCS working set 4,399 → 4,406 MB, 0 frame errors, 0 OFXR failures, no SteamVR termination; restore completed without conflicts.
- Interface: launcher theme revised (briefing banner with profile chips, clickable ON/OFF pipeline stages, numbered Preview → Apply → Launch, severity labels). WCAG AA contrast verified for all text colours.
- Not yet exercised: synthesized frames and DLSS-NR evaluation. The DCS main menu submits no projection layers (`projection_mapping = no_projection_views`), and starting a mission needs one click in the interface.

Interface: optional launcher theme (`ui/theme.css`, original `ui/keyart.svg` artwork) with glass panels, condensed type and a dominant launch control. Remove its `<link>` in index.html to restore the previous look.

Auto no longer leaves 2× on a single hitch (OFXR fork patch 0005). Flights on 0004 ran 2× cleanly (99.7–99.9 % of refreshes with a new frame) but went back to 3× every time one DCS frame ran long (52–100 ms): that frame left two generated frames unwritten 20 ms apart, and two missed slots in 0.75 s was the whole test, so each hitch became a 2×→3×→2× round trip with a re-phase each way. Missed slots now count as episodes (misses within 100 ms of an episode's first belong to it) and it takes three within 2 s; frames over 250 ms (pause, loading) are not throughput samples. New Frame rate option "Smoothness buffer (2×)" writes OFXR's `deep_pipeline` (on by default, as before): off saves one refresh of latency in 2× at the cost of absorbing fewer DCS frame-time spikes; 3× always runs without it.

# 0.4.1 preview

Adds a dedicated WebView2 Frame pacing page with preserved, runtime-headroom, refresh-matched and custom DCS rendered FPS caps. Matching adapts to framegen: 90 Hz selects 45 rendered FPS with OFXR, 90 without it. Fractional caps are retained. Desktop VSync is independently optional. No image-quality values change automatically.

Cadence illustrations distinguish rendered caps from calculated fresh-frame ceilings. Diagnostics record manually checked external/background limits and runtime motion smoothing, report RTSS processes and inspect legacy autoexec.cfg without executing it. Preview lists exact Lua scalar changes; backups, launch validation and recovery include managed caps. Changed or newly created autoexec files invalidate saved launch checks. Existing profiles preserve limits by default.

The five-step wizard preserves FPS choices, displays derived caps and includes pacing in preflight. Native verification adds a delayed-application limiter fixture against both the source-built and exact bundled OFXR DLL. Physical headset timing and real DCS limiter interactions remain for live validation. See FRAME_PACING.md.

# 0.4.0 preview

Adds a five-step WebView2 guided setup with explicit runtime/test-stage choices, detected paths, native file browsing, automatic prerequisites, review, and a first-flight checklist. Current quality values remain exact; cancellation before using the setup does not change the draft. Missing prerequisites block wizard progression; headset observations remain manual and unverified.

Preflight checks runtime x64 architecture, C++ 14.50 libraries, NVIDIA optical-flow availability, signed neural runtime and component hashes, active recovery, Sboys driver registration/blocking and the SteamVR gaze bridge. Inventory now follows Steam libraryfolders.vdf and Windows Saved Games known-folder redirection. Diagnostics exports fresh readiness results; CLI readiness exposes the same checks.

Sboys is an official pinned download/import rather than a bundled private binary. Prepared original files are hashed again before opening its GUI. Install.cmd checks payload integrity and obtains missing signed Microsoft prerequisites. Added redistribution policy and missing dependency notices; excluded general-purpose vendor build binaries from the corresponding-source ZIP. Application upgrades now journal removal of obsolete owned payloads and roll back failed removal; edited/unowned files are preserved. Rendering components and quality defaults are unchanged. Live DCS/headset validation remains required.

# 0.3.0 preview

The default GUI is now local HTML/CSS/JavaScript in Microsoft Edge WebView2. The old WPF settings screens have been removed; the native window hosts the browser and file dialogs. The .NET deployment, preview, validation and transactional recovery services are retained.

Added an original aviation briefing design inspired by DCS's graphite interface, with amber selection markers, technical aircraft artwork, six clear pages, searchable settings, Ctrl+K and Ctrl+1–6 shortcuts, exact numeric entry alongside sliders, short transitions and reduced-motion support. Compact and 150%/200% display-scaling layouts keep the workflow visible. All quality controls remain customizable; optional tuning changes are reviewed before selection and can be undone.

Web messages use a serialized native command channel. Apply requires a native-owned preview token and the exact reviewed profile/paths; edits invalidate it. Runtime/provider hashes and backups remain verified by the original services. The web UI uses packaged local assets with no remote fonts or JavaScript dependencies. Minimizing the app requests WebView2 suspension and restoring resumes it.

Real WebView2 verification uses a hidden HWND and isolated game folders, exercising UI controls and the native bridge. Screenshot renders cover six pages at four size/scaling combinations. Packaged deployment tests additionally use the supplied signed neural runtime on both routes. These checks do not execute DCS, activate VR drivers, certify headset quality or test real desktop file dialogs. WebView2 Evergreen Runtime is required; .NET and the SDK loader are included.

# 0.2.3 preview

Added a Quality & budget panel with optional presets, exact change previews, undo and custom focus resolution/sharpening/blending and NVIDIA flow preset/bidirectional controls. Existing profiles retain their original quality defaults. The quality-preserving preset changes only the OFXR recorder and FPS overlay. DCS's native SR quality and render resolution are preserved.

Added a reproducible RTX 5090 benchmark of real neural rendering, exact composition shaders and production stereo optical flow, with repeated runs up to 6144-pixel composed textures per eye. Zero neural failures and steady-state neural codec recreations. Timing variability is flagged separately from correctness. These are offscreen GPU stage costs, not DCS FPS or a cockpit-quality certificate. See PERFORMANCE.md for measurements and exclusions.

# 0.2.2 preview

Adds a styled Neural tuning tab with tone, local/skin structure, mask, UI, colour, HDR, depth and motion controls. Compatible RenoDX INI settings can be imported atomically, reset and saved with profiles. Unsupported keys are reported explicitly. Neural imports now require the implemented 310.8 runtime contract.

Real NVIDIA DLSS-NR, Quad Views composition shaders and OFXR stereo optical flow pass together on the RTX 5090 in an offscreen GPU fixture, including changed neural/synthetic pixels and preserved peripheral/real-frame content. This does not certify DCS's DX11 hooks, the complete OpenXR session, headset output or live gaze. See NEURAL_TUNING.md and VALIDATION.md.

# 0.2.1 preview

This is a locally built Windows x64 preview for offline review and the first user-run headset validation. It includes the application runtime and pinned mod packages; it is unsigned.

Changes from 0.2.0:

- Added live profile checks with actionable errors and a permanently visible experimental-mode control.
- Improved compact layouts, keyboard focus, accessible names, disabled controls, coverage ownership, diagnostics, and recovery feedback.
- Fixed custom profile selection, imported coverage values up to 100%, loss of numeric precision, duplicated preset entries, and neural-runtime paths disappearing when switching presets.
- Moved startup inventory work off the UI thread and guarded failures so unavailable paths or backup ledgers do not escape the interface.
- Validate profiles before importing packages; enforce the single-profile rule while holding the transaction lock.
- Record runtime/provider dependencies in new launch profiles and reject changes before starting DCS. `launch-check` verifies the installed contract without executing the game.
- Make CLI restore return a nonzero exit status for unresolved conflicts and report invalid data cleanly.
- Added launch and concurrency regression checks plus 24 offscreen WPF state checks and nine interface views.

Combined-pipeline changes retained from 0.2.0:

- Added experimental combined focus profiles for the original Pimax runtime and SteamVR/Sboys.
- Adapted the pinned Cheeky source to process proven focus outputs from a four-view application while preserving peripheral SR and the application's submission.
- Added routing through exact resources or observed copies, including proven single-mip focus array slices; invalid or ambiguous layouts keep original DCS processing.
- Added temporal recovery on mapping loss and fixed a reproduced full-chain pre-instance extension-query crash.
- Kept software composition before OFXR in the combined profiles. Native Pimax Quad Views + Cheeky remains rejected.
- Redesigned the WPF interface with consistent dark colors, a vector flight mark, a two-eye coverage illustration, pipeline cards, compact-window layouts and a recovery empty state.
- Exposed neural working scale, processing order and NVIDIA optical-flow resolution in the GUI. Inactive provider coverage controls are disabled.
- Added native policy/real-layer tests and packaged combined-profile deployment/restoration and component-tamper checks.
- Documented alternative approaches, the selected implementation and precise offline/headset validation boundaries.

Retained features:

- English WPF interface and documentation.
- Original Pimax and Sboys/SteamVR profiles, with runtime selection scoped to the launched DCS process.
- OFXR NVIDIA and FidelityFX configuration, diagnostic logging, and FPS overlay selection.
- Cheeky stereo foveated DLSS and optional user-supplied DLSS 5 with DX11/DX12 Transport.
- Bundled software Quad Views with private per-process settings, plus native Pimax selection.
- Compatibility validation, explicit manifests, existing-loader collision checks, and verified package extraction.
- Transactional game-mod installation, rollback, selective DCS options restoration, and conflict preservation.
- Read-only inventory, local diagnostic export, CLI commands, and verified application installation/update/uninstall.

Known limits:

- No DCS mission or headset test has been run. Rendering quality, timing, gaze delivery, and performance gains are unverified.
- The combined focus path is a local source adaptation, not upstream Cheeky Quad Views support or a certified DCS rendering session. It requires the bundled software compositor.
- Neural rendering is limited to mapped focus views. Differences against native peripheral rendering may be visible at the moving focus boundary.
- Unknown/multiple-mip layouts, unproven copies and ambiguous resources do not receive adapted processing. Native Pimax composition requires a different integration.
- DLSS 5 requires a compatible signed NVIDIA runtime supplied separately.
- Sboys installation, activation, calibration, and distortion are handled by its official GUI; they are outside the manager's game-mod backup transaction.
- Native Pimax fovea sizing is controlled by Pimax. An alternative unpatched Quad Views provider retains its own settings.
- The installer must run from the extracted release, outside its destination. Keep the game-mod backup directory until every profile is restored.
- Upstream desktop overlay/input and tray lifecycle tests were intentionally excluded.

See `VALIDATION.md` for the exact verification scope and `FIRST_FLIGHT.md` for the remaining headset acceptance procedure.

Performance without quality changes (offline-verified; savings are estimates until measured in flight):
- No more coloured squares and FPS counter by default: the OFXR overlay starts off (the diagnostic panel stays on its key). Cheeky's eye calibration is disabled when the DCS quad-focus adapter is active, since Quad Views owns eye tracking.
- Cheeky keeps a focus view's DLSS 5 resources through transient rejections (stale snapshot or layout, incomplete census) for up to 2 s after the last proof, instead of releasing and rebuilding them; this removes the 81–622 ms hitches and history resets seen in DCS logs. Definite rejections (size change, session change, other reasons) still release at once. Freshness window 250 ms.
- One D3D11↔D3D12 transport texture set per view instead of three (about 420 MB less for two focus views); command allocators and fences stay per slot.
- DLSS 5 without Cheeky's foveated SR now runs on DCS's own DX11 DLSS result and adds only the DLSS-NR pass, instead of re-running super resolution in a private D3D12 feature with extra copies and a composite pass. NR codec entries idle for 120 calls are released; depth conversion views are cached.
- OFXR fork: after 30 frames in which a swapchain is released but never submitted (DCS's four quad-view swapchains under Quad Views), the bridge stops copying it to the runtime and frame generation stops capturing it (about 87 MB of copies per frame). A swapchain that is submitted again gets one catch-up copy and frame generation restarts its history. Fork tests 73/73.
- Bundled Quad Views reads full-image, single-slice source images directly instead of copying them to flat textures each frame (pixel-identical; copies stay for sub-rectangles and arrays).

Latency with frame generation (OFXR fork patch 0003; measured on the previous release: ~88 ms from DCS's frame start to the real frame in 3×, ~55 ms in 2×):
- Generated frames: Auto is the new default. OFXR measures DCS's real work per frame (CPU and GPU, not the paced interval) and runs 2× while DCS can hold half the refresh rate with margin for 3 s, switching back to 3× as soon as it falls behind; switches are at least 5 s apart and use the fork's live switch (one frame without generated frames). The diagnostic panel shows "2x auto" / "3x auto".
- The 3× release-delay tuner, stuck at zero on the Pimax runtime, now judges lateness at the generated frame's own slot and probes again; expected 8–10 ms less in 3×.
- DCS is told the time its real frame is actually displayed (measured, in whole refresh periods; +55.6 ms in 3×, +33.3 ms in deep 2× at 90 Hz) so it predicts the head pose for that moment and the runtime warps less. `display_time_correction=0` turns it off.
- Reflex is not used: VR frames never go through Present and the queue is inside the frame-generation bridge, so it would gain about 3 ms at most.

Adaptive frame generation decides on throughput (OFXR fork patch 0004): CPU per DCS frame (interval minus time blocked in the layer) and GPU per DCS frame (timestamps around DCS's D3D11 frame plus the layer's synthesis and copies), instead of the end-to-end latency that kept it in 3× even with headroom. The 3× release delay on the Pimax runtime is driven by measured slack, raising by the room it finds and backing off by the shortfall. New flight-log record `adaptive_throughput`.

DLSS 5 area (DLSS 5 page, Quad Views focus adapter): Whole focus area (default), or the central 80 %, 70 % or 50 % of the focus view, feathered back into DCS's image over 6 % per side. Measured on an RTX 5090 at 1764×2480 per eye: 10.75 ms per frame for the whole area, 7.9 ms at 80 %, 6.35 ms at 70 %, 4.8 ms at 50 %. DCS's own DX11 DLSS keeps running; the region is fixed and centred, and Quad Views already centres the focus view on the gaze. Batching both eyes into one NR call was measured at 0.1 ms saving and not adopted.

Interface clean-up: the optional quality presets (Keep visual quality / Balanced / More headroom / Full detail, with Review changes and Undo tuning) are removed with their backend (`PerformanceTuning`, the `tuningPreview`/`tune`/`undoTune` bridge actions); every quality value is set on its own page. Also removed: the overview metric cards (the Quad Views pixel estimate now sits under its coverage preview), the self-reported "Other limiters" and "Motion smoothing" answers (preflight lists both as checks you do yourself; old answers are ignored), the unused Sboys driver folder, the R/G cadence strip, the leftover RenoDX import action, and the permanent "needs a DCS test" warnings for frame generation and DLSS 5. Rarely changed settings are folded at the foot of their card (alternative Quad Views provider, OpenXR runtime override, in-headset diagnostics, advanced DLSS 5 image controls with Reset to defaults); the Sboys driver card shows only on the Sboys route; Foveated DLSS has its own card; Checks shows the files Apply will write right after the problems; "Framegen & FPS" is now "Frame rate" and the profile name says "Frame generation" and "CPU Boost"; long help texts are shorter and defaults are marked in the menus.

CPU Boost (opt-in, off by default): while DCS runs, a separate `DcsVr.Cli boost` process raises DCS to the chosen priority (Above normal by default) and gives it every CPU, confines the VR runtime/headset services and listed background apps to the slower cores, optionally closes listed apps, and restores exactly what it changed when DCS exits or on Ctrl+C. It is its own process so it outlives the app, runs single-instance, never touches a process that is not in the plan, and never confines DCS's launchers or ancestors (confining them would confine DCS, which inherits their affinity). The core ranking comes from DCS's own CPPC classification in `dcs.log` (render vs common cores, performance classes); on a CPU with no usable ranking it changes DCS priority only and says so. The CPU Boost page previews the exact plan (which processes, which cores, what needs administrator rights) before launch, and the running helper writes `%LOCALAPPDATA%\DcsControl\boost\status.json` and `boost.log`. The optional prefetch fix (Off / Observe / Skip, Skip by default when Boost is on) is loaded by DCS itself as `bin\dxgi2.dll` through the Cheeky `dxgi.dll` loader and drops terrain prefetch calls repeated within 1 s; the prototype measured 1.7 CPU cores freed and 3–5 % more FPS when CPU-bound, no change when GPU-bound (single-player only). See docs/PERFORMANCE.md.

Bug-fix round (reviews of Boost, interface and deployment):
- CPU Boost: follows DCS through its Steam self-restart (PID is a hint; matched by executable path; 5-minute timeout releases the helper); reads dcs.log while DCS writes it (shared read, first 64 KB) so the core ranking is applied in flight; one wildcard matcher (`platform_runtime_*_service` now matches); DCS, the helper, DCS's real ancestors and protected system processes are never touched and validation rejects patterns that would match them; restore also runs on console close, logoff and shutdown, and the elevated helper starts hidden; processes keyed by PID and start time; one process snapshot per rescan; apps to close get a 5-second graceful close; more than 64 CPUs or several processor groups ⇒ priority only. Apply and restore are refused while a running DCS uses the files, also through junctions, a moved Saved Games folder and the managed layer folder.
- Prefetch fix: yields only when skips really come back to back (no periodic 15 ms sleeps on paced threads); touches only the game's own modules and only committed read-write pages; pins modules during the scan and contains faults; replaces GetProcAddress results only for the system function; pins itself; byte-reproducible build, rebuilt and tested by every release.
- Interface: profiles saved before "Focus area source" existed keep their own values; "Applied" is shown only when the draft matches the applied profile's content; imports are settled like the checklist before validation; the right panel fits at 1320×920 (compact footer, Reduce motion moved to the left rail); DLSS row and overview agree when Foveated DLSS is on alone; the applied profile at startup uses the applied DCS paths; profile.json keeps your own values (converted Pimax values go to the provider config and pimax-fovea.json); default focus 0.57 × 0.34 at 1.125× with periphery 0.19; Apply refuses if Pimax Play changed since Preview; Pimax native comes back after DLSS is turned off; invariant number formatting.
- Deployment: a replacing preview hides only the applied profile's own files; a leftover loader of ours is backed up and replaced instead of failing; runtime logs are removed even when their DLL was deleted by hand.

Frame generation pacing (OFXR fork patch 0006) and prefetch window: in 3× flights the Pimax runtime reported about 30 missed and 30 discarded frames per second because the first generated frame after each real frame waited for DCS's late next frame. OFXR now times every submission against the runtime's frame wait, counts late ones per kind, backs the release delay off when the first generated frame is late, and in 3× skips that frame (re-presenting the last real frame on time) while it cannot make its slot, with hysteresis; `late_frame_skip=0` turns this off. Auto counts only shader work (the optical-flow engine wait is logged separately), copies of composited images into runtime images nobody shows are skipped while generation runs (catch-up copy before any submission that names them), history buffers are created only for swapchains that generate, and the D3D11↔D3D12 bridge uses one sync counter per direction (a shared counter could move backwards and hang the GPU in unit tests). The prefetch fix now skips repeats within 5 s (was 1 s), and the OFXR diagnostic log keeps up to 128 MB.

Frame generation (OFXR fork patch 0007): the smoothness buffer (`deep_pipeline=1`) now also applies to 3×, so a DCS that holds 30 FPS gets its first generated frame on time (it re-presents the previous real frame once and takes a second slot only under sustained lateness); Auto measures DCS's real work (holds on every app thread subtracted, GPU busy time from Windows' GPU scheduler counters instead of the frame span) and probes 2× every 20 s from a stable 3×, keeping it only if DCS holds it (backoff 40 → 80 → 120 s); bridged sessions give the Pimax runtime a queue of their own so each submission waits only for the work it shows (the shared queue made already-finished frames reach the runtime 7–10 ms late); optional VRAM line in the diagnostic panel (`diag_vram`). New `[ofxr]` keys `adaptive_probe` and `own_binding_queue` (both default on).

Robustness round: Launch DCS checks the restore of the applied profile without writing before replacing it, so an edited file now stops the launch with the profile intact instead of leaving it half restored, and the profile's own options.lua keys that DCS rewrote (Max FPS) are set back in place; Last flight counts only Cheeky's last session and never crashes on malformed logs (unexpected errors go to `app.log` and are reported without closing the app); the dcs.log head is read off the UI thread and cached; Ready to fly also compares the DCS install and options.lua; key capture refuses the Windows key and keys without a key code, and DCS default-binding warnings follow the keyboard layout; an unreadable job object makes the DCS launcher check a warning instead of a block; the smoothness buffer stays editable in 3× and Auto; the focus source reads "From Pimax Play's settings" on both routes.

VRAM and GPU without image changes (OFXR fork patch 0008, Cheeky): frame-generation history is read in place from the bridge's shared images (no 3-slot copy ring per eye: about 667 MiB and 0.29 ms per rendered frame), bridged colour swapchains keep no runtime images while generation runs (created on the first pass-through frame, released 5 s after the last; about 667 MiB plus about 130 MiB for Quad Views' internal swapchains), and the final generated-frame draw covers only the lens visibility mask when the runtime offers XR_KHR_visibility_mask (about 0.13 ms per frame in 3×); measured 6064 → 4596 MiB in the DCS-shaped harness. Kill switches `history_in_place`, `lazy_runtime_swapchains`, `visibility_mask` (default 1). Auto: a return to 3× within 20 s of a probe counts as a failed probe; the 3× release tuner and display-time correction follow the deep slot actually taken. Cheeky: with DLSS 5 before upscaling, NR runs in place on the upscaler's input (three textures and copies less, 47 MiB, bit-identical), DCS's own DX11 DLSS features for the focus views are created only when first needed, and every DX11 feature create, first evaluation and release is logged with VRAM.

3× always aims for 90 fresh frames (OFXR fork patch 0009): the late-frame skip is off by default (`late_frame_skip=0`, opt-in last resort only once the pipeline can take no more slots); the 3× smoothness buffer can grow to 4 slots (up to 55.6 ms for the first generated frame) when DCS's frames take longer, judged on frames handed over late or drawn late; a mission load (≥ 1 s without frames) resets the adaptive state, probe backoff, release tuner, depth slots and display-time correction, waits 2 s, then probes 2× after 4 s; probes count a frame as missed only if it is still undrawn at the next slot. In the 5 Oct 23:22 flight light missions ran 89.7 fresh fps once the buffer had two slots, while the skip held the heavy and the reloaded light mission at about 60.
