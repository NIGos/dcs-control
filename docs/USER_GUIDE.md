# DCS Control — User Guide

**Version 0.8.4-preview (early beta).** This guide is for pilots. It explains what the app does, how to set it up and how to get help. Developers: see [Building DCS Control](BUILDING.md). A printable book with a Quick Start and numbered screenshots: **[User Manual (PDF)](https://github.com/NIGos/dcs-control/releases/download/v0.8.4-preview/DcsControl-0.8.4-User-Manual.pdf)**.

> **Early beta.** Every file DCS Control changes is backed up and can be put back with one click (**Back to stock DCS**), so trying it is safe. The gains in this guide are a guide only: they depend on your PC, the mission and the view. Please read [Requirements](#requirements) and [Launch DCS](#launch-dcs) before your first flight.

![Home with the last flight](screenshots/overview-last-flight.png)

## Contents

- [New in 0.8.4](#new-in-084), [0.8.3](#new-in-083) and [0.8.2](#new-in-082)
- [What the app does](#what-the-app-does)
- [Requirements](#requirements)
- [Install](#install), [Updates](#updates) and [DCS versions and notices](#dcs-versions-and-notices)
- [First run](#first-run): [Read settings from this PC](#read-settings-from-this-pc), [Guided setup](#guided-setup), [The window](#the-window), [Optimizations only](#optimizations-only-any-other-headset-or-no-vr), [Quest 3 through Virtual Desktop](#quest-3-through-virtual-desktop), [Pico 4](#pico-4), [Quest Pro through Virtual Desktop](#quest-pro-through-virtual-desktop), [SteamVR headset](#steamvr-headset), [Meta Quest (Link)](#meta-quest-link)
- [The pages](#the-pages), in the order of the page list:
  - [Home](#home)
  - Performance: [Engine Optimizations](#engine-optimizations), [CPU Boost](#cpu-boost), [Flight helpers](#flight-helpers)
  - Picture: [Quad Views](#quad-views), [Frame generation](#frame-generation), [Fast head-turn compensation](#fast-head-turn-compensation), [DLSS](#dlss), [DLSS 5](#dlss-5), [Foveated Super Resolution](#foveated-super-resolution)
  - Color and vision: [Color](#color), [Light fixes](#light-fixes), [Night vision and glare](#night-vision-and-glare), [G vision](#g-vision), [Eye-focus blur](#eye-focus-blur)
  - Depth: [Far depth](#far-depth), [Depth boost](#depth-boost), [Eye distance](#eye-distance), [Pupil shift](#pupil-shift)
  - Sound: [3D headphone audio](#3d-headphone-audio)
  - Keys and panel: [In-flight keys](#in-flight-keys), [Headset panel](#headset-panel)
  - [In flight](#in-flight), [Last flight](#last-flight), [Presets](#presets)
  - [VR add-ons](#vr-add-ons), with [VectorXR head rotation](#vectorxr-head-rotation)
  - Setup: [DCS and headset](#dcs-and-headset)
  - Help: [Help](#help), [Checks](#checks), [Stock DCS](#stock-dcs)
- [Launch DCS](#launch-dcs) and [Live changes while DCS runs](#live-changes-while-dcs-runs)
- [Troubleshooting and FAQ](#troubleshooting-and-faq)
- [Reporting a problem](#reporting-a-problem)
- [Support](#support)

## New in 0.8.4

- **DLSS 5 in flight.** Turn it on and off with its key or in the app, even when DCS started with it off. It also keeps DLAA if you chose it in DCS. See [DLSS 5](#dlss-5).
- **Turn off Color Grading.** Your DCS preset is off while you fly from DCS Control and comes back afterwards. See [Color](#color).
- **ReShade.** The largest optimizations now run with it, and Checks lists the parts that stay off. See [ReShade](#reshade-or-another-dxgidll-mod-with-dlss-5).
- **DCS frame rate.** Last flight shows the frames DCS itself drew, on any headset and on a monitor. See [Last flight](#last-flight).
- **Tips for your headset.** Home suggests turning Quad Views on or off when that suits it better. See [Quad Views](#quad-views).
- **More natural picture.** Light glare has a more natural size, and Far depth reaches its full strength with DLAA. See [Night vision and glare](#night-vision-and-glare) and [Far depth](#far-depth).

## New in 0.8.3

- **Less video memory.** **Low-memory frame generation** is on by default and saves up to about 4 GB with normal frame generation. See [Flight helpers](#flight-helpers).
- **Picture for the headset.** Choose between a sharper picture and less video memory, and see how much it needs. See [Quad Views](#quad-views).
- **Pico through PICO Connect.** Quad Views, frame generation and DLSS 5 without SteamVR. **Experimental.** See [Pico 4](#pico-4).
- **VR add-ons** has its own page, and Home helps you keep VectorXR's head rotation. See [VR add-ons](#vr-add-ons).
- **Hints on Home** when another program gets in the way, or when Foveated frame generation would help your graphics card. See [Home](#home).
- **Steadier depth.** Depth boost no longer pulses when you look around, and Pupil shift follows your eyes smoothly in head turns. See [Depth boost](#depth-boost) and [Pupil shift](#pupil-shift).

## New in 0.8.2

- **Light fixes.** City lights, stars and sun glare look the same inside and outside the Quad Views focus area. They correct a bug in DCS and are on by default. See [Light fixes](#light-fixes).
- **More headsets.** Quad Views, frame generation and DLSS 5 also run on a [SteamVR headset](#steamvr-headset), such as a Bigscreen Beyond, Valve Index, HTC Vive or PlayStation VR2, and on a Quest or Rift with [Meta Quest (Link)](#meta-quest-link). Both are **experimental**.
- **DLSS 5 model.** With version 310.9 of the DLSS 5 file, **Faster** takes about 40 to 45% less graphics card time than **Original**. See [DLSS 5](#dlss-5).
- **Less video memory.** **Low-memory frame generation** saves up to about 4 GB. See [Flight helpers](#flight-helpers). On AMD graphics cards, the multi-threaded shadows and G-buffer use far less.
- **Unload the menu hangar** removes DCS's VR menu hangar while you fly. See [Flight helpers](#flight-helpers).
- **Fast head-turn compensation** reduces the black edges you see when you turn your head quickly. See [Fast head-turn compensation](#fast-head-turn-compensation).
- **Focus area.** **Move focus with head angle** shifts a fixed focus area as you turn or tilt your head, on a Quest 3, a Quest with Link and SteamVR headsets, and **From Pimax Play** also takes over the position you set there. See [Quad Views](#quad-views).
- **The manual in the app.** The **?** next to a page's title opens it at the section about that page.

What changed in earlier versions is in the [release notes](RELEASE_NOTES.md).

## What the app does

DCS Control takes work off your processor and graphics card in DCS World. With a Pimax, a Meta Quest or a SteamVR headset it also runs **DLSS 5, frame generation and Quad Views together in VR**, set up and launched with one button, without you copying files by hand.

**For every pilot, on a monitor or with any headset**

| Feature | What you get |
| --- | --- |
| **Engine Optimizations** | Less processor and graphics card work in DCS. See [what to expect](#engine-optimizations). Once applied it stays on every time DCS starts, also from Steam or a desktop shortcut. |
| **CPU Boost** | Gives DCS priority and its best CPU cores while it runs, and keeps background apps off those cores. |
| **Flight helpers** | Free video memory before the flight and use less of it in flight, a smaller DCS window, another monitor mode while you fly. |
| **DLSS improvements** | Fewer trails behind canopy frames, aircraft and lights when DCS upscales with DLSS. |
| **3D headphone audio** | Sounds come from their direction in stereo headphones. |

No headset, or one that is not listed below? Choose **Optimizations only**: DCS runs exactly as you set it up and the app adds only these (see [Optimizations only](#optimizations-only-any-other-headset-or-no-vr)).

**For Pimax headsets (Pimax Play, or SteamVR with the Sboys driver), a Meta Quest through Virtual Desktop or Link, and other SteamVR headsets**

| Feature | What you get |
| --- | --- |
| **Quad Views** | DCS draws a sharp *focus area* where you look (eye tracked, or fixed in the center) and a lighter *periphery* around it. |
| **Frame generation** | Generated frames fill the gaps between DCS's own. With Only when needed it pauses while DCS keeps up. |
| **DLSS 5** | NVIDIA's neural rendering of light and materials, on the focus area. You bring the NVIDIA file. |
| **Color and vision, Depth** | Color fixes for DCS in VR, night vision, glare, G vision, and more natural depth. |

On the **Meta Quest 3** the focus area stays in the center and the features that follow your eyes are off (see [Quest 3 through Virtual Desktop](#quest-3-through-virtual-desktop)). On the **Meta Quest Pro** it follows your eyes. With a [SteamVR headset](#steamvr-headset) or [Meta Quest (Link)](#meta-quest-link) it starts in the center; with eye tracking you can let it follow your eyes.

You switch on the features you want on Home, adjust them on their pages if you like, and press **Launch DCS**. The app writes the needed files into DCS (backing up the originals the first time), starts DCS, and puts everything back when you press **Back to stock DCS**. Engine Optimizations, DLSS improvements and 3D headphone audio stay on without the app. The VR features, CPU Boost and the flight helpers need DCS to be started from the app.

What it does **not** do: it does not change Windows settings (apart from the monitor mode, if you turn that on, until DCS exits), your graphics driver settings, your global OpenXR runtime or your DCS graphics settings (apart from a few values in `options.lua`, such as the frame limit, which it restores). It does not add NVIDIA DLSS Frame Generation to DCS.

## Requirements

- **Windows 10 or 11, 64-bit** (flown on Windows 11; everything the app uses is also in Windows 10). Run as a normal user — not as administrator.
- **For Engine Optimizations and CPU Boost:** any GPU and headset, or none. On **AMD Radeon** cards the driver does not offer D3D11 command lists, so the multi-threaded shadows and G-buffer run on lists Windows emulates (**Multi-threading without driver support**, on by default), with a smaller expected gain than on NVIDIA ([details](#multi-threaded-shadows-and-g-buffer-are-unavailable)). The items below are for the VR features.
- **NVIDIA RTX graphics card** for DLSS 5 and for NVIDIA optical-flow frame generation. FidelityFX frame generation works on any graphics card; the tested setup is NVIDIA.
- **Pimax headset** (tested: Crystal Super Micro OLED) with either
  - **Pimax Play** (the original Pimax OpenXR runtime), or
  - **SteamVR with the Sboys driver** (CustomHeadsetOpenVR 1.3.1; for SLAM tracking it needs Pimax EVO).
- Or a **Meta Quest 3** or **Meta Quest Pro** with **Virtual Desktop** and its OpenXR runtime, **VDXR**.
- Or another headset with **SteamVR**, such as a Bigscreen Beyond, Valve Index, HTC Vive or PlayStation VR2 (see [SteamVR headset](#steamvr-headset)).
- Or a Meta headset with **Meta Horizon Link**, by cable or Air Link (see [Meta Quest (Link)](#meta-quest-link)).
- Or a **Pico** with **PICO Connect** or Virtual Desktop (see [Pico 4](#pico-4)).
- **DCS World 2.9**, Steam edition or standalone.
- **Microsoft Edge WebView2 Runtime** (already on most Windows 10 and 11 PCs) and the **Microsoft Visual C++ x64 runtime 14.50 or newer**. The setup (and `Install DCS Control.cmd`) checks both and installs them from Microsoft if they are missing.
- For DLSS 5: your own NVIDIA **`nvngx_dlssnr.dll`, version 310.8 or 310.9** (see [DLSS 5](#dlss-5)). It is not included, and NVIDIA does not offer it for download on its own. It runs on RTX 50 cards; on RTX 20, 30 and 40 cards a file changed by a community patch is accepted too.

## Install

**With the setup (recommended):** download `DcsControl-0.8.4-preview-Setup.exe` from the [Releases page](https://github.com/NIGos/dcs-control/releases) and double-click it. Its first page lets you choose:

- the **install folder**: `%LOCALAPPDATA%\Programs\DcsControl` unless you pick another one with **Browse...** (it shows the space needed and free). Any folder your Windows user can write to works, for example `D:\Games\DcsControl`; `Program Files` needs administrator rights, so it is refused. A folder that already holds other files gets a `DcsControl` folder inside it;
- whether DCS Control goes in the **Start menu** and on the **desktop**.

**Install** then checks the files it carries, installs WebView2 / the C++ runtime from Microsoft if they are missing (this step may need internet access and an administrator prompt for the C++ runtime), installs DCS Control for your Windows user (no administrator rights) with an entry in **Settings → Apps → Installed apps**, and offers to open it.

It waits until DCS and DCS Control are closed (the page says which one is still open). Running it again over an installed copy updates it in place; if anything goes wrong the installation is rolled back to the version you had. Its log is `%TEMP%\DcsControl-Setup.log`.

**Portable, from the ZIP:** download `DcsControl-0.8.4-preview-win-x64.zip` and extract it to a folder of your choice. Then either:

- **Run it directly:** double-click `DcsControl.exe` in the extracted folder (.NET is included), or
- **Install it:** double-click `Install DCS Control.cmd`. It does what the setup does, in a console window, with the Start menu entry but no desktop shortcut.

The folder contains: **`DcsControl.exe`** (the app), **`Install DCS Control.cmd`** and a **`files`** folder with everything else (keep it next to `DcsControl.exe`), plus a short `README.txt`. The folder can be anywhere: Desktop, Downloads, another drive. The app keeps its own data (backups, profiles) in `%LOCALAPPDATA%`, so moving the folder loses nothing.

**How the app finds DCS:** the standalone version from Windows' list of installed programs ("DCS World", also OpenBeta), the Steam version from your Steam libraries, and your settings from `Saved Games\DCS` (or `DCS.openbeta`). If it finds nothing, or you have more than one install, pick `DCS.exe` and `options.lua` under **Setup**.

If you had **DCS VR Control** installed (the app's name before 0.5.0), the setup (or `Install DCS Control.cmd`) replaces it and its Start menu entry; your backups and profiles stay where they are and Back to stock DCS keeps working.

Installing the app does not touch DCS or your VR software. Nothing is written into DCS until you press **Launch DCS** (or **Apply only**).

The setup is digitally signed. Windows SmartScreen can still warn you about a version it does not know yet: choose **More info**, then **Run anyway**. If Windows Security blocks the file, see [the FAQ](#windows-security-blocks-the-download-or-the-update).

> **Always open the app from the Start menu or from Explorer**, not from a script runner or another program's terminal. See [the DCS launcher option](#the-dcs-launcher-option) for why.

## Updates

When DCS Control starts it asks GitHub whether a newer release is out (at most every 6 hours, or 30 minutes after a check that failed; only the list of releases is fetched, nothing about your PC is sent). When there is one, **Home** shows **DCS Control *version* is available** with:

- **What's new**: that release's notes;
- **Update**: downloads the release's setup, checks its **signature** against the release key built into the app and that it is the version announced (a download that does not match is deleted and nothing is installed), closes DCS Control, installs the new version in the same folder and starts it again. Your profiles, backups and the applied profile stay as they are. **Cancel download** (or closing the dialog) stops the download; a download that receives nothing for a minute stops by itself.

Update refuses while DCS runs and while Launch DCS, Apply or Back to stock DCS is still working. If the update fails, the installation rolls back and the DCS Control you had opens again. A copy started from an unzipped folder is updated by installing DCS Control where the setup installed it before (Settings → Apps knows), otherwise in the standard folder (`%LOCALAPPDATA%\Programs\DcsControl`, with Start menu and desktop shortcuts); the dialog names the folder, and afterwards you can delete the unzipped one.

From 0.6.3 on, updates arrive in the app. From an earlier version, install this one once with its setup; your settings and presets are kept.

On the **Help** page, under **Updates and notices**, **Check for updates at startup** turns the automatic check off (it is on by default) and **Check now** asks GitHub at once. Without internet nothing happens: no update is shown.

**Go back to the previous version**, on the same card, is for when an update gives you trouble. Close DCS first. DCS is put back to stock, the earlier version is installed again and DCS Control restarts. It goes one step back only, and not to versions before 0.6.3. The update you left is not offered again by itself; **Check now** shows it.

An earlier version cannot open a profile, preset or exported file saved by a newer one. Go back takes care of this: the earlier version gets back the settings and presets you had in it. Your newer presets come back when you update again; settings changed since do not, so save them as a preset first if you want them back.

**What's new** after an update: the first start of a new version shows once what it brings. **What's new** on the Help page shows its release notes at any time.

### DCS versions and notices

DCS updates often change the code some engine optimizations patch. A part that does not find its code turns itself off; DCS then does that work as usual. After a flight, **Home** says what happened on your DCS version, from the logs only, for example: **DCS 2.9.34 detected. 3 engine optimizations could not find their code and are off; everything else works.** **Details** lists them, **Check for updates** asks GitHub for a newer DCS Control. When everything found its code there is no line.

Before the first flight on a DCS version that is new on your PC, one line says **DCS *version* has not been checked with this version of DCS Control yet**, unless the project's notices list it as checked. × hides the line until something changes.

**Notices** are short notes from the project, such as a DCS update that needs a new version. They appear on **Home** as cards; × closes one for good (an **important** notice stays while it applies). DCS Control reads them from GitHub at start and every 6 hours with a plain request: nothing about your PC is sent. They are signed with the release key, and a list that does not match the signature is ignored. Without internet the last list read is used. **Show notices on Home** on the Help page turns them off; it is on by default.

## First run

Pick your **headset** in the top bar: **Pimax headset** (connected through Pimax Play), **Pimax through SteamVR** (needs the Sboys driver), **Meta Quest 3** or **Meta Quest Pro** (streamed with Virtual Desktop), **SteamVR headset** (any other headset that runs in SteamVR), **Meta Quest (Link)** (Link cable or Air Link), **PICO Connect** (a Pico with PICO's own software) or **Optimizations only** (any headset or monitor; DCS starts as set up in DCS). **Read settings from this PC** or **Guided setup** can choose it for you and fill in the rest. Not sure what to turn on? **All features** on the [Help](#help) page explains each one in a few lines.

### Read settings from this PC

**Read settings from this PC**, in the headset menu and under **Setup**, looks at what runs on your PC and proposes a profile: the headset, eye tracking, the refresh rate SteamVR uses, your Pimax Play Quad View values and a valid DLSS 5 file (it looks in Downloads, Documents and Desktop). Each value shows where it came from; nothing changes until you accept. When Virtual Desktop and Pimax Play both run, it picks no headset and asks you to close the one you are not flying with, then read again. When Virtual Desktop and Meta Horizon Link both run, choose the headset yourself.

### Guided setup

**Guided setup**, on Home until your first launch and always under **Setup**, has three short steps:

1. **Choose** your headset, the features you want and, with Quad Views, whether the focus area follows your eyes or stays in the center.
2. **Check** the files, the VR software and the drivers. Problems are listed first, under **To fix** and **To check**. Nothing is written in this step.
3. **Fly**: start your headset software, then press **Launch DCS**.

![Guided setup, step 1](screenshots/guided-setup-choose.png)

Closing it before **Launch DCS** writes nothing.

### The window

- **Top bar**: your headset, the preset in use, and **Launch DCS**, the one button you need. The menu beside it has **Launch in 2D**, **Apply only** (writes the settings without starting DCS), **Files Launch DCS writes**, **Back to stock DCS** and **End DCS**. While DCS runs, **Change live** turns live changes on or off ([Live changes](#live-changes-while-dcs-runs)).
- **Page list**: Home, Performance, Picture, Color and vision, Depth, Sound, Keys and panel, then In flight, Last flight, Presets, VR add-ons, Setup and Help. A page with several features has a tab for each. With Optimizations only, what needs a headset is hidden.
- **Settings**: the main ones are on the page. The ones you rarely touch are under **Advanced**. A greyed-out setting says what it is waiting for.
- **Undo**: when you change something, a bar names it, with **Undo** next to it. **Review** lists all changes, each with **Put back**. **Back to the last launch** brings back the settings DCS last started with.
- **Search** finds settings and actions, also by everyday words such as *stutter* or *shimmer*.
- **Keyboard**: **Ctrl+K** opens the search, **Ctrl+1** to **Ctrl+0** open the first ten pages of the list, **Ctrl+Shift+C** opens Checks, **Ctrl+Z** undoes the last change, **Esc** closes a menu or a dialog.

Everything you change is saved as you change it and kept when you close the app; there is no Save button. Nothing is written to DCS until you press **Launch DCS** or **Apply only**.

### Optimizations only (any other headset, or no VR)

A headset with a runtime of its own (Varjo, Windows Mixed Reality; for a Pico see [Pico 4](#pico-4)) or no headset at all? Pick **Optimizations only** in the headset menu. DCS then runs exactly as you set it up, in VR or on the monitor, with your own VR settings, OpenXR runtime and layers (for example your own Quad Views or OpenXR Toolkit). The app adds only what is not VR:

- **Engine Optimizations** and **CPU Boost**;
- **Free video memory** under Flight helpers;
- **DLSS improvements**, when DCS upscales with DLSS;
- **3D headphone audio**.

The app does not touch DCS's VR, frame limit or vertical sync options. Choosing your headset again brings your VR features back as they were.

### Quest 3 through Virtual Desktop

**Meta Quest 3** is for a Quest 3 streamed by Virtual Desktop through its own OpenXR runtime, VDXR. With a Quest Pro, choose **Meta Quest Pro** ([below](#quest-pro-through-virtual-desktop)).

- **Quad Views** runs with a fixed focus area in the center (the Quest 3 has no eye tracking), from its own starting values (see [Quad Views](#quad-views)).
- **Frame generation**, **DLSS 5**, **Engine Optimizations** and **CPU Boost** work as with the other headsets. CPU Boost never moves Virtual Desktop's Streamer or Service.
- **Off or hidden**: Focus movement, the eye-tracking settings, Pupil shift, Depth boost, Eye-focus blur, following your eyes in G vision, Read the refresh rate and the desktop Tobii pause.
- **Refresh rate**: 72, 80, 90 or 120 Hz, the rates Virtual Desktop offers. Set the one you use in Virtual Desktop.
- In the Virtual Desktop app, set the OpenXR runtime to **VDXR** and keep **Synchronous Spacewarp** off. If DCS runs at half the headset rate, check this first.

### Pico 4

**With PICO Connect** (**Experimental**):

1. Connect the Pico in PICO Connect and set its refresh rate and resolution there.
2. In DCS Control, choose **PICO Connect** and set the same refresh rate.

SteamVR is not needed. The focus area starts fixed in the center.

**With Virtual Desktop**, choose **Meta Quest 3** and set it up as for a [Quest 3](#quest-3-through-virtual-desktop).

**Optimizations only** leaves your VR setup as it is and adds Engine Optimizations, CPU Boost and the other features for every headset.

### Quest Pro through Virtual Desktop

**Meta Quest Pro** works like the Quest 3 above, with eye tracking: the focus area follows your eyes, and Pupil shift, Depth boost and Eye-focus blur are available.

1. On the headset, turn on eye tracking and calibrate it.
2. In Virtual Desktop, under **Streaming**, turn on **Forward tracking data to PC**.
3. In DCS Control, choose **Meta Quest Pro** and set the refresh rate you use in Virtual Desktop: 72, 80 or 90 Hz.

If your eyes reach the edge of the sharp area, make the focus area larger under Quad Views: the gaze arrives over the stream, a little later than with a cable. Without a gaze from the headset the focus area stays in the center, and Last flight says so.

### SteamVR headset

**Experimental.** **SteamVR headset** is for every headset that runs in SteamVR with its own driver: Bigscreen Beyond, Valve Index, HTC Vive, PlayStation VR2, an HP Reverb G2 with the Oasis driver, or a headset connected with Steam Link. For a Pimax with the Sboys driver, choose **Pimax through SteamVR**.

1. Start SteamVR and check that it shows your headset.
2. In DCS Control, choose **SteamVR headset**. The app takes the refresh rate from SteamVR.
3. In SteamVR's settings for DCS, turn **Motion Smoothing** off: it halves the frame rate.

The focus area starts fixed in the center. If your headset has eye tracking and shares it with SteamVR (Bigscreen Beyond 2e, Vive Pro Eye, Steam Frame, Quest Pro through Steam Link, PlayStation VR2 with PSVR2 Toolkit), choose **Eye tracked** under **Quad Views → Focus movement**. With Steam Link and the Steam Frame, first turn on **Share eye tracking data to other apps on this PC** in SteamVR. Without a gaze the focus area stays in the center, and Last flight says so.

### Meta Quest (Link)

**Experimental.** **Meta Quest (Link)** is for a Quest 2, 3, 3S or Pro connected with the Link cable or Air Link, and for the Rift and Rift S. With Virtual Desktop, choose **Meta Quest 3** or **Meta Quest Pro** instead.

1. Install **Meta Horizon Link** on the PC, keep it up to date and connect the headset.
2. In DCS Control, choose **Meta Quest (Link)** and set the refresh rate you use in Meta Horizon Link.
3. Keep **Asynchronous Spacewarp** off (in the Oculus Debug Tool): it halves the frame rate.

The focus area stays in the center. On a Quest Pro it can follow your eyes if you have a Meta developer account: turn on **Developer Runtime Features** and **Eye tracking over Oculus Link** in Meta Horizon Link, then choose **Eye tracked** under **Quad Views → Focus movement**.

## The pages

While DCS runs, settings marked **Live** change in DCS at once ([Live changes](#live-changes-while-dcs-runs)).

### Home

![Home: the top bar, the page list and what runs](screenshots/overview-what-runs.png)

- **The title** is the status: **Ready to fly**, **Ready to launch** (changed since the last launch), **Ready for the first launch**, **Not ready** (with what to fix) or **DCS is running**. A DCS that is stuck or has crashed is named, with **End DCS**.
- **Features**: each with its switch, one line on how it is set, and whether it ran in your last flight. Click its name to open its settings.
- **Last flight**: one line; the numbers are on the [Last flight](#last-flight) page.
- **Updates and notices** appear at the top when there is something to say (see [Updates](#updates) and [DCS versions and notices](#dcs-versions-and-notices)).
- **Video memory**: before a flight, one line names the programs you can close when they hold 1.5 GB or more.

### Engine Optimizations

![Engine Optimizations](screenshots/engine-optimizations.png)

Less work for your processor and graphics card in DCS, for every pilot, on a monitor or with any headset. Off by default. Once applied it stays on every time DCS starts, also from Steam or a desktop shortcut, until you turn it off or use **Back to stock DCS**. DCS loads it from `Saved Games\DCS\Scripts`; nothing in the DCS install folder changes.

**What to expect**

| What limits your frame rate | Expect |
| --- | --- |
| The processor, in a heavy mission (busy airfields, many units) | About 35–45% more frames per second |
| The processor, in a light scene (parked on a quiet ramp) | About 20% more frames per second |
| The graphics card | Little change from the processor savings. What the graphics card saves depends on the view; see the parts below |
| The headset's refresh rate, already reached | The same frame rate with more room, so fewer late frames |
| AMD Radeon | A smaller gain from the multi-threaded parts (see [the FAQ](#multi-threaded-shadows-and-g-buffer-are-unavailable)) |

The gains of single parts don't add up: the slower of processor and graphics card sets your frame rate. To compare in your own flight, press **Alt+Shift+F11** with the same view, or run the test suite below.

**The parts.** All are on by default unless noted. The graphics card times were measured on NVIDIA cards.

- **Terrain**
  - **Leave out empty terrain items**: DCS sends the terrain to the graphics card in many small pieces. Those that are empty or out of view are left out. You gain most where the scenery is dense, while you stand, taxi or hover; above about 20 knots it pauses, because it saves nothing there. It compares itself with DCS's own drawing and turns itself off if anything differs. It needs Skip duplicate texture requests and Faster terrain and shader paths.
  - **Skip hidden water** (off by default): leaves out water that is out of view. Water can appear a few frames late as you turn towards it.
  - With DCS Control's own work getting lighter too, Leave out empty terrain items takes about **0.5 ms per frame** off the processor while you are parked in a heavy scene. Each time it starts, it first checks itself for some 15 seconds; until then it saves nothing and costs about 0.25 ms per frame.
  - **Leave out tiny terrain triangles**: with Quad Views, terrain triangles too small to show in the periphery are left out while the graphics card is the slower one. About **0.2 ms per frame** less graphics card time. It uses 156 MB of video memory, so it turns itself on only where the card has room. It needs Redundant state filter.
  - **Terrain prefetch fix**: leaves out repeated requests for terrain data.
  - **Faster terrain and shader paths**: shortcuts for the graphics card with the same picture. It also works on the blurred copies for the cockpit reflections at the same time, about **0.2 ms per frame** less graphics card time.
- **Trees and objects**
  - **Faster distant trees** and **Packed distant trees**: up to about 0.8 ms less graphics card time per frame, most over wooded ground.
  - **Cull hidden distant trees**: trees behind hills or other trees are left out while the graphics card is the slower one, with the same picture. About **0.2 to 0.3 ms per frame** less graphics card time with a lot of forest in view. On Caucasus, Nevada and Persian Gulf DCS draws them as usual. It needs Faster distant trees and Packed distant trees.
  - **Faster object culling**: about 0.4–1.1 ms less graphics card time per frame, most on a busy ramp.
  - **Skip unused effects**: leaves out water and heat-haze work that is not on screen.
- **Several threads**
  - **Multi-threaded G-buffer** and **Multi-threaded shadows**: record the scene and its shadows on several processor threads instead of one. The biggest savings in heavy scenes.
  - **Faster shadow drawing**: draws shadows in groups.
  - The other parts (streaming timer, culling, memory, task queue, duplicate requests, state filter) each take a small piece of work off DCS's main threads.
- **CPU optimizations**, off by default, contributed by Rolln-dev. They also work without Engine Optimizations and apply at the next DCS start: **Faster asset decompression**, **Faster ground vehicle routes**, **Fewer sound updates** (some sounds update later) and **Alternative terrain lookup** (slower than DCS's own in tests; leave it off).
- **Multi-threading without driver support**: for graphics drivers such as AMD's. See [the FAQ](#multi-threaded-shadows-and-g-buffer-are-unavailable).

Each part looks for the DCS code it needs and stays off when it does not find it, for example after a DCS update. DCS then does that work as usual. When the graphics card is the slower one, the multi-threaded parts step back by themselves.

- **The key in flight** (Alt+Shift+F11) turns all parts off and on: one beep for off, two for on. **Key beeps** turns the sounds off.
- **Status in DCS** says whether DCS loaded the module and which parts run. While shaders are being prepared it shows how far it is (see [the FAQ](#engine-opt-warming-up)).
- **Prepare shaders in the main menu** (on) does that work after a DCS or app update while you are still in the menu. **Shader compile threads** sets how many threads it uses. **Clear cache** deletes the prepared shaders (only while DCS is closed).

**Test suite.** In flight, with the headset on (or on the monitor), press **Run test suite** or **Ctrl+Alt+F11**. It switches the optimizations off and on for about 2 minutes and writes a report (**Open last report**). Two beeps: it starts. Three high beeps: done. One long low beep: stopped. Keep your head still in a busy scene. For stutter, compare the worst frames and the late frames. With frame generation the report counts DCS's own frames, not the ones you see. Two parts are not in the comparison, so your gain in flight can be larger: **Leave out empty terrain items** and **Faster terrain and shader paths**. Afterwards your own settings apply again.

### CPU Boost

![CPU Boost and Flight helpers](screenshots/cpu-boost-plan.png)

DCS goes first while you fly. Off by default, and undone when DCS exits.

- **DCS priority**: Above normal (default), Normal or High. High can leave too little processor time for sound, input and headset services. On a processor without Hyper-Threading, or with it turned off, Above normal leaves DCS at normal priority, which runs smoother there.
- **Move Pimax services** keeps them off the main DCS cores.
- **Move background apps** runs the programs in your list, such as browsers or OneDrive, on slower cores at lower priority. It also moves Razer programs and SimHaptic off the cores DCS renders on, with their priority unchanged, where the processor has enough other cores.
- **Administrator rights** lets it move system services too, and SimHaptic when it runs as administrator. Windows asks at launch. DCS still runs under your user account. Turn it on only on a PC whose programs you trust: any program of your Windows account could change the helper it starts.
- **At launch on this PC** shows the plan before you launch: which programs, which cores and what needs administrator rights.

DCS needs to have run once on this PC, because the ranking of the cores comes from its log. Until then only DCS's priority changes.

### Flight helpers

Changes at launch, undone when DCS exits. All off by default except **Low-memory frame generation**, and usable without CPU Boost.

- **Free video memory** closes the programs in **Programs to close** when DCS starts. They get a normal close request; **Force close** ends the ones that do not close within 5 seconds, and unsaved work in them is lost. **Reopen after DCS exits** starts them again. Leave out voice chat and recording tools you use in flight.
- **Low-memory frame generation** trades GPU time for video memory; the picture stays the same. Frame generation holds fewer copies of the picture and copies each one once more before you see it. On an RTX 5090 at 5424 × 5356 pixels per eye and 90 Hz, that is about 4 GB less for about 3% of the GPU's time. A lower resolution saves and costs less; a slower card pays more GPU time. It is on by default; if you have video memory to spare and the graphics card is at its limit, turning it off can give you a frame or two. It is for normal frame generation: the foveated kind already saves this memory. Applies at the next DCS start.
- **Pause the desktop Tobii**: a Tobii Eye Tracker 5 or 4C on the desk can take hold of the headset's eye tracker, and the focus area then stops following your eyes. This stops the desk tracker's services while DCS runs and starts them again afterwards. Windows asks at launch.
- **Smaller mirror window** runs the DCS window on the monitor at 1280×720. The picture in the headset stays the same.
- **Unload the menu hangar** removes the hangar and aircraft of DCS's VR main menu while you fly. They load again when the mission ends, so the menu may take a moment to show them. No DCS file is changed.
- **Change the monitor mode** uses a smaller mode on your main monitor while DCS runs (1920×1080 at 60 Hz is a good start). Your own mode comes back when DCS exits or the PC restarts.

### Quad Views

![Quad Views with Pimax Play's values](screenshots/quad-views-pimax-play.png)

Full detail in the focus area, less in the periphery. How much it saves depends on how few pixels DCS has to draw.

| Your headset | Where to start |
| --- | --- |
| **Pimax** with eye tracking, **Meta Quest Pro** | Quad Views on, **Eye tracked**. The focus area can be small, so it saves the most. |
| **Pimax** without eye tracking | Quad Views on, **Fixed**. The picture is large, so there is still much to save. Compare it with Quad Views off. |
| **Meta Quest 3** and other headsets without eye tracking | Quad Views off. The focus area has to be large, so it saves less and can even lower the frame rate. Try it on when you run a high resolution and the graphics card is the slower one. With Quad Views off, an RTX card and DLSS on in DCS, try [Foveated Super Resolution](#foveated-super-resolution): it helps most with a heavy DLSS preset. |
| **SteamVR headset**, **PICO Connect** or **Meta Quest (Link)** with working eye tracking | Quad Views on, **Eye tracked**. |

Home shows a tip in two cases: Quad Views with a fixed focus on a headset other than Pimax, and a Quest Pro without Quad Views when the graphics card was at its limit in the last flight. Nothing changes until you press its button; × hides it for good.

- **Quad Views**: **Bundled** works with every feature. **Pimax native** is Pimax Play's own and does not work with DLSS 5. **Off** gives one resolution everywhere.
- **Keep Quad Views on in Pimax Play**, with eye tracking. The bundled one takes over from it for DCS and uses the values you set there.
- **Focus movement**: **Eye tracked** follows your eyes and needs working eye tracking. **Fixed** does not: the focus area stays in the center, or where Pimax Play puts it. With Pimax's own Quad Views, Pimax Play decides how the focus area moves.
- **Turbo mode** (off): DCS starts the next frame early. It can help when the processor is the slower one, but the picture lags more in head turns. Not used with frame generation.

**Focus area**

- **Focus area settings**: **From Pimax Play** (default) reads your values at every launch and shows them as Pimax Play does. It follows the tab that is active there, Quick or Fine. **Set here** uses the values below.
- In Pimax Play's **Quick** mode, FOV 30 gives a focus area 30% of the view wide.
- In Pimax Play's **Fine** (Detail) mode each slider moves one edge of the focus area in from the edge of the view, so higher values make it smaller: left 33 and right 10 leave a focus area 57% wide. The page shows the resulting size. A profile that flew a smaller area with these sliders keeps it, under **Set here**.
- The focus area also sits where Pimax Play puts it: **Vertical Offset** moves it up or down, and in Fine mode two sides that are not equal move it to one side. Left 33 and right 10 bring it 8.6% of the view toward the nose. The page and **Coverage preview** show where it ends up. For a focus area centered on the point you look at, set opposite sliders to the same value, or choose **Set here**.
- **Focus width** and **Focus height** are shares of the view, as in Pimax Play's Quick mode: 25 is a quarter of the view.
- **Focus resolution** above 100% adds detail and load. **Periphery resolution** lowers the load; the bundled Quad Views needs at least 16%.
- **Picture for the headset** sets how large the finished picture is, after DCS has drawn the focus area. DCS does the same work with every choice; the video memory changes, most of all with normal frame generation. The page shows the size and the estimated memory once you have flown in VR.
  - **Recommended** (default) keeps all the detail of the focus area. With normal frame generation on a card with 16 GB or less, the picture stays at the size the headset asks for. So it does on a Pimax, unless **Low-memory frame generation** is on and the card has more than 24 GB.
  - **Same as focus** always keeps all the detail DCS draws.
  - **Custom** uses your own **Picture size**, from 70%. Above 100% it goes no further than **Focus resolution**.
  - Short of video memory? Make this picture smaller before you lower **Focus resolution**: the focus area stays cleaner that way. Lower **Focus resolution** when the graphics card is too slow for DCS itself.
  - Virtual Desktop's overlay shows this size as Render resolution.
- **Vertical position** moves the focus area up or down. For cockpit gauges, try −10 to −20. **Horizontal position** moves a fixed focus area toward the nose (negative) or outward. For both, 0 is straight ahead and 100 is a quarter of the view.
- **Move focus with head angle** (off, under **Advanced**), with **Meta Quest 3**, **Meta Quest (Link)** or **SteamVR headset**, the bundled Quad Views and a fixed focus: the focus area shifts as you turn or tilt your head. **Gain** sets how far, **dead zone** how much head movement is ignored. Center the view in DCS while you look straight ahead, and again after you switch this on in flight.
- **Coverage preview** shows the focus area to scale. Compare the frame rate in the same scene as you change it.
- If the focus area is unusually large, the app says so on Home and above **Coverage preview**. If you want it that large, choose **Keep this size**: the note comes back only if the area grows further.
- With a Pimax Play **preset** (Performance, Balanced, Quality, Extreme) the bundled Quad Views draws the preset as Pimax does.

| Pimax Play preset | Focus resolution | Periphery resolution | Focus area, eye tracked | Focus area, fixed |
| --- | --- | --- | --- | --- |
| Performance | 100% | 30% | 27% × 30% | 46% × 45% |
| Balanced | 110% | 32% | 31% × 32% | 46% × 45% |
| Quality | 122.5% | 32% | 33% × 33% | 46% × 45% |
| Extreme | 135% | 32% | 39% × 33% | 46% × 45% |

On the **Meta Quest 3**, a **SteamVR headset** and **Meta Quest (Link)** the focus area starts at a width of 55%, a height of 75% (tall enough for the instruments), a periphery resolution of 40% and a focus resolution of 100%.

**The edge of the focus area**

![Hide the focus edge](screenshots/quad-views-hide-edge.png)

- **Hide the focus edge** (on) makes the short flash at the edge much smaller when you look somewhere else. Its parts can be set one by one:
  - **Smooth small gaze movements**: small corrections are spread over a few frames; quick glances are not delayed.
  - **Soft focus edge** (off): blends the focus area into the periphery, with slightly less detail in the blend.
  - **Focus fade-in**: new detail fades in. With foveated frame generation.
  - **Periphery stability during glances** (on).
  - **Match brightness at the edge** and **Match color at the edge**: useful when DLSS 5 changes the brightness of the focus area. With foveated frame generation.
- **Focus edge blending**: wider is softer and leaves a smaller area at full detail.
- **Round focus area**: off gives a rounded rectangle with more detail in the corners.
- **Focus sharpening**, **Periphery contrast** (high values add shimmer) and **Less sharpening near the edge**.

**With eye tracking** (all on by default)

![Quad Views with the eye-tracking settings](screenshots/quad-views-eye-tracking.png)

- **Anticipate fast eye movements** moves the focus area ahead of a glance, above all with frame generation. It loses some sharpness for a moment.
- **Anticipate the end of a glance** stays ahead until the eye settles.
- **Steady focus at rest** ignores movements under half a degree.
- **Smooth return to center**: when tracking is lost, the focus area slides back instead of jumping.

**Your own Quad Views.** With Quad Views **Off** here, a Quad-Views-Foveated you installed yourself keeps running with its own settings, also next to DCS Control's other VR features. Two exceptions: DLSS 5 and Foveated Super Resolution need normal stereo then, and frame generation does not work with its **Turbo mode**. To keep it with frame generation, put `turbo_mode=0` on the first line of `%LOCALAPPDATA%\Quad-Views-Foveated\settings.cfg` and remove any other `turbo_mode` line.

#### Periphery stability

Thin lines such as canopy frames, power lines and the horizon shimmer in the periphery. This steadies them and leaves the focus area untouched. Off by default, bundled Quad Views only, about 0.03 ms per frame. **Periphery stability strength**: 0.5 is a good start; high values leave faint trails behind things that move.

### Frame generation

![Frame generation](screenshots/framegen-auto-2x-3x.png)

Adds frames between those of DCS. **Frame rate with these settings** shows what DCS has to render and what the headset gets.

- **Frame generation**: **NVIDIA** for RTX cards, **FidelityFX** for other graphics cards, or **Off**.
- **Generated frames**
  - **Auto** (default) switches between 2× and 3× as DCS needs.
  - **2×**: DCS renders half the refresh rate (45 FPS at 90 Hz). When DCS can't hold that, its frames are no longer held back, which saves up to about 2 ms per frame.
  - **3×**: DCS renders a third (30 FPS at 90 Hz). More room, but more latency and more smear in sideways motion.
  - **Native**: none, until you switch in flight with the [frame generation key](#in-flight-keys) or live.
- **Only when needed** (on, with Auto): generation pauses while DCS holds the refresh rate, so you get DCS's own frames with less latency. Each mission starts at 2× and changes after about 5 seconds when DCS keeps up. It needs DCS's frame limit at the refresh rate; with **Keep** or **Match refresh** DCS Control sets that for you.
- **Stop generating** sets when it pauses:
  - **Steady**: when DCS has time to spare.
  - **Balanced** (default): when DCS can hold the refresh rate.
  - **Early**: sooner, and it starts again when frames come late. Least latency, with a repeated frame now and then.
- **Smoothness buffer** (on) keeps one more frame ready to even out uneven frame times. It adds about 11 ms of latency at 90 Hz while frames are generated. Off means less latency and more stutter when frame times jump.
- **Keep the buffer in 3×** (off): the Smoothness buffer stays full after a late frame. Only with Generated frames at 3× and Smoothness buffer on, and not through SteamVR.
- **Foveated frame generation** (off by default) generates the focus area and the periphery separately. It can halve the graphics card time of frame generation with a small focus area, and saves video memory. A very large focus area can cost more. It needs the bundled Quad Views and an NVIDIA RTX card. The loading screen pauses for a moment. Home suggests it when the graphics card was at its limit in your last flight and your focus follows your eyes.
- **Faster return from the F10 map** (off): also after other view changes.
- **Motion resolution** and **Motion quality** (NVIDIA): finer takes more graphics card time. RTX 20 cards take smaller pictures than later ones: when yours cannot do the Motion resolution you chose, the next lower one is used.

When the graphics card is still busy as the next frame comes in, that frame waits a few milliseconds so the picture keeps moving.

**Generated picture**

![Generated picture](screenshots/framegen-image-quality.png)

- The **Helmet symbols** setting reduces double images on displays such as the Apache’s IHADSS, the A-10C II’s HMCS and the OH-58D’s ODA during head turns. It works with **Sharp HUD on or off**. **Best** (default) covers the symbols anywhere in the sharp area of Quad Views. **Faster** saves video memory but can occasionally cut off symbols at the edge of the sharp area during fast head turns. With **Off**, symbols can double in head turns. The setting needs **MSAA** off in DCS, and **Color Grading** too except on the A-10C II and the OH-58D. A change applies at the next DCS start.
- **Sharp HUD** (off by default): a sharper HUD in fast motion. About 0.15 ms per frame and 160 MB of video memory. The symbols move at the rate DCS draws them, about 20 times a second. It needs **Color Grading** and **MSAA** off in DCS.
- **Smooth mouse cursor** (off): the cursor moves at the headset's rate. Where you click does not change.

**DCS frame limit**

- **Frame limit**: **Match refresh** sets what the headset and frame generation need. **Keep** (default) leaves the limit set in DCS, except with Only when needed. **300 FPS** and **Custom** set a value of your own.
- **Read the refresh rate** (on) takes it from Pimax Play or SteamVR. While it is not known, for example with the headset off, no limit is set for that flight.
- **Turn off VSync**: the monitor no longer limits DCS. The headset's own sync does not change.

**Before you fly**, turn off other frame limiters and smoothing: *Max Frame Rate* in the NVIDIA settings, RTSS, Pimax Smart Smoothing and its half refresh rate lock, SteamVR motion smoothing. The app does not change these; Checks reminds you.

### Fast head-turn compensation

Reduces the black edges you see when you turn your head quickly. DCS renders each frame for where your head will be. Off by default.

- With the bundled Quad Views, and frame generation either off or foveated, a soft edge also covers the last 2 degrees on each side. There is none on headsets whose software masks the edges of the view or does not accept a wider image.
- You can turn it on or off in flight. When the tag says **Partly live**, the soft edge is added the next time DCS starts. If DCS started without both frame generation and the headset panel, the whole option waits for the next start.

### DLSS

DLSS presets, and fewer trails in motion. All of this needs DLSS on in DCS: **Upscaling** set to **DLSS**, or **Anti-aliasing** set to **DLAA**. While it is off, the page says so.

- **DLSS improvements** (off by default): fewer trails behind canopy frames, aircraft and lights when you move, mostly at dusk and at night. In VR or on a monitor. Its parts can be turned off one by one:
  - **Canopy frame and aircraft trails**, with **Fix canopy and aircraft trails** below it: **Low light only** (default) at dusk and at night, or **Always**. By day the fix can leave a faint trail behind fast aircraft, and Low light only saves about 0.3–0.4 ms per frame.
  - **Light and afterburner trails**, **Wing vapour trails** and **Cockpit glass trails**.
  - **DLSS auto exposure**: DLSS sets the exposure itself. Applies at the next mission.
- **Focus DLSS preset**: the DLSS model for the focus area. K, L and M give more detail for more graphics card time, E is lighter.
- **Periphery DLSS preset**: another model outside the focus area. E and F are lighter and can add shimmer, M leaves fewer trails for more graphics card time. It works even when the NVIDIA App forces a preset for DCS.

The presets need the bundled Quad Views. Another letter chosen in flight applies at the next mission; turning a preset on or off applies at the next launch.

### DLSS 5

![The DLSS 5 file](screenshots/dlss5-runtime-file.png)

NVIDIA's neural rendering of light and materials. With Quad Views it works on the focus area; DCS's own DLSS keeps running as usual.

**On and off in flight.** Use the switch here or the DLSS 5 key (**Ctrl+Shift+F12**). It also works when DCS started with DLSS 5 off, once you have chosen the DLSS 5 file and DCS uses DLSS or DLAA. While DLSS 5 is off it does no work, and until you turn it on for the first time it takes no video memory of its own. The first time can give a short hitch.

**DLSS or DLAA.** DLSS 5 works with either. With **Anti-aliasing** set to **DLAA** in DCS, DCS draws the full resolution: a cleaner picture, at a higher cost for the graphics card. With neither, Launch DCS sets **Upscaling** to **DLSS** and puts your setting back when you turn DLSS 5 off.

**The DLSS 5 file: bring your own.** You need NVIDIA's `nvngx_dlssnr.dll`, version **310.8** or **310.9**. It is not included, NVIDIA does not offer it for download on its own, and DCS Control cannot provide it or point you to one. It is not `nvngx_dlss.dll`, the DLSS file games ship. While it is missing, the page shows its name with **Copy**, to search the web for it. Choose it once with **Browse**, or let **Read settings from this PC** find it: the app checks it and keeps a copy for all presets. A file that does not fit is refused with the reason.

**RTX 20, 30 and 40 cards.** NVIDIA's file runs on RTX 50 cards only. Community patches make it run on older RTX cards, and DCS Control accepts such a file when you choose it with **Browse**. It is not NVIDIA's release and DCS Control cannot check that it is safe: use only a source you trust, at your own risk. You need a `.dll` file, never an installer. On an RTX 50 card use NVIDIA's original file.

- **DLSS 5 area**: the whole focus area, or its central 90, 80, 70 or 50%. This decides most of the cost. On an RTX 5090 at full resolution the whole area takes about 11 ms per frame for both eyes with the model **Original** and about 6 ms with **Faster**; its central 50% takes about 5 and 3 ms. The page shows the time of each choice for your model.
- **Working scale**: lower values reduce load and detail.
- **Model** (with version 310.9): **Faster** (default) takes about 40 to 45% less graphics card time. **Original** is the model of version 310.8 and changes the picture more.
- **Intensity**: 1 is full strength. Lowering it does not save time. **Style**: Standard, Natural or Cinematic.
- **Process at render resolution** (on): faster. Off gives more detail.
- **Fade at the focus edge** and **Match brightness**: for a focus area that stands out from the periphery.
- **Local contrast**, **Fine detail**, **Skin detail**, **Automatic mask**, **Text correction**, **Color strength**, **Transfer strength** and **White level** correct one thing each. Change one only for something you can see.
- **Keep existing dxgi.dll** (on): see [ReShade with DLSS 5](#reshade-or-another-dxgidll-mod-with-dlss-5).
- The key in flight is **Ctrl+Shift+F12**, to compare.

For a sharp HUD and sharp MFDs with DLSS 5, add `HUD_MFD_after_DLSS = true` to `Saved Games\DCS\Config\autoexec.cfg`. DCS Control never edits that file; Checks reminds you.

### Foveated Super Resolution

Lighter DLSS in the periphery, for stereo **without** Quad Views. With Quad Views it is hidden, because the periphery is already lighter there.

- **Focus preset** and **Periphery preset**: the DLSS model for each part.
- **Super Resolution periphery**: the resolution outside the focus area, as a share of what DCS renders.
- **Focus width in stereo** and **Focus height in stereo**: 1 is the full view.

### Color

![Color](screenshots/visual-realism.png)

Color correction in the headset. Off by default, about 0.05–0.1 ms per frame.

- **Color mode**: **Fix** gives deeper blacks and both eyes the same brightness. **Enhanced** adds film-like color, warmer light at sunrise and sunset, and eyes that adapt to light and dark; Night vision and Light glare come with it. **Off** is DCS's own picture.
- Fix and Enhanced each have their own **Brightness**, **Night brightness**, **Saturation**, **Golden-hour warmth** and **Adaptation**.
- **Panel color correction**: for oversaturated colors on Crystal Super panels. Use this correction or Pimax's, not both.
- The **Color mode key** (none set; Alt+Shift+F9 is free) goes through Off, Fix and Enhanced.

Fix, Enhanced, G vision, Eye-focus blur, Helmet symbols and Sharp HUD don't work while a **Color Grading** preset is on in DCS. If you use one, turn on **Turn off Color Grading** under Color: the preset is off when you launch DCS from DCS Control and comes back about 30 seconds after DCS closes, so DCS started any other way looks as before. Leave DCS Control open for that; if you close it during the flight, the preset comes back the next time you open it. The effects under Color and vision, Far depth, Helmet symbols and Sharp HUD don't work with **MSAA**: set Anti-aliasing in DCS to DLAA, DLSS or off.

### Light fixes

With Quad Views, DCS renders some lights differently inside and outside the focus area, most visibly at night. These fixes correct it. All three are on by default:

- **Fix city lights**: same brightness inside and outside the focus area.
- **Fix stars**: same size inside and outside the focus area.
- **Fix sun glare**: no visible cut at the edge of the focus area.

**Compare**, beside the first two, shows the same moment with the fix off and on. Drag the line to move between the two.

![Compare: city lights with the fix off and on](screenshots/lights-compare.png)

They work with the bundled Quad Views and with Pimax's own, where stars come much closer in size but do not match fully. They also work without Engine Optimizations, and can be switched while you fly.

### Night vision and glare

Both work with **Enhanced** and are on there. Turn either off on this page.

- **Night vision**: color fades in the dark, as it does for your eyes. Lights, instruments and the HUD keep theirs. About 0.08 ms per frame.
- **Light glare**: a halo around bright lights, fires and afterburners. About 0.1 ms per frame.

### G vision

Gray-out, tunnel vision and blackout under G, and a red tint below about −2 G. It works together with DCS's own G effect: **DCS G effect** on **Auto** follows the G-EFFECT option in DCS. **G vision strength** 1 allows a full blackout. With eye tracking the tunnel follows your gaze. In multiplayer the server must allow the export of your own aircraft's data.

### Eye-focus blur

Blurs what is nearer or farther than the point you look at, and turns sharp as soon as your eyes move. It needs eye tracking. About 0.18 ms per frame. Some pilots find it uncomfortable; **Blur strength** 0.5 is subtle.

### Far depth

![Depth](screenshots/perception.png)

More depth on distant aircraft, ships and terrain, from about 50 m to 2 km. The cockpit does not change. It needs the bundled Quad Views, but no eye tracking, and costs under 0.1 ms per frame. **Far depth strength**: Subtle, Default or Strong. Key: **Alt+Shift+F8**.

### Depth boost

More depth outside the cockpit, following where you look. The cockpit, lights and HUD do not change. It needs Quad Views with an eye-tracked focus area.

- **Depth boost mode**: **Realistic** (default) adds depth beyond 150 m. **Enhanced** starts at 3 m, and the world looks smaller.
- **Depth boost strength**, **Start distance** and **Full-strength distance**.
- **Off near the ground**: fades out below this height. Useful for landings.
- **Own aircraft at true depth** (on): other seats and crew stations keep their distance.
- Key: **Alt+Shift+F10**.

### Eye distance

The size and depth of the world. **From the headset** (default) gives the world its true size. **From DCS** uses the IPD set in DCS's VR options. **Set here** uses your own value, 50–80 mm.

### Pupil shift

When your eyes turn, your pupils move by a few millimeters. Pupil shift lets the picture follow, so the cockpit stays still when only your eyes move. It needs eye tracking and no graphics card time. Turn it off if the cockpit moves more with it. The defaults for **Eye rotation radius** and **Lens image distance** suit most people. Key: **Ctrl+Shift+F10**.

### 3D headphone audio

Off by default. Sounds come from their direction, in VR and on a monitor: aircraft and switches above, behind or beside you. Distance, Doppler and canopy effects stay DCS's own, and radio and intercom do not change. Use stereo headphones.

- **Head size**: measure around your head, just above eyebrows and ears. **Small** is 54 cm, **Medium** 57 cm (default), **Large** 60 cm.
- **Ear profile**: how head and ears change a sound from each direction. **Generic** suits most people. **Import SOFA…** adds your own measurement.
- **Head tracking between frames** (on): sounds stay in place in quick head turns.
- **Cockpit space** (Subtle by default): reflections from canopy and panels. They fade in external views. **Cockpit type** fits your aircraft by itself, and **Follow the canopy** gives fewer reflections with the canopy open.
- **Close sounds per ear**, **Maximum 3D sounds**, **3D sound level** and **CPU budget** are under Advanced. A lower budget can mean fewer 3D sounds.
- **Status in DCS** says whether it runs and in which cockpit. Key: **Alt+Shift+F6**.

Launch DCS sets DCS's **Speaker layout** to **Stereo** while it is on. Don't use it together with Windows Sonic or Dolby Atmos for DCS.

### In-flight keys

![Recording a key](screenshots/framegen-hotkey-capture.png)

| Key (default) | What it does |
| --- | --- |
| **Alt+Shift+F12** | Headset panel on or off |
| *(none)* | Frame generation: Native, Auto, 2×, 3× in turn |
| **Alt+Shift+F11** | Engine Optimizations: one beep for off, two for on |
| **Ctrl+Shift+F12** | DLSS 5 |
| **Ctrl+Shift+F10** | Pupil shift: a low beep for off, a high one for on |
| **Alt+Shift+F8** | Far depth: one low beep for off, two high for on |
| **Alt+Shift+F10** | Depth boost: a low beep for off, a high one for on |
| *(none)* | Color mode: Off, Fix, Enhanced, with one, two or three beeps |
| **Alt+Shift+F6** | 3D headphone audio |
| **Ctrl+Alt+F11** | Starts or stops the test suite (fixed) |

**Bind & Sound** beside a key assigns it. While this page is open, a key or combination lights up when you hold it, so you can check it without DCS. This shows that DCS Control reads it, not that DCS answered. A key alone needs Ctrl, Alt or Shift, except F-keys, Pause, Scroll Lock, Insert, Home, End, Page Up and Page Down. A combination DCS uses by default is accepted with a note. Ctrl+Alt with F8 to F12, Page Up or Page Down is reserved.

**Bind & Sound** takes one key or button, or up to four joystick buttons, hat directions and keys held together, from one device or several. It works when the last one goes down, in any order, but not while another of Ctrl, Alt and Shift is held.

- **Record all together**: hold everything, then let go.
- **Record last only**: the same, but only what you pressed last is kept. For a controller whose own modifier already changes the button.
- **Or build it one by one**: choose the device and its button, or the keyboard and its key, and press **Add**. **Show what I press** names the button, hat direction or key you press and picks it in the lists; nothing is added until you press **Add**.
- **On / Off**, beside the title: Off leaves the function without a key, and the page says **Not assigned**. What you had is kept for when you turn it on again.

**Sound** gives the combination a sound, none by default. Choose one from the list, or **Browse** for a WAV file of your own: DCS Control keeps a copy. **Test** plays it.

- Each key has one for **On** and one for **Off**; Color mode has one for Off, Fix and Enhanced, and Frame generation one for Native, Auto, 2× and 3×. It plays only when that part confirms the change inside DCS, so it always tells the real state.

Sounds play on Windows' default sound device and belong to this PC, as the combinations do. The beeps the features have of their own stay: **Key beeps** turns off those of Engine Optimizations and Color mode.

× takes one out, and **Remove combination** brings back the default key. The sounds belong to the key, not to its buttons: they stay when you change the combination, and come back with the next one after you remove it. If another in-flight key already has what you press, the window says which one. When one combination is part of a longer one, the longer one wins. A combination belongs to this PC, not to the preset: on another PC the preset shows the key alone (F16 to F24), which works there too. What you change here waits for **Launch DCS** or **Apply only**, as every setting does, also while DCS runs. A combination works in a DCS launched from DCS Control or its command line. While DCS runs a small program reads the devices and presses that key; it ends with DCS. Its log is `%LOCALAPPDATA%\DcsControl\bindings\reader.log`; it names the combinations used, never what is typed.

**AltGr** counts as Alt. A key with Shift and Ctrl or Alt also works while another window, such as a kneeboard, is in front of DCS. Any other key you choose, and a joystick button, work only with DCS in front.

The **frame generation key** offers only the modes the flight allows. A flight that cannot change its multiplier has Native and its fixed one. A new key applies at the next DCS start. Match refresh then sets DCS's frame limit to the full refresh rate, so Native is not held at half.

### Headset panel

FPS and active features, shown in the headset. With frame generation it is always available; without it, turn on **Headset panel**. **Visible at start**, **Video memory** and **Panel position** are your choice.

The panel shows the frame rate of DCS and of the headset, the frame generation mode and one line per active feature. The **Engine** line says how many optimizations run. When one turns itself off, the panel names it for 10 seconds. [Help](#help) explains every message.

### In flight

The settings you can change while you fly, and the keys that work in the headset. **Changed in this flight** lists what you changed, each with its own way back; **Back to take-off settings** puts everything back as it was when DCS started. **Find another setting** opens the rest. Changes that need a new start of DCS are listed under **Waits for the next launch**. When a part of Engine Optimizations does not support your DCS version, the top bar says so a few seconds after you switch it on. See [Live changes](#live-changes-while-dcs-runs).

### Last flight

After DCS exits, this page shows how the flight went, from the logs of that session:

- the frame rate in the headset and the **smoothness**: the share of the time the headset got its frames on time (Pimax headsets: other headset software doesn't log it);
- **DCS frame rate**: the frames DCS itself drew, without generated ones, on any headset or a monitor. It needs Engine Optimizations;
- **Generated frames**: how long the flight ran with none, 2× and 3×;
- what turned itself off, and what you changed while flying, with **Keep** or **Put back** for each change;
- **Details**: DCS's frame times, DLSS 5, CPU Boost and each part of Engine Optimizations.

**Set and ran** compares the settings of the last launch with what the logs say ran. **Copy** puts it on the clipboard for a report. A part without a log says so.

### Presets

![Presets](screenshots/presets.png)

A preset is a named copy of all your settings: one for day flying, one for night, one for a heavy mission.

- **Save as new…** keeps the settings in use under a name.
- The preset in use follows you: every change is saved into it. **Put back as opened** undoes what you changed since you opened it.
- Switch presets in the top bar or on this page. Launch DCS then applies the new one.
- **Side by side** compares two presets and shows only what differs.
- **Import…** and **Export…** share settings or move them to another PC. Paths to files are left out of an import, and the app names what to choose again.

### DCS and headset

- **Read settings from this PC** and **Guided setup** (see [First run](#first-run)).
- **DCS program** and **DCS settings file** are found by themselves. Change them only if you have more than one DCS.
- **Show the DCS launcher** (off): see [The DCS launcher option](#the-dcs-launcher-option).
- **Sboys driver**, with Pimax through SteamVR: **Download and verify** gets the official 1.3.1 release into `%LOCALAPPDATA%\Programs\CustomHeadset-1.3.1`. In its tool choose About, Install driver. SteamVR then runs the driver from that folder, so keep it. More in [SETUP.md](SETUP.md#sboys--steamvr-route).
- **OpenXR runtime file**: leave it empty to use the runtime of the headset you chose. Choose a file only for another runtime, one your headset choice does not find.

### VR add-ons

Other programs that add to VR in every game, such as OpenKneeboard, OpenXR Toolkit, XRNeckSafer or motion compensation, and whether each works with your settings. **Off for DCS** turns one off only when DCS starts from DCS Control; other games keep it. It shows only for programs that allow this. OpenXR Toolkit does not work with Quad Views, so Home offers to turn it off for DCS when it finds both. An OpenXR frame generation (OFXR) of your own stays off for DCS, except with **Optimizations only**; use **Frame generation** under Picture instead. For VectorXR's head rotation, see [VectorXR head rotation](#vectorxr-head-rotation).

### Help

- **Report a problem** creates one ZIP with the logs and settings (see [Reporting a problem](#reporting-a-problem)). **Save a text report** saves the settings and checks as one file.
- **All features**: the gain, cost, needs and key of each feature.
- **Headset panel messages**: what each message means.
- **Detected on this PC**: headset software, versions and OpenXR layers.
- **Updates and notices**: see [Updates](#updates). **Tour** shows the app again.
- **User manual** opens the manual in a window of its own. The **?** next to a page's title opens it at the section about that page.

#### Checks

![Checks](screenshots/checks.png)

**Check this PC** looks at the headset software, drivers and write access. **To fix** stops Launch DCS, and each entry leads to the setting. **To check** is what only you can verify, such as other frame limiters, motion smoothing or eye calibration. **Files Launch DCS writes** lists every change before you launch.

#### Stock DCS

![Stock DCS with the original files](screenshots/recovery-original-files.png)

**Back to stock DCS** puts every file DCS Control changed back to what was there before. Files that did not exist are removed. In `options.lua` only the settings DCS Control changed go back; your other edits stay. DCS must be closed.

Use it **before repairing or updating DCS**, before uninstalling the app, or whenever you want plain DCS back. The backups are in `%LOCALAPPDATA%\DcsControl\originals`; keep that folder until you have restored.

If that folder was lost (Windows reinstalled, a cleaning tool), Back to stock DCS still finds and removes DCS Control's own files. Mods you installed yourself are not touched. What the lost backups held cannot come back: set those options by hand, or repair DCS.

## Launch DCS

With DCS closed, **Launch DCS**:

1. **checks** the settings. An error stops here, before anything is written;
2. **writes what changed**. The first time a file is written, the original is backed up;
3. **starts DCS** with the VR settings of your profile, for this DCS session only.

Good to know:

- **Start DCS with Launch DCS** for the VR features, CPU Boost and the flight helpers. A Steam or desktop shortcut starts DCS without them; Engine Optimizations, DLSS improvements and 3D headphone audio stay on. Home then names what was not active.
- **Flying on the monitor for a while?** **Launch in 2D** starts DCS on the monitor, with your own window size, frame limit and vertical sync. Your VR settings stay for the next Launch DCS.
- **A dedicated server on the same PC** does not count as DCS running. If Launch DCS has to change files in DCS's `bin` folder, it asks you to close the server first.
- **Steam edition: keep Steam running.**
- **Don't run DCS or the app as administrator.** The VR features cannot start then, and the app refuses to launch.
- Only DLSS 5 and Foveated Super Resolution put files in DCS's `bin` folder. With a DLSS 5 file chosen, that can be so with DLSS 5 off too.

### Live changes while DCS runs

While DCS runs, settings marked **Live** change within about a second. **Change live** in the top bar turns this off. The page [In flight](#in-flight) has the ones you are most likely to want.

| Feature | Changes live | Waits |
| --- | --- | --- |
| Engine Optimizations, when DCS started with them | each part, the key and its beeps | turning on Leave out tiny terrain triangles; the CPU optimizations |
| Quad Views | sharpening, edge blending, periphery contrast, Periphery stability, the eye-tracking settings, Hide the focus edge, Move focus with head angle | the size, shape and resolution of the focus area, Soft focus edge |
| Frame generation, NVIDIA | Generated frames, Motion resolution | everything else |
| Fast head-turn compensation | on or off, when DCS started with frame generation or the headset panel | the soft edge, when DCS started without it |
| DLSS | DLSS improvements | another preset letter and auto exposure: the next mission. A preset on or off: the next launch |
| DLSS 5 | on or off, Model, Intensity, Style and the corrections | the area, the working scale; on or off, when DCS started without DLSS 5 loaded |
| Color and vision | everything | turning on what follows your eyes, when DCS started without eye tracking for it |
| Depth | Pupil shift, Depth boost, the strength of Far depth, Eye distance while Pupil shift or Depth boost runs | turning Far depth on or off, Eye distance without them |
| Sound | everything else | turning it on or off when DCS's speaker setting changes with it, Head tracking between frames, an ear profile imported after the launch |
| Headset panel | position, FPS counter, Video memory | its key |

*Waits* means the next launch unless noted. If one change in a file has to wait, the others in that file wait with it. A switch also waits when it is the first or the last one to need a component, because components load when DCS starts. Changing DLSS 5 or Motion resolution gives a short hitch in the headset. This is normal.

### The DCS launcher option

**Show the DCS launcher** (off by default) opens DCS's own launcher; press **Play** there. It works only when DCS Control was opened from the Start menu or from Explorer. Opened by another program, such as a script runner, Windows can stop DCS from starting; the app then turns the option off and says why.

## Troubleshooting and FAQ

### Can I use DCS Control without VR?

Yes. Choose **Optimizations only** in the headset menu. Engine Optimizations, CPU Boost, Free video memory, DLSS improvements and 3D headphone audio work on a monitor. This choice does not switch VR off in DCS. To fly on the monitor and keep your VR profile, use **Launch in 2D**.

### Which headsets work?

Engine Optimizations and the other features for every pilot work with any headset. Quad Views, frame generation and DLSS 5 work with Pimax headsets, with a Meta Quest through Virtual Desktop or [Link](#meta-quest-link), and with other headsets that run in [SteamVR](#steamvr-headset). For a Pico, see [Pico 4](#pico-4). With any other headset choose **Optimizations only**: your own VR setup stays as it is. [HEADSETS.md](HEADSETS.md) lists every headset.

### Multiplayer and Integrity Check

Many pilots report that DCS Control passes the server's Integrity Check. It is built and tested in single player, and servers set their own rules, so use it online **at your own risk**.

With DLSS 5 or Foveated Super Resolution the app adds files to DCS's `bin` folder (`dxgi.dll`, Cheeky's files). They can be there with DLSS 5 off too, so you can turn it on in flight; **Forget** next to the DLSS 5 file keeps them out from the next launch. The app also installs, with Engine Optimizations on, a hook and a module in `Saved Games\DCS\Scripts`. The same hook and module are also installed, with none of the optimizations running, for the light fixes (on by default with Quad Views), Move focus with head angle, frame generation in VR, Depth boost, Far depth, the effects under Color and vision, DLSS improvements, the DLSS presets and 3D headphone audio. While DCS runs, that module changes some of DCS's functions in memory; none of DCS's own files are changed. If a server refuses you, use **Back to stock DCS** before joining it, and please [report](#reporting-a-problem) what happened.

### Can I use Process Lasso with CPU Boost?

Yes, but let only one of them manage DCS. Home and Checks remind you when Process Lasso is running with CPU Boost on. CPU Boost keeps the cores you chose for DCS in Process Lasso. If Process Lasso also changes DCS's priority while you fly, turn that rule off or leave CPU Boost off.

### My frame rate stayed the same

Your graphics card or the headset's refresh rate is probably the limit: the app mostly saves processor time. Compare one view with **Alt+Shift+F11**. See [what to expect](#engine-optimizations).

### Do I need DLSS 5 for Quad Views or frame generation?

No. Both work without DLSS 5 and without NVIDIA's file.

### How do I get back to normal DCS?

Close DCS and press **Back to stock DCS** on the Help page. The app can stay installed. Don't delete the backups in `%LOCALAPPDATA%\DcsControl` before you have done this.

### Windows Security blocks the download or the update

Windows Security (Microsoft Defender) can report a new setup as a threat when it does not know the file yet. Leave your protection on.

1. Get the setup only from the [Releases page](https://github.com/NIGos/dcs-control/releases). A link in a comment or on another site is not a release.
2. Open **Windows Security → Virus & threat protection → Check for updates** and update its security intelligence. Then download the setup again.
3. If it is still blocked, keep the version you have and [report it](#reporting-a-problem) with the name Windows Security gives the threat.

When an update inside the app is blocked, DCS Control says so and stays open with the version you have. Updates downloaded by the app are checked against the release key before they run.

### Why must I start DCS with Launch DCS?

Launch DCS hands Quad Views, frame generation, DLSS 5 on the focus area, Pupil shift and Depth boost to the DCS it starts, and to no other. Started from Steam, a shortcut or another launcher, DCS runs without them, and without CPU Boost and the flight helpers.

To see how the last flight was started:

- **Home** says **DCS was started without Launch DCS** and names what was missing.
- **Last flight → Set and ran** has a row **DCS start**: with or without Launch DCS.
- In flight, **Alt+Shift+F12** shows the headset panel, with frame generation or **Headset panel** on. It is there only after Launch DCS.

### Why do I get 45 FPS at 90 Hz?

With frame generation at 2×, DCS renders every second frame and the other one is generated: 45 from DCS make 90 in the headset. At 3× it is 30. A counter that counts only DCS's own frames shows 45 or 30, and the headset panel shows both numbers. This is how frame generation works, not a lock.

- For DCS's own 90 while it can hold them, use **Auto** with **Only when needed** (the default).
- With frame generation off, a steady 45 points to motion smoothing: check Pimax Smart Smoothing, SteamVR motion smoothing or Virtual Desktop's Synchronous Spacewarp first.

### Quad Views lowers my frame rate

Quad Views saves graphics card work and adds processor work, because DCS then draws four views instead of two. It costs more than it saves when:

- **the processor sets your frame rate**, as in busy missions. Turn on Engine Optimizations first;
- **the focus area does not follow your eyes**, as on a Meta Quest 3: it has to be large, so it saves less;
- **the focus area is large or very sharp.** **Coverage preview** says how many pixels DCS renders compared with normal stereo: the closer to 100%, the less you gain. Lower **Focus width**, **Focus height** or **Focus resolution**.

To compare, turn frame generation off, fly the same mission from the same spot once with Quad Views on and once with it off, and start both with Launch DCS. If off is faster, leave it off.

### Black screen in the headset / DCS hangs at the start of VR

1. Make sure you started DCS with **Launch DCS** from the app, not from Steam or a shortcut. Started any other way, DCS also loads other OpenXR layers such as VectorXR, which DCS Control turns off only for its own launches.
2. Open **Help → Check this PC** and fix anything under *To fix*. Look for **Other VR add-ons (OpenXR layers)** among the warnings: other OpenXR tools (overlays, older Quad Views or eye-tracking layers) load above the profile's layers and can break it. Disable them for the test.
3. Narrow it down: switch off **Frame generation**, launch; then add features back one at a time (Quad Views → Frame generation → DLSS 5).
4. If it still fails, **Back to stock DCS** and [report it](#reporting-a-problem) with the logs.

### DCS doesn't start

- **Steam edition:** Steam must be running.
- **Administrator:** don't run DCS or the app as administrator, and make sure `DCS.exe` has no "Run as administrator" compatibility flag. Checks flags both.
- **With "Show the DCS launcher" on:** if pressing Play does nothing and `dcs.log` ends with "error code 5", the app was started from inside another program's job. Close it and start it from the Start menu or Explorer, or turn the option off.
- **Write access:** if DCS is under `Program Files` and the profile uses DLSS 5 or Foveated Super Resolution, Launch DCS asks Windows once for permission to write to its `bin` folder (see [Access to the path … is denied](#access-to-the-path--is-denied-dcs-under-program-files)). Don't run the app as administrator instead.
- Read the status line and Checks: any error during Launch stops before DCS starts and says why.
- **A DCS still running in the background:** when DCS has had no window for a minute, or has not responded for several minutes, the status at the top of every page says so and offers **End DCS**. A second click confirms; a DCS that is only loading a mission would lose its progress. A DCS that crashed and still shows its crash window is named too (**DCS has crashed**): close that window, or use **End DCS**. A DCS running with administrator rights can only be ended with them: End DCS then asks Windows for permission.

### "Access to the path … is denied" (DCS under Program Files)

Windows protects `Program Files`: a normal program cannot write there, whatever the antivirus exclusions or the read-only flag say. With DLSS 5 or Foveated Super Resolution, DCS Control writes a few files into DCS's `bin` folder (the DLSS 5 loader and Cheeky's files), so when DCS is installed there, **Launch DCS asks Windows once** (its own prompt) to give your account Modify permission on that folder, then carries on. You can also do it beforehand from **Help → Checks → Write access to game folders → Grant access**, or by hand: folder Properties → Security → Edit → your account → Modify. Don't run DCS Control as administrator instead: DCS would start elevated and ignore the profile's layers. If Windows Security's **Controlled folder access** is on, the check says so: allow DCS Control there (Ransomware protection → Allow an app through Controlled folder access).

### Quest 3: half the frame rate, or Virtual Desktop is not found

- **Half the frame rate**: turn off **Synchronous Spacewarp (SSW)** in the Virtual Desktop app. Checks reminds you with Meta Quest 3.
- **"Virtual Desktop's OpenXR runtime (VDXR) was not found"**: install the Virtual Desktop Streamer, then press **Check this PC**.
- **"Virtual Desktop is not streaming through VDXR"**: connect the Quest, and set the OpenXR runtime to VDXR in the Streamer app.
- **Read settings from this PC picks no headset**: Virtual Desktop and Pimax Play are both running. Close the one you are not flying with and read again.
- **The refresh rate is refused**: the Quest 3 takes 72, 80, 90 or 120 Hz, the Quest Pro 72, 80 or 90 Hz. Pick the rate set in Virtual Desktop.

### An earlier version does not open my profile or preset

An earlier version refuses settings it does not know. Use **Go back to the previous version** on the Help page instead of installing the earlier one by hand: it gives that version the settings and presets you had in it (see [Updates](#updates)).

### Multi-threaded shadows and G-buffer are unavailable

They need D3D11 command lists on DCS's graphics device. Every recent NVIDIA card has them, so on NVIDIA the cause is almost always one of these, and the page Engine Optimizations says which:

- **NVIDIA Control Panel → Manage 3D settings → Antialiasing - MFAA is On**, in Global settings or in the DCS World program profile. Set it to **Off** (in the DCS profile: *Use global setting*). Checks warns about it before you launch; DCS Control reads this setting but never changes it.
- **DCS runs on the processor's integrated graphics** instead of the NVIDIA card: Windows Settings → System → Display → Graphics → DCS → High performance, or disable the integrated graphics.
- **A program hooked into DCS** created the device with threading optimizations off (overlays, ReShade-like tools, some OpenXR layers): try once without them.

*Threaded optimization* in NVIDIA Control Panel does not matter for this.

On AMD cards the driver usually does not offer command lists. Everything else in Engine Optimizations still runs.

**Multi-threading without driver support** lets both parts run there too, with a smaller gain, because DCS's main thread keeps more of the work. It is on by default with AMD or Intel graphics and applies at the next DCS start. The page shows it only on a PC where it matters. On a PC with an NVIDIA card, fix the cause above instead for the full gain.

### ReShade (or another dxgi.dll mod) with DLSS 5

DLSS 5 and Foveated Super Resolution need the file name `dxgi.dll` in DCS's `bin` folder. When another program already has one there (ReShade, an overlay), Checks says so and Launch DCS asks once: **Keep it working** loads it after the DLSS 5 loader (as `dxgi2.dll`), **Set it aside** keeps it off while the profile is applied. It is backed up either way, and **Back to stock DCS** puts it back. If DCS misbehaves with both, turn off *Keep existing dxgi.dll* under DLSS 5.

Checks also names ReShade (or another `dxgi.dll` / `d3d11.dll` add-on) in `bin` whatever the profile. It can run with DCS Control, but DLSS 5, Foveated Super Resolution, Quad Views and Engine Optimizations change how DCS draws, so its effects may cover only part of the image or look different. If they do, turn those off once to find which one it is.

Engine Optimizations works with ReShade, but not every part. Checks says what stays off:

- **ReShade alone:** Faster distant trees, Packed distant trees, Cull hidden distant trees, Redundant state filter, Skip unused effects, Leave out empty terrain items, Fix stars, Fix sun glare, and the DLSS fixes for lights, vapor and canopy glass. The largest optimizations run.
- **With VREM:** also Multi-threaded G-buffer. VREM has its own colors and sharpening, which add to those of DCS Control: use one or the other.
- **With other ReShade add-ons** (`.addon64` files): also Multi-threaded shadows and Multi-threaded G-buffer, the two largest.

### Framegen 3× feels laggy

3× renders only a third of the refresh rate (30 FPS at 90 Hz), so the latency is higher by design and fast sideways motion shows more artifacts. Options:

- Use **Auto** with **Only when needed** (the default) so frames are generated only while DCS falls behind, and 3× only while it can't hold half the refresh rate.
- Lower the load so DCS stays in 2×: smaller **DLSS 5 area**, lower **working scale**, smaller Quad Views focus or DCS graphics settings.
- In 2×, turning the **Smoothness buffer** off removes the one-frame delay, at the cost of more stutter when frame times jump.
- The Last flight page tells you how much time you spent in 2× and 3×.

### Engine Opt.: warming up

The headset panel shows "Engine Opt.: warming up 60%" while shaders are prepared for what is on screen. Until that is done the gain is smaller. The picture is the same meanwhile, and nothing is wrong.

The first flights on a PC take longest. Later flights use what was prepared before; a new map, a new aircraft or a DCS update can warm up again for a short time. **Clear cache** under Engine Optimizations deletes the prepared shaders (with DCS closed).

### VRAM is full (stutters, textures loading late)

- On a card with 16 GB or less, Checks suggests what to turn off first: DLSS 5, then foveated frame generation or frame generation.
- Turn on **Video memory** under Keys and panel to see it in the headset.
- Under Performance, Flight helpers: **Free video memory**, **Low-memory frame generation**, **Smaller mirror window**, **Change the monitor mode**. **At launch on this PC** shows how much the listed programs hold now.
- Foveated frame generation needs less video memory than normal frame generation. **Leave out tiny terrain triangles** uses 156 MB.
- Frame generation reserves a fixed amount of memory, sized by the headset image it receives; it does not grow during a flight. DCS's own texture and terrain settings are the other big lever.

### VectorXR head rotation

[VectorXR](https://github.com/DienerTech/vectorxr)'s **Pivot** turns your view further than your head, so you can check six without turning all the way round. DCS Control turns VectorXR off in the DCS it starts, because its frame generation, Quad Views and Depth would stack on the profile's own. **Keep VectorXR head rotation** (VR add-ons; off by default) leaves it on, for Pivot and, if you want, its Quadviews:

1. Install VectorXR and set up Pivot for DCS in its app (a profile for `DCS.exe`, or its Default Profile).
2. In VectorXR, keep **Frame Generation**, **Quadviews**, **Depth** and **Turbo** off for DCS. DCS Control does those jobs. To use VectorXR's **Quadviews** instead of the bundled one, leave it on there and set **Quad Views** to **Off** here: DCS Control turns on DCS's quad views option for it. Not with DLSS 5 or Foveated Super Resolution, which need normal stereo then.
3. Turn on **Keep VectorXR head rotation**, or press **Turn on** in the note on Home (it appears when VectorXR's Pivot is on for DCS and XRNeckSafer is not), and press **Check this PC**. Checks reads VectorXR's settings (it never changes them) and names any VectorXR module besides Pivot that is on for DCS.

- Use **Bundled Quad Views**, or Quad Views off. Pivot does not work with Pimax's own Quad Views, and Checks says so.
- DCS Control loads VectorXR itself, below Quad Views, only for the DCS it starts: DCS draws the turned view, the focus area still follows your eyes, and the headset gets your real head position, so the image stays steady. Started from Steam or a shortcut, DCS loads VectorXR where Windows registers it, above everything, and loses Quad Views.
- With frame generation, fast turns beyond Pivot's dead zone move the picture further per frame, so generated frames can show a little more blur at edges.
- **3D headphone audio** follows the turned view, as DCS hears it, also between frames.
- **XRNeckSafer** works next to DCS Control too, and Checks shows it on its own line. Don't use it together with VectorXR's Pivot: the two turns add up.

### Quad Views, Pupil shift or frame generation don't start (user name with accents)

DCS's OpenXR loader can't read folders whose path has letters outside plain English, such as José, Łukasz or a Chinese name. When your Windows user folder has such letters, DCS Control puts its layers in `C:\ProgramData\DcsControl-<your account id>` instead, a folder only you, SYSTEM and administrators can change. **Back to stock DCS** removes that folder. If no safe folder can be made, Checks says why.

### DCS Control isn't in my list of OpenXR layers

That's expected. DCS Control doesn't register its layers (frame generation, Quad Views, Pupil shift / Depth boost) in Windows: it switches them on only for the DCS that **Launch DCS** starts. So tools that list the OpenXR layers registered on the PC don't show them, your other games aren't affected, and DCS started from Steam or a shortcut runs without them. In flight, the headset panel (Alt+Shift+F12) shows what is running.

### How do I uninstall?

1. Open the app and press **Back to stock DCS** (Help, or the menu beside Launch DCS) with DCS closed.
2. Uninstall **DCS Control** in **Settings → Apps → Installed apps**, or double-click `Uninstall DCS Control.exe` in the installed folder. Its window says what it removes (the application files after checking them, the shortcuts and the Apps entry). If DCS still has DCS Control's changes, it offers **Put DCS back to stock first** (on by default), so step 1 can be done there too. Your profiles and backups stay, unless you tick **Also delete my DCS Control profiles, settings and logs**. A copy installed with `Install DCS Control.cmd` uninstalls with `files\Uninstall.cmd`; a portable copy is just a folder: delete it.
3. To remove the profiles later by hand, delete `%LOCALAPPDATA%\DcsControl` (or `%LOCALAPPDATA%\DcsVrControl` if you used the app before 0.5.0), only after Back to stock DCS — it holds the backups.

The Sboys driver, if you installed it, is managed by its own tool.

### Does it change my DCS graphics settings?

Only the `options.lua` values a feature needs — the frame limit, desktop VSync, the DCS launcher setting, the small window if you enable it — and only when they differ. **Files Launch DCS writes** lists every change before you launch, and **Back to stock DCS** puts them back. Everything else (DLSS quality, resolution, textures, shadows …) stays yours to set in DCS.

## Reporting a problem

Please open an issue on [GitHub](https://github.com/NIGos/dcs-control/issues) with:

1. **What you did and what happened** (headset, features, 2×/3×/Auto, single-player or multiplayer).
2. **The diagnostic package:** on the **Help** page, under **Report a problem**, press **Create diagnostic package…** right after the flight that went wrong, before starting DCS again (DCS starts its log anew). It saves one ZIP with the logs and settings of DCS, DCS Control and your headset software, crash reports, versions and drivers, and what was set next to what ran. *What's in the package* on the page lists it all. GitHub takes attachments up to 25 MB; share a larger one through a file host. Attach the ZIP to the issue.

> **Privacy:** the package holds only text files. Your Windows user name, PC name and e-mail addresses are replaced by `<user>`, `<pc>` and `<e-mail>`, and account tokens, account ids, Steam IDs, the serial numbers of the headset and of SteamVR controllers, trackers and base stations, network addresses and MAC addresses are removed; nothing is sent anywhere. A name other than your Windows user name (your full name, a company name in a folder) and other players' names in a multiplayer log are not replaced: open the ZIP and look it over before posting.

**"DLSS 5: ON but not applied" in the headset?** **DLSS 5 on the focus area**, on the DLSS 5 tab, reads the last DCS session and says whether DLSS 5 reached the Quad Views focus area, and if not, why (for example DCS running DLSS on images that are not the focus views, or another Quad Views layer in the way), with what to check.

## Support

DCS Control is free. If it improved your flying and you'd like to support the work: [ko-fi.com/nigos](https://ko-fi.com/nigos).
