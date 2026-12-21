# sps_bench: one terrain pass for two views (NVIDIA single-pass stereo) on DCS's own draws

Why: a toy saved the whole front end of the second view, the timing-only prototype inside DCS (2026-11-19) lost 0.09 ms, and nobody
knew where. The bench replays the recorded draws of the main surface shader with DCS's own vertex and pixel shader, constants, order
and the terrain's own geometry, and takes the suspects apart. Textures are noise, the forest is synthetic, the occluders are a shape laid over the terrain
(a cockpit hiding 60 % of it in each view, or the own aircraft): those three are not DCS's.

    py -3 -I make_scene.py TERRAIN.surface5 CENSUS_DIR SCENE.own OUT.sps      (data of DCS: only into artifacts\)
    .\build.ps1 -Out <repo>\artifacts\sps-bench
    .\run.ps1 -Dir <repo>\artifacts\sps-bench -VerifyOnly -Warp               images, no GPU
    .\run.ps1 -Dir <repo>\artifacts\sps-bench -Log <file>                     times, exclusive lock, 4 scenes x 2 pairs

Pairs: `lr` left + right periphery, `pf` left periphery + left focus. A card or driver without the feature: its arms are left out and
nothing of the vendor's is called; the rest runs.

| Suspect | Read from |
|---|---|
| second view without its occluders | `Sno` - `S`; laying them down first costs `X0p` - `X0` |
| whole instance lists to both views | `FW` - `FB` (trees: whole list, union with two bits a tree); `FA` a list per view |
| price of arrays, of the mode, of the pixel shader clone | `B` - `A`, `Bon` - `B`, `S` - `Sps` |
| the merged front end itself | (`An` - `Sn`) / (`Aoff` - `A0`): share of the second front end that is saved |
| copies, composite | `X` - `X0`, `X0` - `Sno` |
| beside the compute cull (E3) | `CX`, `CX0` against `C` |
| without the vendor | `G` geometry shader, `D` instances with the index from the vertex shader |

## The line (written 2026-12-21, before any run)

Against the best that exists without it, medians, both low scenes (`low_f2`, `low_f1`), lower 95 % bound at least two thirds of the line:

- **GO for left + right as DCS is now:** `X` saves 0.30 ms or more. With the compute cull shipped the same line is `CX` against `C`: 0.15 ms.
- **GO only with DCS's motion vectors and depth made as arrays:** `X` misses it, `X0` (with the cull: `CX0`) meets it. The five colour slices are copied in
  both: DCS's shaders read them as one block, and target views over two such blocks overlap, which D3D11 does not bind (`-Off 5` shows it).
- **GO for periphery + focus:** `X` or `Xp` of pair `pf` saves 0.15 ms an eye or more.
- Neither ramp scene may lose more than 0.05 ms; else only behind a triangle count.
- Everything else is a NO-GO for that pair. No arm without its added costs (`S`, `Sno`, `CS`, `FB`) decides anything.

The prototype in DCS (`[D3D] StereoTerrain`, timing only, src/sps_terrain.h) is entry `stereo` of the lever list, scene low. It is judged by the
column "DCS GPU, rough", not by the list's own verdict (that one is about the render thread): GO at -0.25 ms or better with the upper bound
under -0.10; NO-GO at -0.10 or worse; between them OPEN. It counts only if the module's lines say `merged` on 95 % of the frames
and `dead=0`. A right eye that is wrong is expected and says nothing.

## What an exact left + right form still needs

The recorded frames (2.9.30, four scenes) show that the list of surface draws of each eye is an ordered part of their union, with the same constants and the same
level centre: the draws can be merged. But the right eye's clip rows (b11 rows 20-23) reach no recorded constant buffer before the left eye's
surface run has ended, in any of the four; they come first with the right eye's own LightsBuffersPass. So they must be read from DCS's memory at the left pass
and compared with the uploaded bytes at the right one, DCS drawing on a difference. Whether that memory is final by then has not been
looked at in a running DCS. Stage 1 therefore uses late constants, and its picture is wrong.

## AMD

AMD has a neighbour of it, not the same thing: AGS view broadcast (`agsDriverExtensionsDX11_SetViewBroadcastMasks`, driver 16.50 on, extension
bit `AGS_DX11_EXTENSION_MULTIVIEW`). The driver replicates a draw to viewports and slices, and the vertex shader runs once per view and asks which one
it is. So it saves draw calls, not vertex work, which is the part this is about; and its masks give every combination of viewport and slice unless
the per-slice mask form fits. Sources: gpuopen-librariesandsdks.github.io/ags/group__multiview.html, github.com/mbucchia/AMD-MVR-Adapter.
Arm `D` is the same division of work in plain D3D11.3 and is what any other card would get. Nothing here was run on an AMD card.
