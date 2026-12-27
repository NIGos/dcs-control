# Installation and guided setup

Run `DcsControl-<version>-Setup.exe` (recommended): it lets you choose the install folder and the Start menu / desktop shortcuts, verifies the payload, installs the app for the current user with an entry in Settings → Apps, and offers to open it. **Uninstall DCS Control** (Settings → Apps) removes it again. Or extract the binary ZIP (keep its corresponding-source ZIP alongside it) and run **Install DCS Control.cmd**, or start `DcsControl.exe` directly; that installation gets a Start menu shortcut. It checks WebView2 and the Microsoft C++ x64 runtime (14.50 or newer). Missing prerequisites are downloaded from Microsoft, checked for a valid Microsoft signature and installed. Internet access and Windows elevation may be needed for the C++ runtime. Neither VR drivers nor game mods are activated by application installation.

On this development PC the prerequisites are already present. Their missing-prerequisite installation branches have not been exercised on a clean Windows machine. For an offline PC, obtain the official Evergreen WebView2 standalone installer and C++ x64 runtime in advance. Do not substitute the Edge browser for WebView2 Runtime. The self-contained package includes .NET.

Open **Guided setup** on Home (or at the top of the Setup page):

1. **Choose**: the headset (Pimax headset, Pimax through SteamVR, Meta Quest 3, Meta Quest Pro, SteamVR headset or Meta Quest (Link); the one in use is preselected), the features (Engine Optimizations, CPU Boost, Quad Views, DLSS 5, frame generation; or Optimizations only for a monitor or another headset) and, for pipelines with Quad Views, eye-tracked or fixed focus. Your current quality values are kept. Changing routes clears a runtime override that belonged to the previous route.
2. **Check**: the app checks files, runtime architecture, package hashes, the neural DLL signature/version, Sboys registration, SteamVR add-on blocking and the gaze bridge. Problems are listed first; passed checks and file paths are folded away and open by themselves when a path is the problem. DLSS 5 needs your signed NVIDIA nvngx_dlssnr.dll (tested contract 310.8). NVIDIA does not offer it for download on its own, and the app cannot provide it or point you to one. Nothing is written in this step.
3. **Fly**: start the headset software and press **Launch DCS** here. It is the same button as in the top bar: the checked profile is written over whatever is applied (originals are backed up the first time a file is written), and DCS starts (DCS skips its own launcher window while a profile is applied) so DCS receives its private OpenXR environment. Keep Steam running for the Steam edition, and run neither DCS nor the app as administrator. The headset checks listed there need your eyes; they are never reported as automatic passes. **Back to stock DCS** (Help, Stock DCS) puts the original files back at any time.

Closing the wizard before **Launch DCS** writes nothing and leaves your settings and their quality values as they were.

## Pimax Play route

Install Pimax Play from its official distribution and verify the headset works there. The original runtime should be detected as PiOpenXR_64.json. Use Pimax Play OpenXR for Crystal Super; the older third-party PimaxXR runtime does not support this headset. The wizard's combined stage chooses our bundled software Quad Views compositor. Leave Quad Views **on** in Pimax Play (with eye tracking): that is the tested setup. The bundled Quad Views takes DCS's quad views over from Pimax's own, so DCS only ever sees the bundled one, and the app reads your Pimax Play Quad View values. Only the provider choice in the app matters: select Bundled, not Pimax native, for DLSS 5. (Pimax native as the provider cannot host the DLSS 5 focus adapter.) Provider-specific settings must be checked in Pimax before the headset session; the tool does not silently change them.

For eye-tracked focus, enable and calibrate eye tracking in Pimax and verify that the focus region actually follows both eyes. Fixed focus is an explicit alternative and retains the configured image-quality values.

## Checks for the launch

- **Standard user launch**: error when the app is elevated or DCS.exe has a Run-as-administrator compatibility flag; elevated processes ignore the private runtime and layers.
- **Write access**: error when the Saved Games Config folder, or the DCS bin folder for Cheeky profiles, is not writable as the current user (common under Program Files). Launch DCS asks Windows for the permission itself (one prompt), and Checks has a Grant access button; never elevate the app instead.
- **Other VR add-ons (OpenXR layers)**: warning listing other enabled OpenXR layers; they load before the profile's layers.
- **Steam edition launch**: manual reminder to keep Steam running and confirm the layers loaded (`Available Layers` in dcs.log).
- **Gaze bridge**: on the Sboys route the profile loads OpenXR-Eye-Trackers explicitly below Quad Views; without a bridge, eye-tracked focus falls back to a fixed region (warning).

## Sboys / SteamVR route

1. Install SteamVR and establish a working headset connection. Sboys requires **Pimax EVO for SLAM/P2 tracking**; Lighthouse can use EVO or Pimax Play.
2. Choose **Pimax through SteamVR** as the headset, then open Setup, DCS and headset. Under Sboys driver, choose **Download and verify** or **Import ZIP**. The app pins 1.3.1 and checks the archive SHA-256 before extracting it to `%LOCALAPPDATA%\Programs\CustomHeadset-1.3.1`. SteamVR runs the driver from that folder: do not move or delete it while the driver is installed. It downloads directly from the official release; the binary archive is not bundled with this release because it includes private functionality without an established redistribution grant.
3. Choose **Open Sboys tool**, open its **About** page and install/reinstall its driver. Configure the Crystal Super Micro OLED profile, tracking, IPD and distortion there. This external driver installation has its own lifecycle and is not part of the DCS mod recovery journal.
4. Confirm CustomHeadsetOpenVR is enabled in SteamVR Manage Add-ons and that tracking works. Press **Check this PC** under Help, Checks; the tool checks registration plus the driver DLL, not merely an extracted directory. Prepared package files are checked again before opening its GUI.
5. Dynamic OpenXR gaze requires a valid gaze provider. Quad Views documents OpenXR-Eye-Trackers for the original Crystal on SteamVR. That archived guide does **not** establish Crystal Super compatibility. Verify its test application and your hardware/provider combination. If gaze is unavailable, explicitly choose Fixed focus for the initial tests. An enabled DLL alone cannot establish valid eye data.

