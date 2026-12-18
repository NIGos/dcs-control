# Phase 14 · Helmet symbols

Under **Frame generation → Image quality**, existing profiles without a choice now use Best. Explicit choices survive saving, import and export. Exports and the reproducible `profile.json` pin even Best. Sharp HUD remains independent.

## UI text

**Helmet symbols** — **Best** (default dot, tooltip “Best · default”), **Faster**, **Off**

> Reduces double images when you turn your head.

**More**

> Best covers the whole sharp area. Faster saves video memory but can occasionally cut off symbols at the edge of the sharp area during fast head turns. Off restores the 0.7.7 behavior.

**Feature guide** · Helmet symbols · Clearer symbols

> Fewer double images on helmet displays such as the Apache’s IHADSS.
>
> Best covers the whole sharp area. Off restores the 0.7.7 behavior.
>
> Faster saves video memory but can occasionally cut off symbols at the edge of the sharp area during fast head turns.
>
> Frame generation. Works with Sharp HUD off. Does not cover the A-10C’s HMCS.

## Changes and checks

- Core `Models.cs`, `ProfileValidation.cs`, `ConfigurationWriters.cs`, `ControlService.cs`, `DeploymentPlanner.cs`, App `WebBridge.cs`, `ui/app.js` and `scripts/written-keys.txt`. Whole/pair values are 1/1 and 0/1. Off omits both for the original 0/0 defaults. OFXR patch 0245 labels confirmed modes “Helmet 1 Off”, “Helmet 2 Faster”, “Helmet 3 Best”. The switch still requires developer environment variable `DCSVR_HELMET_HOTKEY`.
- Updated USER_GUIDE, LEVERS, IHADSS, OFXR_LIMITS and RELEASE_NOTES. No manual source here.
- Release app, tests and OFXR built. `Program.cs` and `SettingsMatrixTests.cs` included in 112 distinct passing selected .NET tests, including 10,194 matrix combinations. Off matched 0.7.7 UTF-8 INI hashes for both providers and Sharp HUD states. One PowerShell 7 check skipped. Its Windows PowerShell adaptation verified 481 keys. Both WARP overlay tests passed.
- JS syntax passed. New `smoke.js` checks passed 36 assertions with a substitute DOM. Full smoke stalled creating the WebView2 controller. No live UI or headset verification. Runs used BelowNormal. Tasklist denied access, so process enumeration guarded runs.

## Cost flight

The pilot saw no doubling with either choice. The rig counted 0/870 right-focus cuts with Best versus 1,778/1,778 with Faster. The switch preallocated 152.4 MB on the engine side. Measure total VRAM, render-thread and GPU time (median and p95), and missed slots in separate fresh Best, Faster and Off launches without hotkey or tracing. Repeat identical Apache turns and gaze at 45/90 Hz with Quad Views, then check an aircraft without a helmet display.

## 14b

**Both apply with Sharp HUD on or off.** Only class 1 depends on `SymbologyHelmetOnly`. Type 2 still identifies helmet views, so Best can cover the full focus view. Eligible 2× pairs use the helmet rotation in both settings (`symbology.h:1509–1510,1886–1905,2147,2326`, patch 0242:81–89,280–286,620–638, `hud_symbology.hlsl:214–238`). The control and guide follow the same availability rule.

Final changed text, verbatim

- Control — “Reduces double images during head turns with Sharp HUD on or off.”
- Feature guide — “Frame generation with Sharp HUD on or off. Does not cover the A-10C’s HMCS.”
- User guide summary — “The Helmet symbols setting works with Sharp HUD on or off. Choose Best, Faster or Off under Frame generation.”
- User guide — “The Helmet symbols setting reduces double images on displays such as the Apache’s IHADSS during head turns. It works with Sharp HUD on or off. Best (default) covers the whole sharp area. Faster saves video memory but can occasionally cut off symbols at the edge of the sharp area during fast head turns. Off restores the 0.7.7 behavior. The A-10C’s HMCS is not covered. Restart DCS after changing this setting.”
- Release notes — “The Helmet symbols setting under Frame generation works with Sharp HUD on or off. Best (default) covers the whole sharp area. Faster uses less video memory. Off restores the 0.7.7 behavior.”

BelowNormal checks passed. Both JS files parsed, 72 substitute-DOM assertions passed, and the release notes and helmet tests passed. The Off fixture now covers both original CPU-dependent INIs, verified at 6 and 16 logical processors. No writer change.
