# Phase 15 · Helmet symbols UI verification

## Why the controller stalled

Phase 14 reached “Environment ready” and wrote 126 browser profile files. Its Chromium crash dump records “GPU process isn't usable. Goodbye.” at `gpu_data_manager_impl_private.cc:406`. Disabling acceleration still left Chromium dependent on a graphics helper. Moving that helper in-process alone also stalled with a fresh profile. The precise Windows restriction behind the helper failure remains unproven.

Set `DCSVR_SMOKE_SOFTWARE=1` for `DcsControl.exe --web-smoke <fresh-output-prefix>` in a staged app with its components, loader and current docs. This opts only the hidden verification host into software WPF and single-process WebView2 with GPU acceleration and WebGL disabled. Controller creation now times out after 30 seconds. The normal app keeps its browser settings.

## What ran

- Real WebView2, app JavaScript and .NET bridge. Checked Frame generation → Image quality, exact labels, tooltips, Best dot, More, guide navigation and packaged guide agreement. Checked both Sharp HUD states, disabled reasons, keyboard navigation, one Tab stop and Chromium’s accessibility tree. Desktop already hides the VR page, so its disabled reason is checked in the hidden control.
- Four fresh controllers, bridges and services read the saved draft in sequence. A missing field showed Best, followed by explicit Off, Faster and Best. Each edit autosaved. Export and Import used their real buttons with a fixed fixture filename replacing native dialogs. Applied `profile.json` and exported JSON both had to carry the choice. This exercises restart state within one host process.
- At 850 × 620 and 100% and 150% scaling the setting fit with help folded and expanded. The status dot overlapped “Ready to fly”. A failing geometry check reproduced it. Narrower route-button padding through 900 px fixed it.

## Results

BelowNormal Release build and the focused .NET helmet test passed. The original smoke passed 718 checks. One extended run passed 729 checks then exited with Windows heap error `0xC0000374` after 32 screenshots. No dump identified the cause.

**Two consecutive fresh runs of the same build each exited 0**, with 729 checks, all four restart checks, 102 nonempty renders, two helmet previews and no browser console errors or uncaught JavaScript exceptions. No DCS, real GPU or network was used. Tasklist denied access, so process enumeration guarded runs.