The manager chooses the OpenXR runtime for its DCS process; it does not activate Sboys merely because the route was selected, or change the global runtime. An existing unrelated OpenXR layer can still affect the process. Review detected layers and competing overlays/injectors if the live result differs from the preview.

## Meta Quest 3 route

1. Install the Virtual Desktop Streamer. DCS Control finds its OpenXR runtime, VDXR, under Program Files or among the registered OpenXR runtimes; without it, Checks says "Virtual Desktop's OpenXR runtime (VDXR) was not found".
2. Connect the Quest 3 in Virtual Desktop and set the OpenXR runtime to VDXR in the Streamer app. Set the refresh rate there (72, 80, 90 or 120 Hz) and use the same one in DCS Control. Keep Synchronous Spacewarp off: it halves the frame rate.
3. The route uses a fixed focus (the Quest 3 has no eye tracking) and never reads Pimax Play. Pupil shift, Depth boost, Eye-focus blur and the eye-tracking options are off or hidden.
4. **Meta Quest Pro** is the same route with eye tracking (profile `questPro`): the focus follows the eyes from 0.50 × 0.50, and the refresh rate ends at 90 Hz. VDXR offers `XR_EXT_eye_gaze_interaction` and `XR_FB_eye_tracking_social`; it has a gaze only while Virtual Desktop forwards the tracking data to the PC. A user flew it with 0.8.0 and 0.8.1: the focus follows the eyes.

As on the other routes, the manager sets VDXR for its own DCS process only and does not change the global OpenXR runtime.

## SteamVR headset route

For a headset with its own SteamVR driver (profile `steamVrHeadset` on the Sboys runtime kind). It uses SteamVR's OpenXR runtime like the Sboys route, without the Sboys checks, the gaze bridge and Pimax's settings.

1. Start SteamVR with the headset. **Read settings from this PC** names the driver that runs it.
2. The focus starts fixed at the Quest 3's values. Eye tracked uses SteamVR's own `XR_EXT_eye_gaze_interaction`; SteamVR offers it without an eye tracker too, and then the focus stays in the center.
3. Frame generation hands its frames over by the compositor's own start (`compositor_pacing` in [OFXR_LIMITS.md](OFXR_LIMITS.md)). Not tried in a headset yet.

## Meta Quest (Link) route

For a Meta headset over the Link cable or Air Link (profile `metaLink` on the Virtual Desktop runtime kind).

1. Install Meta Horizon Link. DCS Control finds Meta's OpenXR runtime (`oculus_openxr_64.json`) from the registered runtimes; without it, Checks says so.
2. The focus starts fixed at the Quest 3's values. Eye tracked needs a Quest Pro and a Meta developer account.
3. Set the refresh rate used in Meta Horizon Link, and keep Asynchronous Spacewarp off. Not tried in a headset yet.

## Readiness and recovery

Checks, under Help, looks at the current settings; **Check this PC** adds the runtime, drivers, write access and headset checks. **Save a text report** (Help) saves the settings, the checks and what was detected. **Back to stock DCS** (Help, Stock DCS) puts every file DCS Control changed back in one step (`DcsVr.Cli.exe status` and `DcsVr.Cli.exe restore` do the same from a console). A fresh report is also available without opening the GUI:

```powershell
./DcsVr.Cli.exe readiness --profile profile.json --out readiness.json
```

Exit status 2 means automatic preparation has blockers. Before launch, saved file/settings and external runtime/provider hashes are checked again. This does not certify the headset, gaze or private vendor services. Check again after changing drivers or runtime versions.

Use [FIRST_FLIGHT.md](FIRST_FLIGHT.md) for the detailed live acceptance procedure, including focus-hook trace evidence and both-eye presentation. Passthrough rendering, an accepted neural call, a rising FPS counter or a successful installer is not proof that the complete combined pipeline works.

## Official references

- [Microsoft WebView2 deployment](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/distribution)
- [Microsoft C++ runtime](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist)
- [Sboys 1.3.1 release and tracking requirements](https://github.com/sboys3/CustomHeadsetOpenVR/releases/tag/1.3.1)
- [Sboys source and private-component notice](https://github.com/sboys3/CustomHeadsetOpenVR/tree/1.3.1)
- [Quad Views Pimax setup](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Pimax-Crystal)
- [Archived OpenXR gaze bridge Crystal setup](https://github.com/mbucchia/_ARCHIVE_OpenXR-Eye-Trackers/wiki/Pimax-Crystal)


## FPS limits before a live test

Open Picture, **Frame generation** and confirm the headset refresh rate under DCS frame limit. **Frame limit** is *Keep* by default; with *Only when needed* (the default) DCS Control sets DCS's limit to the refresh rate (90 FPS at 90 Hz). *Match refresh* renders only the frames the headset needs: the full refresh rate, or half or a third with 2× or 3×. Check other limiters and motion smoothing yourself (NVIDIA Max Frame Rate, RTSS, Pimax Smart Smoothing, SteamVR motion smoothing); Checks lists them under To check, and **Files Launch DCS writes** (Help) lists the exact limit and VSync changes before you launch. See [FRAME_PACING.md](FRAME_PACING.md) for the full comparison and recovery procedure.
