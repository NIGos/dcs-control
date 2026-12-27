# Headsets

What DCS Control does with each VR headset, and what the headsets' own software offers. State of 2026-12-25; sources are
linked. "Unknown" means that no reliable source was found.

Engine Optimizations, CPU Boost, DLSS improvements and 3D headphone audio work with every headset, and without one. The
table is about the VR features: Quad Views, frame generation and DLSS 5.

**Status**: *flown by us*; *flown by users*; *built, untested*: made from the runtime's documentation and tests without a
headset; *not possible*: with the reason.

| Headset | Connection and runtime | DCS Control 0.8.1 | DCS Control 0.8.2 | Status | What stands in the way |
| --- | --- | --- | --- | --- | --- |
| **Pimax Crystal Super, Crystal, Dream Air** | Pimax Play; Pimax's OpenXR | Pimax headset: all VR features, eye tracked | The same | Flown by us (Crystal Super); by users (Crystal, Crystal Super, Dream Air) | - |
| **The same, through SteamVR** | SteamVR with the Sboys driver; SteamVR's OpenXR | Pimax through SteamVR: all, eye tracked | The same | Flown by us | - |
| **Pimax Crystal Light** | As above | Pimax headset: all VR features, focus fixed | The same | Flown by users | No eye tracking |
| **Pimax 5K, 8K and older** | Pimax Play, or SteamVR (Sboys 1.3.1 for the P2 models) | Pimax headset: all VR features, focus fixed | The same | Unknown | No built-in eye tracking; the Droolon add-on reaches a game through the old PimaxXR only |
| **Quest 3** | Virtual Desktop; VDXR | Meta Quest 3: all, focus fixed | The same | Flown by users | No eye tracking |
| **Quest 3, 3S, 2** | Link cable or Air Link; Meta's OpenXR | Optimizations only | **Meta Quest (Link)**: Quad Views fixed, frame generation, DLSS 5 | Built, untested (a user flew Quad Views alone this way) | No eye tracking. Frame timing of Meta's runtime with frame generation is not measured |
| **Quest 3S, 2** | Virtual Desktop; VDXR | Meta Quest 3: all, focus fixed | The same | Unknown | No eye tracking |
| **Quest Pro** | Virtual Desktop; VDXR | Meta Quest Pro: all, eye tracked | The same | Flown by a user: the focus follows the eyes | Virtual Desktop must forward the tracking data to the PC |
| **Quest Pro** | Link; Meta's OpenXR | Optimizations only | **Meta Quest (Link)**: all; focus fixed, or eye tracked with a developer account | Built, untested | Meta gives the gaze to PC programs in developer mode only |
| **Quest, Pico, Steam Frame, Galaxy XR, Play For Dream** | Steam Link; SteamVR's OpenXR | Optimizations only | **SteamVR headset**: all; focus fixed, or eye tracked if the headset has it | Built, untested | Eye tracking has to be shared in SteamVR's settings |
| **Rift S, Rift CV1** | Meta's PC software and OpenXR | Optimizations only | **Meta Quest (Link)**: Quad Views fixed, frame generation, DLSS 5 | Built, untested | No eye tracking |
| **Bigscreen Beyond 1 and 2** | SteamVR and its OpenXR | Optimizations only | **SteamVR headset**: Quad Views fixed, frame generation, DLSS 5 | Built, untested | No eye tracking |
| **Bigscreen Beyond 2e** | SteamVR and its OpenXR | Optimizations only | **SteamVR headset**: all, eye tracked | Built, untested | - |
| **HP Reverb G2, Samsung Odyssey+, Acer AH101** | SteamVR with the Oasis driver (Windows 11 24H2 and newer) | Optimizations only | **SteamVR headset**: Quad Views fixed, frame generation, DLSS 5 | Built, untested | No eye tracking, except the G2 Omnicept. Oasis needs an NVIDIA card, or AMD RX 5000 and newer |
| **The same on Windows 11 23H2 and older** | Windows Mixed Reality; its OpenXR, or SteamVR's | Optimizations only | Optimizations only; **SteamVR headset** through Windows Mixed Reality for SteamVR | Its own OpenXR: not built. SteamVR: built, untested | Microsoft ended it: no updates after November 2026. Oasis takes its place |
| **Valve Index** | SteamVR and its OpenXR | Optimizations only | **SteamVR headset**: Quad Views fixed, frame generation, DLSS 5 | Built, untested | No eye tracking |
| **HTC Vive, Vive Pro, Vive Pro 2, Cosmos** | SteamVR and its OpenXR | Optimizations only | **SteamVR headset**: Quad Views fixed, frame generation, DLSS 5 | Built, untested | No eye tracking |
| **HTC Vive Pro Eye** | SteamVR with Vive Console | Optimizations only | **SteamVR headset**: all, eye tracked | Built, untested | - |
| **HTC Focus Vision, Focus 3, XR Elite** | Vive Hub or Steam Link; SteamVR's OpenXR | Optimizations only | **SteamVR headset**: Quad Views fixed, frame generation, DLSS 5; Focus Vision eye tracked through Steam Link | Built, untested | Whether the gaze arrives through Vive Hub is unknown |
| **PlayStation VR2** | PC adapter; SteamVR and its OpenXR | Optimizations only | **SteamVR headset**: Quad Views fixed, frame generation, DLSS 5; eye tracked with PSVR2 Toolkit | Built, untested | Sony gives no eye tracking on a PC |
| **MeganeX superlight 8K** | SteamVR with its maker's driver, or the Sboys driver | Optimizations only | **SteamVR headset** (with the Sboys driver: Pimax through SteamVR, focus fixed): Quad Views fixed, frame generation, DLSS 5 | Built, untested | No eye tracking |
| **Somnium VR1** | SteamVR, or Somnium's own OpenXR | Optimizations only | **SteamVR headset** through SteamVR: all; eye tracked if fitted | Built, untested | With its own runtime: Optimizations only; DCS then uses that runtime's own quad views |
| **Varjo Aero, XR-3, XR-4** | Varjo Base; Varjo's OpenXR | Optimizations only: DCS uses Varjo's own quad views, eye tracked | The same | Not built | Little to win: Varjo's runtime already gives eye-tracked quad views, and frame generation and DLSS 5 with it are unknown. Varjo ended support for the Aero and XR-3 on 1 January 2026. Through SteamVR: **SteamVR headset**, eye tracked with Varjo-EyeTracker-SteamVR |
| **Pico 4, 4 Ultra, Neo 3** | Virtual Desktop; VDXR | Meta Quest 3; Meta Quest Pro for a Pico 4 Pro or Enterprise | The same | Unknown | No choice of its own |
| **Pico** | PICO Connect; PICO's OpenXR | Meta Quest 3 or SteamVR headset, with PICO's OpenXR file | **PICO Connect**: Quad Views fixed, frame generation, DLSS 5 | Flown by a user with PICO's file chosen by hand; the choice itself built, untested | No eye tracking this way. Frame generation hands frames over as on Virtual Desktop, not as on SteamVR |

