# Phase 12 · Capturing IHADSS

**Keep the existing render point. Capture what selected records actually draw.** R102–105 supply a way to test motion, but no verified link from an Apache draw to its Lua name. Do not divert all type 2.

References use research note numbers, engine source filenames and installed AH-64D script names. The supplied folder contains HANDOFF_report.md but no separate REPORT_* files. Flight 1218d was pending.

## 1. Drawing path

With HUD_MFD_after_DLSS enabled, each eye view goes through DLSS, FP16 OverlayHDRPass, metering, tone mapping, OverlayLDRPass, GUI and headset copy before Quad Views and OFXR (R89:32–48). Apache class-2 changes appear in right periphery and focus (1218b/DcsQvCull.log:552–556, symbology.h:2143–55,2176–83). R94:20–22 confirms HDR on three other aircraft. Scorpion LDR remained unverified (R94:98).

CockpitBase records 0xd0 bytes per entry. ccMTHandlerImpl slot 3 replays handler+0x20 using packed ranges at +0x98. The filter tests +0xc9 (common 0, collimator 1, helmet 2), ignoring +0xc8. Record +0/+8 correspond to RenderObject +0x68/+0x60. Its +0x78 points to record+0x40 (R32:57–68,295–301, R89:56–58, ovl_cpu.h:132–150). GraphicsVista multiplies world by context VP at +0x1b4. FX11 uploads world and MVP inside render (R32:65–75).

Apache selects collimation, additive alpha and HMD_mask.dds (HMD_init.lua:3–29). Controllers act through parents and local masks (COMMON.lua:9–35, CRUISE.lua:19–25). **The hover LOS cross has four line children. The acceleration cue is a circle.** Ring counts alone cannot identify the reticle (DSPLS_Symbology.lua:680–682,716–736, HOVER.lua:48–57). R105:175–190 measured 50 ms steps on F-16 and Hornet HUDs only.

## 2. Identity

No observed tree walk retains a verified name, parent or controller. The resolver validates recorder offsets (ovl_cpu.h:115–127,225–233). The manual map names only NGModel and dx11backend functions (names.json:5–47). The forward recorder excludes OverlayHDR and cockpit stencil includes the canopy (R21:60–62, R65:36). Neither separates strokes.

The existing callback can tag a draw with its resource token before rendering and associate observed uploads afterwards (ovl_cpu.h:1326–1338,1406–1413,1858–1870). That upload is too late to authorize the same draw. Resource keys can alias (R102:75–77). R103:38–40,123–132 showed ladder motion in matrices, yet the velocity marker looked fixed during roll. R102's cockpit-versus-level test needs a head-relative hypothesis for IHADSS. No new or protected hook is needed for observation.

## 3. Colour

HMD_GREEN, stroke font and HMD_symbology.dds are resources (materials.lua:307–330). Opacity, colour and brightness sensitivity are declared (HMD_init.lua:7–23). ILS variants use BlendColor with or without texture (ils.hlsl:58–102). No Apache per-draw brightness binding was established. R41:118–136 locates HDR t0, adapted luminance t1[1].x and exposure/curve in b0. Preserve actual shaded pixels. Shared glare and blur contaminate the second evaluation, and live alpha fails by day (R95:92–97, R96:111–124).

## 4. Texture shortcut

HMD_init.lua:26–32 selects GENERAL and HUD_ONLY_VIEW. TEDAC explicitly uses BAKE (TEDAC_init.lua:50). PNVS/TADS textures are masked video **underlays** (DSPLS_Symbology.lua:1361–1418). No complete symbol texture or 2D export was established. The DLSS switch changes ordering (symbology.h:2180).

## 5. Next build

Preserve raw H/M rows. At scale 1, uploads normally sample one frame in four, potentially one in sixteen (cockpit_ipd.h:5227–5255, ipd_learn_sparse.h:3–9). The reader requires complete coverage (read-helmet-runs.ps1:79–92). R105's every-frame arm was never merged (R105:50–59,270). Missing matrices cannot establish holds.

Restore that arm for tracing. Join full transforms to same-frame eye pose and camera axes (R102:132–142). Compare head, cockpit, level and target motion across labelled turns, attitude changes and page switches. Match the four strokes against clipped before/after HDR snapshots using R102:119–127. Require unique attribution in both right views, zero false fixed cues and no left leakage.

First prove a terminal fixed-only stretch. Save its full pre-image and direct result. This preserves DCS clipping and avoids reconstructing later draws. Process both independently through blur, glare and focus composition. Keep mixed, overlapping or uncertain runs in scene. Require ≤0.5 px and ≤1 code including changed backgrounds before diversion. An unchanged VIEW image cannot satisfy the latter in general (PHASE11-REPORT.md, Colour result).
