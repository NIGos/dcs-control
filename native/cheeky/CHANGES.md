# What DCS Control changed in Cheeky, and why

By theme, in the order of the commits (`git log --grep "^Cheeky:" -- native/cheeky/source` has them with every detail). Only
what the sources do not say themselves is written out here.

| Theme | Main files in `source/` |
|---|---|
| Quad Views focus pair | `src/dcs_quad_focus_*`, `openxr_layer/openxr_layer.cpp`, `src/hooks.cpp` |
| Status block, logs | `src/dcs_status_block.hpp`, `src/dcs_trace_ring.hpp`, `src/dcs_log_roll.hpp`, `uevr/runtime.cpp` |
| Cheeky's own menu and keys off | `src/dcs_menu_env.hpp`, `standalone/host.cpp`, `uevr/runtime.cpp`, `openxr_layer/openxr_layer.cpp` |
| DLSS 5 key, live settings | `standalone/dcs_nr_hotkey.hpp`, `standalone/dcsvr_keys.h`, `uevr/dcs_session_settings.hpp`, `uevr/dcs_live_reload*` |
| DCS's own focus feature not created | `src/dcs_deferred_feature.inc`, `src/dcs_feature_ledger.inc`, `src/dcs_hold_upscale.hpp` |
| Transport textures | `src/d3d11_d3d12_transport.cpp`, `src/dcs_vram_probe.hpp` |
| DLSS 5 area and cost | `src/dlss_nr.cpp`, `src/nr_codec_shader.hpp`, `src/d3d11_d3d12_transport.cpp` |
| DLSS 5 failures, fences | `src/dcs_nr_failure_latch.hpp`, `src/dlss_nr_lifetime.cpp` |
| DLSS 5 brightness, colour, exposure | `src/nr_codec_shader.hpp`, `src/dcs_nr_exposure.*` |
| DCS's exposure for DLSS SR | `src/dcs_transport_exposure.inc` |
| Early device, transport worker | `src/dcs_transport_prewarm.inc`, `src/dcs_transport_worker*` |
| NGX shutdown arguments | `src/hooks.cpp`, `src/d3d11_d3d12_transport.cpp`, `tests/fake_ngx.cpp` |
| Feature reuse, histories | `src/dcs_feature_reuse.hpp`, `src/dcs_key_handover.hpp`, `src/dcs_create_retry.hpp`, `src/d3d12_backend.cpp`, `src/crop_motion.cpp` |
| Hooks and discovery | `src/dcs_hook_scan_policy.hpp`, `src/dcs_near_block.hpp`, `src/graphics_observer.cpp`, `standalone/host.cpp` |
| Loader | `bootstrap/dxgi_proxy.cpp`, `bootstrap/loader.cpp` |
| OpenXR spaces | `openxr_layer/openxr_layer.cpp` |
| Tests on a busy PC | `tests/`, the label `alone` in `CMakeLists.txt` and `cmake/Standalone.cmake` |
| Tests once each | `tests/gaze_tests.cpp`, `tests/eye_calibration_tests.cpp`; the label `other-games` in `CMakeLists.txt` |

## Cheeky's own menu and keys

- F8 is DCS's radio menu item 8 and Alt+Shift+F8 is DCS Control's Far depth: both opened the menu, which takes the mouse.
  Pilots bind Alt+Shift+/ and Alt+Shift+. too, and what these switch is saved. `DCSVR_CHEEKY_MENU=1` in DCS's environment
  brings all of it back.
- The layer still shows a menu in the headset when a host opens one: without the picture the mouse would be gone for no visible
  reason. That menu has no controller pointer.

## Transport textures

- One set of textures a view, not one a ring slot: the shared fence puts every frame in order (D3D11 writes, D3D12 waits, works
  and signals, D3D11 waits before its next command), so the copies never overlapped. About 105 MB a slot at 1764x2480.
- The two focus views share the textures: nothing in them outlives a frame and the views run one after the other. A view adopts
  another's texture of the same role, size, format and flags, with one COM reference each. A view whose wait could not be queued
  makes every view of the device wait on the CPU.
- Cached views keep their resource alive, so an address cannot come back as another resource while it is cached.

## DLSS 5 area and cost

- The three intermediate textures of DLSS 5 (HDR output, colour proxy, neural output) are shared by the views for the same
  reason: the model's history is in the NR feature, not in them.
- At working scale 1.0 the encode and decode load one texel instead of four: the bilinear weights are 1, 0, 0, 0, the bits equal.
  The test is on a constant, not per pixel, which cost 5 % at other scales.
- Not done: filtered fetches in the decode. The sampler's 8-bit weights put it up to 2/1023 off in SDR, more in HDR
  (`tests/dcs_nr_codec_tests.cpp --sampled` prints the numbers).
- `NrTransitionWidth` may be 0.45, not 0.30, so that the fade can match the one of the Quad Views focus area. It lies inside the
  region: a wider fade costs nothing.

## DLSS 5 failures, fences

- One fence a queue with a rising value, not a new fence for each submission. A value is taken only when its Signal succeeded, so
  a second try never goes back. Without a shared fence: one a point, as upstream.

## DLSS 5 brightness, colour, exposure

- The model gives a slightly darker picture; on the focus views alone that showed as a disc about 5 % darker. `NrBrightnessMatch`
  measures input against output and scales by the smoothed ratio, within 0.9 to 1.1.
- Colour above paper white: upstream (f94ec4d9) adds what the model changed. Below working scale 1 that gives dark pixels beside
  bright ones the bright one's change, so here it is a ratio where the scene is below the proxy.

## Early device, transport worker

- The private D3D12 device, NGX and the DLSS 5 runtime took about 2 s of the first 3D frame. They are made when DCS creates the
  focus feature, at the mission load; DLSS 5 starts 2 s after a view's first proof.
- Only frames whose composite does not depend on the evaluation's outcome go to the worker, and never a view's first ones. Every
  hooked NGX call of DCS drains the worker first, so NGX is never used from two threads.

## NGX shutdown arguments

- The driver's Shutdown1 (`_nvngx.dll` 32.0.16.2147) takes a hidden status pointer second and writes it always. Upstream's hook only
  worked because it compiled to a jump that left the register alone. An export's arguments are known from one driver only, so
  the shutdown and release hooks pass all four registers on as they came, and Cheeky's own calls give a valid pointer.

## Foveated Super Resolution

- Not done: the focus sits up to one output pixel off where output over render size is not whole (`src/foveation.cpp` rounds its
  place down, 0.5 px on average at 3000/1740). A bilinear read at the lost fraction halves the contrast of one-pixel strokes at
  half a pixel, and the sharpness would change with every step of the gaze.

## Hooks and discovery

- Every loaded module was searched four times a second, about 2.8 % of a core. The hooks depend only on the module list, so the
  search now follows loads and unloads, otherwise every 10 s.
- The host finds DXGI's Present with software devices (upstream e3bbb3ed), not with two hardware devices while DCS starts its own.

## OpenXR spaces

- Virtual Desktop's runtime refuses `xrCreateActionSpace` before the action sets are attached (upstream 303c30a5, first part).