## The headsets

Panel size is per eye; games render more, to make up for the lens. Whether the displays are canted is known for the Valve
Index ([yes](https://www.tomshardware.com/reviews/valve-index-vr-headset-controllers,6205.html)) and unknown for the others.
It needs no setting: Quad Views, frame generation and Pupil shift take each eye's direction from the runtime.

| Headset | Panel per eye | Refresh rate | Eye tracking for a PC program |
| --- | --- | --- | --- |
| Bigscreen Beyond 1, 2, 2e | [2560 × 2560](https://bigscreenvr.com/displays/) | [75 Hz; 90 Hz with 1920 × 1920 enlarged](https://bigscreenvr.com/displays/) | 2e only: [yes, through SteamVR](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) |
| Quest 2, 3S | [1832 × 1920](https://developers.meta.com/vr/essentials/render-scale/) | [72 to 120 Hz](https://developers.meta.com/vr/resources/device-optimization-comparison/) | None |
| Quest 3 | [2064 × 2208](https://developers.meta.com/vr/essentials/render-scale/) | [72 to 120 Hz](https://www.meta.com/en-gb/help/quest/975178886590868/) | None |
| Quest Pro | [1800 × 1920](https://developers.meta.com/vr/essentials/render-scale/) | [72, 80, 90 Hz](https://developers.meta.com/vr/documentation/native/android/mobile-display-refresh-rate/) | [Virtual Desktop, Steam Link; over Link in developer mode](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Meta-Quest-Pro) |
| Rift S | [1280 × 1440](https://developers.meta.com/vr/resources/rift/) | [80 Hz](https://developers.meta.com/vr/resources/rift/) | None |
| Rift CV1 | [1080 × 1200](https://developers.meta.com/vr/resources/rift/) | [90 Hz](https://developers.meta.com/vr/resources/rift/) | None |
| HP Reverb G2 | [2160 × 2160](https://support.hp.com/rs-en/document/c06938191) | [90 Hz; 60 Hz with NVIDIA](https://github.com/mbucchia/Oasis-Driver-for-Windows-Mixed-Reality/wiki/Frequently-Asked-Questions) | [Omnicept Edition only](https://github.com/mbucchia/Oasis-Driver-for-Windows-Mixed-Reality/wiki/HP-Reverb-G2-Omnicept-Edition) |
| Valve Index | [1440 × 1600](https://www.valvesoftware.com/en/index/headset/) | [90, 120, 144 Hz](https://www.valvesoftware.com/en/index/headset/); [80 Hz](https://www.tomshardware.com/reviews/valve-index-vr-headset-controllers,6205.html) | None |
| HTC Vive | [1080 × 1200](https://vive.com/nz/product/vive) | [90 Hz](https://vive.com/nz/product/vive) | None |
| HTC Vive Pro, Pro Eye | [1440 × 1600](https://vive.com/uk/vive-pro-vr) | [90 Hz](https://www.vive.com/hk/product/vive-pro-eye/specs) | [Pro Eye: yes, through SteamVR](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) |
| HTC Vive Pro 2 | [2448 × 2448](https://www.vive.com/us/product/comparison/) | [90, 120 Hz](https://www.vive.com/us/product/comparison/) | None |
| HTC Focus Vision | [2448 × 2448](https://www.vive.com/us/product/vive-focus-vision/overview/) | [90 Hz; 120 Hz in beta](https://www.vive.com/us/product/vive-focus-vision/overview/) | [Steam Link, Virtual Desktop](https://github.com/mbucchia/Quad-Views-Foveated/wiki/HTC-Vive-Focus-Vision) |
| PlayStation VR2 | [2000 × 2040](https://blog.playstation.com/2024/06/03/playstation-vr2-players-can-access-games-on-pc-with-adapter-starting-on-august-7/) | [up to 120 Hz](https://blog.playstation.com/2024/06/03/playstation-vr2-players-can-access-games-on-pc-with-adapter-starting-on-august-7/) | [Not from Sony](https://blog.playstation.com/2024/06/03/playstation-vr2-players-can-access-games-on-pc-with-adapter-starting-on-august-7/); [with PSVR2 Toolkit](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) |
| MeganeX superlight 8K | [3552 × 3840](https://en.shiftall.net/products/meganex8k) | [72, 75, 90 Hz](https://en.shiftall.net/products/meganex8k) | [None](https://en.shiftall.net/products/meganex8k) |
| Somnium VR1 | [2880 × 2880](https://vrgineers.com/somnium-vr1-vr/) | [72, 90 Hz](https://vrgineers.com/somnium-vr1-vr/) | [Optional](https://vrgineers.com/somnium-vr1-vr/) |
| Steam Frame | [2160 × 2160](https://www.uploadvr.com/valve-steam-frame-official-announcement-features-details/) | [72 to 120 Hz; 144 Hz experimental](https://www.uploadvr.com/valve-steam-frame-official-announcement-features-details/) | [Yes, through SteamVR](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) |
| Varjo Aero | [2880 × 2720](https://varjo.com/aero) | [90 Hz](https://varjo.com/aero) | [Yes](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) |
| Varjo XR-4 | [3840 × 3744](https://varjo.com/learning-hub/resolution) | [90 Hz](https://varjo.com/learning-hub/resolution) | [Yes](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) |
| Pico 4 Ultra | [2160 × 2160](https://www.picoxr.com/sg/products/pico4-ultra/specs) | [90 Hz](https://www.picoxr.com/sg/products/pico4-ultra/specs) | [Enterprise and Pro models: Steam Link, Virtual Desktop](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) |
| Pimax Crystal Super | [3840 × 3840](https://www.pimax.com/it/product/crystal-super) | [72, 90 Hz](https://www.pimax.com/it/product/crystal-super) | [Yes](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) |
| Pimax Dream Air | [3840 × 3552](https://www.pimax.com/it/product/dream-air) | [90 Hz](https://www.pimax.com/it/product/dream-air) | [Yes](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) |
| Pimax Crystal Light | [2880 × 2880](https://www.pimax.com/buying-guide/compare-all-models) | As set in Pimax Play | [None](https://github.com/mbucchia/Quad-Views-Foveated/wiki) |
| Pimax Vision 8K X | [3840 × 2160](https://www.tomshardware.com/news/pimax-vision-8k-x-vr-headset) | [75 Hz; 90 Hz and more enlarged](https://www.tomshardware.com/news/pimax-vision-8k-x-vr-headset) | None built in |
| Pimax Vision 5K Super | [2560 × 1440](https://www.tomshardware.com/reviews/pimax-vision-5k-super-review) | [90 to 160 Hz; 180 Hz experimental](https://www.tomshardware.com/reviews/pimax-vision-5k-super-review) | None built in |

## The runtimes

| Runtime | Maintained | Gaze for a PC program | Quad views of its own | Its own reprojection |
| --- | --- | --- | --- | --- |
| **SteamVR** | [Yes](https://gamingonlinux.com/2026/12/steamvr-2-19-is-out-now-with-better-streaming-quality) | [`XR_EXT_eye_gaze_interaction`](https://github.khronos.org/OpenXR-Inventory/runtime_extension_support.html), if the headset's driver delivers it. It is offered without an eye tracker too; then no gaze arrives and the focus stays in the center | None found | [Motion Smoothing](https://partner.steamgames.com/doc/steamhardware/steamframe/vrpreferences): halves the frame rate, so off with frame generation |
| **Meta (Link)** | [Yes](https://www.meta.com/help/quest/140991407990979/) | [`XR_FB_eye_tracking_social` in developer mode](https://github.khronos.org/OpenXR-Inventory/runtime_extension_support.html), Quest Pro only. One version (207) offered `XR_EXT_eye_gaze_interaction` and [crashed when a game used it](https://developers.meta.com/horizon/feedback/vr/investigations/1310677950981838/): keep Meta Horizon Link up to date | None found | [Asynchronous Spacewarp](https://developers.meta.com/vr/documentation/native/pc/asynchronous-spacewarp/): halves the frame rate; off in the [Oculus Debug Tool](https://developers.meta.com/vr/documentation/native/pc/dg-debug-tool/) |
| **Virtual Desktop (VDXR)** | [Yes](https://github.com/mbucchia/VirtualDesktop-OpenXR/wiki) | [Yes, when Virtual Desktop forwards it](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Meta-Quest-Pro) | None found | Synchronous Spacewarp: halves the frame rate, so off with frame generation |
| **Windows Mixed Reality** | [No: removed from Windows 11 24H2, no updates after November 2026](https://learn.microsoft.com/en-us/windows/whats-new/deprecated-features) | [`XR_EXT_eye_gaze_interaction`](https://github.khronos.org/OpenXR-Inventory/runtime_extension_support.html) | None found | Motion reprojection |
| **[Oasis](https://github.com/mbucchia/Oasis-Driver-for-Windows-Mixed-Reality/wiki)** (a SteamVR driver) | [Yes](https://store.steampowered.com/app/3824490) | Through SteamVR, G2 Omnicept only | - | SteamVR's |
| **Varjo** | [XR-4: yes; Aero, XR-3, VR-3: ended 1 January 2026](https://support.varjo.com/hc/en-us/end-of-support-for-older-generation-models-xr-3-vr-3-and-varjo-aero) | [`XR_EXT_eye_gaze_interaction`](https://github.khronos.org/OpenXR-Inventory/runtime_extension_support.html) | [Yes](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) | Unknown |
| **Somnium** | Unknown | [Yes](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) | [Yes](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) | Unknown |
| **PICO Connect** | Unknown | [No](https://github.com/mbucchia/Quad-Views-Foveated/wiki/Using-Eye-Tracking) | None found | Unknown |
| **Pimax Play** | Yes | Yes | Yes | Smart Smoothing: off with frame generation |

[Sboys' driver](https://github.com/sboys3/CustomHeadsetOpenVR) (CustomHeadsetOpenVR) runs these headsets itself: MeganeX
8K, Pimax Dream Air, Crystal Super, Crystal Light, Crystal, 8K and 5K. On a Vive, Index, Bigscreen Beyond, PlayStation VR2
and other wired SteamVR headsets it only adds its own shader; for those the choice is SteamVR headset.

## What our parts need from a runtime

| Part | Needs | When it is missing |
| --- | --- | --- |
| Quad Views | Direct3D 11 and the two ordinary eye views | DCS starts in VR without Quad Views |
| Focus that follows the eyes | `XR_EXT_eye_gaze_interaction` or, with Quad Views only, `XR_FB_eye_tracking_social`, and a gaze | The focus stays in the center; with Quad Views, Last flight says so |
| Frame generation | Direct3D 12 images from the runtime, or the inline way without them; a steady frame wait | DCS starts in VR without generated frames |
| Hand-over on time in SteamVR | The compositor's frame timing | A fixed 3 ms before the refresh, as on the Sboys route |
| DLSS 5 | NVIDIA RTX and the DLSS 5 file; nothing of the runtime | Stays off; Checks says why |
| Pupil shift, Depth boost | A gaze | The eyes count as looking straight ahead |
