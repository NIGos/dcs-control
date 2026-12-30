# DCS Control

> Hi, I'm NIGos, and I make DCS Control.
>
> If it helps you, you can buy me a coffee to help cover the cost of building it. It would mean a lot to me!
>
> **[☕ Buy me a coffee on Ko-fi](https://ko-fi.com/nigos)** · **[Support me on Patreon](https://www.patreon.com/NIG0sModding)**

**A free, open source Windows app that gives DCS World more frames when your processor is the limit, on a monitor or in any VR headset.** For Pimax, Meta Quest and SteamVR headsets it also runs Quad Views, frame generation and DLSS 5 together plus other stuff (Better Colors, Night Sky & Banding Fixes, 3D Audio, Perceptual Depth Boost, etc.)

**[Download](https://github.com/NIGos/dcs-control/releases)** · [Video tour](https://youtu.be/-GRmRwiYnNg) (10 min) · [Manual (PDF)](https://github.com/NIGos/dcs-control/releases/download/v0.8.4-preview/DcsControl-0.8.4-User-Manual.pdf) · [User Guide](docs/USER_GUIDE.md) · [Report a problem](docs/USER_GUIDE.md#reporting-a-problem)

## Does it work for me?

**Without VR?**
Yes. Choose **Optimizations only**: Engine Optimizations, CPU Boost, DLSS improvements and 3D headphone audio all work on a monitor.

**In multiplayer?**
Many pilots report that it passes the server's Integrity Check. I build and test it in single player, and each server sets its own rules, so you use it online at your own risk. [What it adds to DCS](docs/USER_GUIDE.md#multiplayer-and-integrity-check).

**With my headset?**
Engine Optimizations work with every headset. The VR features are made for these:

| Your setup | Choose in the app | What you get in VR |
| --- | --- | --- |
| **Pimax** with Pimax Play | Pimax headset | Quad Views that follow your eyes, frame generation, DLSS 5 |
| **Pimax** with SteamVR and the Sboys driver | Pimax through SteamVR | Quad Views that follow your eyes, frame generation, DLSS 5 |
| **Quest 3** with Virtual Desktop | Meta Quest 3 | Quad Views fixed in the center, frame generation, DLSS 5 |
| **Quest Pro** with Virtual Desktop | Meta Quest Pro | Quad Views that follow your eyes, frame generation, DLSS 5 |
| **Bigscreen Beyond**, Index, Vive, PS VR2, Reverb G2 with the Oasis driver, and others with SteamVR | SteamVR headset | Quad Views fixed in the center, or following your eyes if your headset shares its eye tracking, frame generation, DLSS 5. **Experimental** |
| **Quest 2, 3, 3S, Pro** or **Rift, Rift S** with the Link cable or Air Link | Meta Quest (Link) | Quad Views fixed in the center, frame generation, DLSS 5. **Experimental** |
| **Pico 4** with PICO Connect | PICO Connect | Quad Views fixed in the center, frame generation, DLSS 5. **Experimental** |
| **Pico 4** with Virtual Desktop | Meta Quest 3 | Quad Views fixed in the center, frame generation, DLSS 5 |
| **Varjo**, Windows Mixed Reality without SteamVR, and any other headset | Optimizations only | Your own VR setup stays as it is |

[Every headset in one table](docs/HEADSETS.md)

<p align="center">
  <img src="docs/screenshots/overview-last-flight.png" alt="The Home page of DCS Control: what runs at launch and a summary of the last flight" width="800">
</p>

## How much faster?

About **20–45% more frames per second** when the processor is the limit, and little change when the graphics card is. It depends on your PC, the mission and the view.

| What limits your frame rate | What to look for |
| --- | --- |
| **The CPU, heavy scene**: busy airfield, many units | About **35–45% more frames per second** ([tests, at reduced resolution](docs/MEASUREMENTS.md#r12-stock-vs-all)) |
| **The CPU, lighter scene**: one aircraft parked on the ramp | About **20% more frames per second** ([tests](docs/MEASUREMENTS.md#q46)) |
| **The graphics card** | Little or no gain from the processor savings. Some optimizations for the graphics card save up to about 1 ms per frame each, depending on the view. |
| **The headset’s refresh rate**, already reached | The same frame rate with more room, so fewer late frames |
| **AMD Radeon** | Expect a smaller gain than on NVIDIA from Multi-threaded shadows and Multi-threaded G-buffer |

To see your own gain, turn on Engine Optimizations, hold one view and press **Alt+Shift+F11** to switch them off and on. The individual gains overlap, so don't add them together.

## Install and first flight

1. Download `DcsControl-0.8.4-preview-Setup.exe` from the [Releases page](https://github.com/NIGos/dcs-control/releases) and open it. It adds the Microsoft components it needs if they are missing.
2. Choose your headset in the top bar and start its software. For a monitor, or a headset that isn't listed, choose **Optimizations only**.
3. Turn on **Engine Optimizations** on Home, then try the other features one at a time.
4. Press **Launch DCS**. With the Steam edition, keep Steam running.

Installing changes nothing in DCS. The app writes its changes when you press **Launch DCS** or **Apply only**. Engine Optimizations, DLSS improvements and 3D headphone audio then stay on however you start DCS. For the VR features, CPU Boost and Flight helpers, start DCS with **Launch DCS**.

Prefer a portable copy? Unzip `DcsControl-0.8.4-preview-win-x64.zip` and keep the `files` folder next to `DcsControl.exe`. [More about installing](docs/USER_GUIDE.md#install).

## What it does

**For every pilot**

- **Engine Optimizations** take work off the processor and the graphics card: terrain, trees, objects, shadows and shaders.
- **CPU Boost** gives DCS priority and the best cores while it runs.
- **DLSS improvements** reduce the trails behind canopy frames, aircraft and lights, most of all at dusk and at night. They work with DLSS or DLAA turned on in DCS.
- **3D headphone audio** lets you hear where a sound comes from.
- **Flight helpers** free video memory before the flight, and use less of it while you fly.

**For Pimax, Meta Quest and SteamVR headsets**

- **Quad Views** keeps the area you look at sharp and draws less detail around it, which saves graphics card time. With a Pimax, leave Quad Views on in Pimax Play: the app uses the focus area you set there.
- **Frame generation** on Auto steps in only while DCS can't keep up with the headset. **Sharp HUD** keeps the symbols clean.
- **Fast head-turn compensation** reduces the black edges you see when you turn your head quickly.
- **DLSS 5** gives light and materials a more natural look in the focus area.
- **Light fixes** correct city lights, stars and sun glare, which DCS draws differently inside and outside the focus area.
- **Color, night vision, glare and depth** options make the picture more natural.
- **Headset panel** shows your frame rate and the active features while you fly, and video memory if you like.

You can change settings while DCS runs, see how the last flight went, and keep presets for each kind of flight.

| Engine Optimizations | Quad Views, read from Pimax Play | Back to stock DCS |
| --- | --- | --- |
| ![The Engine Optimizations page](docs/screenshots/engine-optimizations.png) | ![The Quad Views page](docs/screenshots/quad-views-pimax-play.png) | ![The Back to stock DCS page](docs/screenshots/recovery-original-files.png) |

## Requirements

- **Windows 10 or 11, 64-bit**, and **DCS World 2.9**, Steam or standalone. Tested on Steam with 2.9.33.31054 and 2.9.34.31370.
- **Any graphics card** for Engine Optimizations and CPU Boost.
- **For the VR features**, a Pimax, Meta Quest or SteamVR headset set up as in [the table above](#does-it-work-for-me). DLSS 5, Foveated Super Resolution and NVIDIA frame generation need an RTX card; FidelityFX frame generation works on any card.

## Common questions

**Which card do I need for DLSS 5?**
An RTX 50 card runs NVIDIA's own `nvngx_dlssnr.dll`, version 310.8 or 310.9. RTX 20, 30 and 40 cards need a copy changed by an unofficial community patch, at your own risk. You need your own copy of the file: I can't include it or tell you where to get it. Quad Views and frame generation work without it.

**Does it work on AMD Radeon?**
Yes. Choose **FidelityFX** for frame generation. DLSS features need an RTX card.

**Windows warns me about the setup. Why?**
The setup is digitally signed, but Windows can still warn you about a version it does not know yet: choose **More info**, then **Run anyway**. Download it only from the [Releases page](https://github.com/NIGos/dcs-control/releases). If Microsoft Defender reports a threat, leave your protection on and [follow these steps](docs/USER_GUIDE.md#windows-security-blocks-the-download-or-the-update).

**How do I undo it?**
Close DCS and press **Back to stock DCS**. It puts back the files and settings the app changed and removes what it added. Do this before you update or repair DCS, and before you uninstall the app.

**Why do I get 45 FPS at 90 Hz?**
With 2× frame generation, DCS draws 45 frames and the app adds the other 45. Generated frames add some latency, more at 3× than at 2×.

**My frame rate didn't change. Why?**
The app mostly saves processor time, so your graphics card or the headset's refresh rate is probably the limit. Hold one view and press **Alt+Shift+F11** to compare.

**Can I keep my own Quad Views or VectorXR?**
Yes. With **Optimizations only**, your whole VR setup stays as it is. With any other headset setting, set **Quad Views** to **Off** to use the Quad-Views-Foveated you installed yourself; DLSS 5 and Foveated Super Resolution don't work with it. For VectorXR's Pivot, turn on **Keep VectorXR head rotation**. [Quad Views](docs/USER_GUIDE.md#quad-views) and [VectorXR](docs/USER_GUIDE.md#vectorxr-head-rotation) in the guide.

**Can I keep Process Lasso, ReShade or OpenKneeboard?**
Yes. CPU Boost does a similar job to Process Lasso: let only one of them manage DCS. For ReShade with DLSS 5, choose **Keep it working** when the app asks. The [VR add-ons page](docs/USER_GUIDE.md#vr-add-ons) can turn an add-on off for DCS only.

**Is there frame generation on a monitor?**
No, only in VR. NVIDIA DLSS Frame Generation is not part of the app.

**How do I see if frame generation is working?**
Press **Alt+Shift+F12** in flight: the headset panel shows how many frames DCS draws and how many reach the headset.

More answers: [Troubleshooting and FAQ](docs/USER_GUIDE.md#troubleshooting-and-faq).

## What's new

**New in 0.8.4:** DLSS 5 turns on and off in flight, the largest optimizations run with ReShade, **Turn off Color Grading** takes your DCS preset off only while you fly from DCS Control, Last flight shows the frame rate of DCS itself, and light glare looks more natural.

**0.8.3** cut the video memory of frame generation: normal frame generation in VR uses up to about 4 GB less video memory, **Picture for the headset** lets you trade sharpness for memory, Depth boost and Pupil shift are steadier, and a Pico runs the VR features through PICO Connect.

**0.8.2** brought **Light fixes**: city lights, stars and sun glare look right across the whole Quad Views picture, and DLSS 5 keeps blue skies blue and HUD symbols green. SteamVR headsets and Meta Quest (Link) get the VR features. **Fast head-turn compensation** reduces the black edges in quick head turns, and the setup is digitally signed.

**0.8.1** put the video tour on the Help page.

**0.8.0** brought better performance in heavy scenes, smoother frame generation, a redesigned interface with fewer pages, in-flight settings on one page, presets side by side, and the Quest Pro through Virtual Desktop.

[All versions](docs/RELEASE_NOTES.md)

## Support

DCS Control is an early beta. I test it mostly in single player with an NVIDIA RTX card and a Pimax headset, and build it with an AI coding assistant. Found a problem or have an idea? Open an [issue](https://github.com/NIGos/dcs-control/issues/new/choose) and add the diagnostic package from the app's Help page.

## Credits and licences

DCS Control's own code is licensed under the GNU General Public License v3.0 or later ([LICENSE](LICENSE)). It builds on other people's work, each under its own licence:

- **Quad-Views-Foveated** by mbucchia (MIT)
- **CheekyFoveatedDLSS** (GPL-3.0), with local changes
- **OFXR Bridge** by tig3rmast3r and the **djules75 fork** (LGPL-3.0-or-later), with local patches
- **Sboys CustomHeadsetOpenVR** (GPL-2.0 source; downloaded from its official release, not bundled)
- **AMD FidelityFX SDK** (MIT), **Microsoft .NET** and the **WebView2 SDK**

Code contributions in 0.7: the Quest 3 VD route from @Mav87th (GitHub PR #29) and the eye-tracking options from @Heartbreak-1 (GitHub PR #26). Thank you.

The NVIDIA DLSS runtime is not included. Every release has a sources ZIP with the complete corresponding source. Details are in [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md). DCS World is a trademark of Eagle Dynamics; Pimax, NVIDIA and DLSS are trademarks of their owners. This project isn't affiliated with any of them.

Want to build it or see how it works? [Building DCS Control](docs/BUILDING.md).
