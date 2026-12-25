"""Apply the opt-in DCS focus-pair adaptation to the pinned Cheeky checkout.

Reset-then-apply, like the OFXR fork's patches: the patches only ever see a pristine tree at the pinned revision. A
marker in the checkout's git folder records the hash of this script and patches/cheeky; while it matches, the tree is
already patched and nothing runs. Otherwise every tracked file is restored, untracked files are removed (ignored build
output stays), and the whole adaptation is applied again. Nothing is ever fetched.

The marker also records the tree the apply left (a hash of `git diff HEAD` and the untracked file list). The reset
refuses a tree that differs from it (local edits since the last apply, which it would erase) unless --force is given;
a pristine tree, or one exactly as the last apply left it, resets without asking.
"""
from pathlib import Path
import hashlib
import re
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parent.parent
source = root / 'external/cheeky'
pinned_revision = 'd6c18b2'
force = '--force' in sys.argv[1:]

def git(*arguments):
    return subprocess.run(['git', '-C', str(source), *arguments], check=True, capture_output=True, text=True).stdout.strip()

def tree_state():
    """Hash of the tree's changes against HEAD (tracked diff and untracked, not ignored, files); None when pristine."""
    diff = subprocess.run(['git', '-C', str(source), 'diff', 'HEAD', '--binary'], check=True, capture_output=True).stdout
    untracked = subprocess.run(['git', '-C', str(source), 'ls-files', '--others', '--exclude-standard', '-z'], check=True, capture_output=True).stdout
    if not diff and not untracked:
        return None
    return hashlib.sha256(diff + b'\0untracked\0' + b'\0'.join(sorted(untracked.split(b'\0')))).hexdigest()

def read_marker():
    """(patches hash, tree hash) from the marker; tree is None in a marker of an earlier version (one line)."""
    if not marker.is_file():
        return None, None
    lines = marker.read_text(encoding='ascii').split()
    return (lines[0] if lines else None), (lines[1] if len(lines) > 1 else None)

def patch_hash():
    digest = hashlib.sha256(Path(__file__).resolve().read_bytes())
    patches = root / 'patches/cheeky'
    for path in sorted(p for p in patches.rglob('*') if p.is_file()):
        digest.update(b'\0' + path.relative_to(patches).as_posix().encode('utf-8') + b'\0' + path.read_bytes())
    return digest.hexdigest()

if not git('rev-parse', 'HEAD').startswith(pinned_revision):
    raise RuntimeError(f'external/cheeky is not at the pinned revision {pinned_revision}; check it out first (never fetched here)')
marker = source / git('rev-parse', '--git-dir') / 'dcs-control-patches'  # an absolute git dir replaces source
wanted = patch_hash()
applied_patches, applied_tree = read_marker()
if applied_patches == wanted:
    print('Cheeky patches unchanged since they were applied; skipped.')
    raise SystemExit(0)
# The reset below erases every change in the tree: only ever this script's own. "partial" is an apply that failed
# half-way (its own changes, whatever they are); a one-line marker of an earlier version recorded no tree.
current_tree = tree_state()
legacy = applied_patches is not None and applied_tree is None
if current_tree is not None and applied_tree != 'partial' and not legacy and current_tree != applied_tree and not force:
    sys.stderr.write('external/cheeky has local edits since the Cheeky patches were last applied (see git -C external/cheeky '
                     'diff HEAD and its untracked files); resetting it would erase them. Move them into scripts/patch-cheeky.py '
                     'or patches/cheeky, or stash them, then run again; or run with --force to discard them.\n')
    raise SystemExit(1)
if legacy and current_tree is not None:
    print('The marker of an earlier patch-cheeky.py recorded no tree; resetting external/cheeky as before.')
# A failed apply leaves a "partial" marker, so the next run resets again.
marker.write_text('pending partial\n', encoding='ascii')
git('checkout', '--', '.')
git('clean', '-fdq')

def replace(relative, before, after, count=1):
    """Replaces exactly `count` anchors; a pristine tree is the only valid input."""
    path = source / relative
    value = path.read_text(encoding='utf-8')
    actual = value.count(before)
    if actual != count:
        raise RuntimeError(f'{relative}: expected {count} anchors, found {actual}')
    path.write_text(value.replace(before, after), encoding='utf-8', newline='\n')

shutil.copyfile(root / 'patches/cheeky/dcs_quad_focus_env.hpp', source / 'src/dcs_quad_focus_env.hpp')
shutil.copyfile(root / 'patches/cheeky/dcs_quad_focus_policy.hpp', source / 'src/dcs_quad_focus_policy.hpp')
shutil.copyfile(root / 'patches/cheeky/dcs_quad_focus_gate.inc', source / 'src/dcs_quad_focus_gate.inc')
replace('openxr_layer/projection_selection.hpp', '    bool unsupported{};', '    bool unsupported{};\n    unsigned first_view{};')
replace('openxr_layer/projection_selection.hpp', 'ProjectionSelection select_projection(const XrFrameEndInfo* info, IsDummySwapchain is_dummy_swapchain)', 'ProjectionSelection select_projection(const XrFrameEndInfo* info, IsDummySwapchain is_dummy_swapchain, bool quad_focus = false)')
replace('openxr_layer/projection_selection.hpp', 'if (projection->viewCount != 2 || !projection->views)', 'if ((projection->viewCount != 2 && !(quad_focus && projection->viewCount == 4)) || !projection->views)')
replace('openxr_layer/projection_selection.hpp', '        selected.projection = projection;', '        selected.projection = projection;\n        selected.first_view = projection->viewCount == 4 ? 2U : 0U;')

helper = '''// DCS VR Control: opt-in focus-pair adapter; stereo behavior stays upstream.
bool dcs_quad_focus_enabled() noexcept {
    return cheeky::dcsvr::dcs_quad_focus_env(); // read once per process (dcs_quad_focus_env.hpp)
}
bool dcs_supported_view_configuration(XrViewConfigurationType type) noexcept {
    return type == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO ||
        (dcs_quad_focus_enabled() && type == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO);
}
'''
replace('openxr_layer/openxr_layer.cpp', '#include <vector>\n\nnamespace {\n', '#include <vector>\n\nnamespace {\n\n' + helper)
replace('openxr_layer/openxr_layer.cpp', '#include "projection_selection.hpp"', '#include "projection_selection.hpp"\n#include "../src/dcs_quad_focus_policy.hpp"')
replace('openxr_layer/openxr_layer.cpp', '            target.array_index = source.array_index;', '''            const auto focus_chain = swapchains.find(source.swapchain);
            if (dcs_quad_focus_enabled() && focus_chain != swapchains.end() && focus_chain->second.create_info.mipCount == 1)
                target.flags |= cheeky::foveated_dlss::dcs_quad_focus_single_mip;
            target.array_index = source.array_index;''')
replace('openxr_layer/openxr_layer.cpp', '''                    if (sub_image.imageArrayIndex != 0U) {
                        state.ambiguous_resource = true;
                    }''', '''                    if (selected.first_view == 2U) {
                        const auto focus_chain = swapchains.find(sub_image.swapchain);
                        if (focus_chain == swapchains.end() || focus_chain->second.session != session ||
                            !cheeky::foveated_dlss::dcs_quad_focus_subimage_valid(
                                focus_chain->second.create_info.width, focus_chain->second.create_info.height,
                                focus_chain->second.create_info.arraySize, focus_chain->second.create_info.mipCount,
                                sub_image.imageArrayIndex, sub_image.imageRect.offset.x, sub_image.imageRect.offset.y,
                                sub_image.imageRect.extent.width, sub_image.imageRect.extent.height))
                            state.ambiguous_resource = true;
                    } else if (sub_image.imageArrayIndex != 0U) {
                        state.ambiguous_resource = true;
                    }''')
replace('openxr_layer/openxr_layer.cpp', '        extension_availability(next_gipa);', '        (dcs_quad_focus_enabled() ? ExtensionAvailability::absent : extension_availability(next_gipa));')
replace('openxr_layer/openxr_layer.cpp', '        extension_availability(next_gipa, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);', '        (dcs_quad_focus_enabled() ? ExtensionAvailability::absent : extension_availability(next_gipa, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME));')
replace('openxr_layer/openxr_layer.cpp', 'info->primaryViewConfigurationType !=\n                XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;', '!dcs_supported_view_configuration(info->primaryViewConfigurationType);')
replace('openxr_layer/openxr_layer.cpp', 'locate_info->viewConfigurationType !=\n                XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;', '!dcs_supported_view_configuration(locate_info->viewConfigurationType);')
replace('openxr_layer/openxr_layer.cpp', '    if (XR_FAILED(result) || locate_info == nullptr || count == nullptr ||\n        views == nullptr || capacity < CHEEKY_GAZE_MAX_VIEWS ||\n        *count != CHEEKY_GAZE_MAX_VIEWS) {', '''    const bool quad_focus = locate_info && dcs_quad_focus_enabled() &&
        locate_info->viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO;
    const unsigned expected_views = quad_focus ? 4U : 2U;
    if (XR_FAILED(result) || locate_info == nullptr || count == nullptr ||
        views == nullptr || capacity < expected_views || *count != expected_views) {''')
replace('openxr_layer/openxr_layer.cpp', '    // App views may be head-relative.', '    const auto* focus_views = views + (quad_focus ? 2U : 0U);\n\n    // App views may be head-relative.')
# The focus pair's views: every views[ inside this function reads focus_views[ (\bviews never matches focus_views).
path = source / 'openxr_layer/openxr_layer.cpp'
text = path.read_text(encoding='utf-8')
start = text.index('    const auto* focus_views = views + (quad_focus ? 2U : 0U);')
# Rewrite only this function (it ends at the first column-0 brace), never later functions.
end = text.index('\n}\n', start)
text = text[:start] + re.sub(r'\bviews\[', 'focus_views[', text[start:end]) + text[end:]
path.write_text(text, encoding='utf-8', newline='\n')
replace('openxr_layer/openxr_layer.cpp', '    std::array<XrView, 2> motion_views{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};', '    std::array<XrView, 4> motion_storage{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}, {XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};\n    auto* motion_views = motion_storage.data() + (quad_focus ? 2U : 0U);')
replace('openxr_layer/openxr_layer.cpp', '            2, &motion_count, motion_views.data())) && motion_count == 2 &&', '            expected_views, &motion_count, motion_storage.data())) && motion_count == expected_views &&')
# The stationary-space locate feeds only the stereo marker calibration (observe_pose), which DCS quad focus sessions
# keep off (eye_calibration_enable below): on four views it would run Quad Views' whole gaze pipeline a second time
# per frame for nothing. It is skipped there (observe_pose still sees motion_valid=false); where it runs it carries
# the application's next chain, so a foveated-rendering request reaches the layers below unchanged.
replace('openxr_layer/openxr_layer.cpp', '    if (calibration_local_space != XR_NULL_HANDLE) {\n        XrViewLocateInfo motion_info{XR_TYPE_VIEW_LOCATE_INFO};\n',
    '    if (!quad_focus && calibration_local_space != XR_NULL_HANDLE) {\n        XrViewLocateInfo motion_info{XR_TYPE_VIEW_LOCATE_INFO};\n        motion_info.next = locate_info->next;\n')
replace('openxr_layer/openxr_layer.cpp', '        snapshot.session_generation = session->generation;', '''        snapshot.session_generation = session->generation;
        if (dcs_quad_focus_enabled() && session->view_configuration == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO)
            snapshot.status_flags |= 1U << 12U;''')
replace('openxr_layer/openxr_layer.cpp', '            it->second.create_info.arraySize == 1;\n    });', '            it->second.create_info.arraySize == 1;\n    }, dcs_quad_focus_enabled());')
replace('openxr_layer/openxr_layer.cpp', 'projection->views[eye].pose', 'projection->views[eye + selected.first_view].pose')
replace('openxr_layer/openxr_layer.cpp', 'projection->views[eye].fov', 'projection->views[eye + selected.first_view].fov')
replace('openxr_layer/openxr_layer.cpp', 'projection->views[eye].subImage', 'projection->views[eye + selected.first_view].subImage')
replace('openxr_layer/openxr_layer.cpp', 'projection->views[view_index].subImage', 'projection->views[view_index + selected.first_view].subImage')
replace('openxr_layer/openxr_layer.cpp', 'owner->second.view_configuration == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;', 'dcs_supported_view_configuration(owner->second.view_configuration);')
replace('openxr_layer/openxr_layer.cpp', 'state.view_configuration != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;', '!dcs_supported_view_configuration(state.view_configuration);')

replace('src/gaze_foveation.hpp', 'void apply_next_jump_preview', 'bool dcs_quad_focus_processing_allowed(DlssViewId view_id, IUnknown* output, unsigned x, unsigned y, unsigned width, unsigned height, bool& reset_original) noexcept;\n\nvoid apply_next_jump_preview')
replace('src/gaze_foveation.cpp', '#include "gaze_foveation.hpp"', '#include "gaze_foveation.hpp"\n#include "dcs_quad_focus_policy.hpp"')
replace('src/gaze_foveation.cpp', 'struct ViewState {', 'struct ViewState {\n    DcsQuadFocusTransition dcs_quad_focus_transition{};')
replace('src/gaze_foveation.cpp', 'bool calculate_coordinated_crop(', '#include "dcs_quad_focus_gate.inc"\n\nbool calculate_coordinated_crop(')
gate = '''    ID3D11Resource* dcs_output{};
    if (parameters) parameters->Get("Output", &dcs_output);
    if (!dcs_quad_focus_processing_allowed(reinterpret_cast<DlssViewId>(handle), dcs_output,
            get_ui(parameters, "DLSS.Output.Subrect.Base.X"), get_ui(parameters, "DLSS.Output.Subrect.Base.Y"),
            get_ui(parameters, "OutWidth"), get_ui(parameters, "OutHeight"))) {
        release_d3d11_transport_view(handle);
        diagnostic_note_d3d11_execution_path(D3D11ExecutionPath::game_fallback);
        static std::atomic<std::uint64_t> skipped{};
        const auto n = ++skipped;
        if (n <= 8 || (n & (n - 1)) == 0)
            trace_event("DCS quad focus: preserving unmapped/peripheral view handle=%p count=%llu", handle,
                static_cast<unsigned long long>(n));
        return original(context, handle, parameters, callback);
    }
'''
# The two DX11 callback variants share the same gate. Calibration wrapping still
# observes their original output, so cold-start mapping can converge.
for name in ['evaluate_d3d11_impl', 'evaluate_d3d11_c_impl']:
    path = source / 'src/hooks.cpp'
    text = path.read_text(encoding='utf-8')
    start = text.index('NgxResult ' + name + '(')
    anchor = text.index('    const auto settings = current_settings();', start)
    text = text[:anchor] + gate + text[anchor:]
    path.write_text(text, encoding='utf-8', newline='\n')
replace('src/hooks.cpp', '    ID3D11Resource* dcs_output{};', '    bool dcs_reset_original{};\n    ID3D11Resource* dcs_output{};', count=2)
replace('src/hooks.cpp', 'get_ui(parameters, "OutWidth"), get_ui(parameters, "OutHeight"))) {', 'get_ui(parameters, "OutWidth"), get_ui(parameters, "OutHeight"), dcs_reset_original)) {', count=2)
replace('src/hooks.cpp', '        release_d3d11_transport_view(handle);\n        diagnostic_note_d3d11_execution_path(D3D11ExecutionPath::game_fallback);', '''        release_d3d11_transport_view(handle);
        skip_dlss_nr_history(reinterpret_cast<DlssViewId>(handle));
        struct ResetScope {
            NgxParameters* bag{}; unsigned saved{};
            ResetScope(const NgxParameters* p, bool reset) {
                if (reset && p && ngx_succeeded(p->Get("Reset", &saved))) {
                    bag = const_cast<NgxParameters*>(p); bag->Set("Reset", 1U);
                }
            }
            ~ResetScope() { if (bag) bag->Set("Reset", saved); }
        } reset_scope(parameters, dcs_reset_original);
        diagnostic_note_d3d11_execution_path(D3D11ExecutionPath::game_fallback);''', count=2)
replace('CMakeLists.txt', 'set_tests_properties(CheekyMixedCalibrationTests PROPERTIES TIMEOUT 60)', 'set_tests_properties(CheekyMixedCalibrationTests PROPERTIES TIMEOUT 300)')
shutil.copyfile(root / 'patches/cheeky/dcs_quad_focus_layer_tests.inc', source / 'tests/dcs_quad_focus_layer_tests.inc')
replace('tests/openxr_calibration_tests.cpp', 'void layer_policy() {', '#include "dcs_quad_focus_layer_tests.inc"\n\nvoid layer_policy() {')
replace('tests/openxr_calibration_tests.cpp', '        projection_policy();', '        projection_policy();\n        dcs_quad_focus_layer_test();')
replace('tests/openxr_calibration_tests.cpp', 'int run_openxr_calibration_tests() {', '''int run_dcs_quad_focus_layer_tests() {
    try { dcs_quad_focus_layer_test(); return 0; }
    catch (const std::exception& e) {
        SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", nullptr);
        std::cerr << "DCS quad focus adapter: " << e.what() << '\\n';
        return 1;
    }
}
int run_openxr_calibration_tests() {''')
replace('tests/gaze_tests.cpp', 'int main(int argc, char** argv) {', '''int run_dcs_quad_focus_layer_tests();
int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--dcs-quad-focus") == 0) return run_dcs_quad_focus_layer_tests();''')
replace('CMakeLists.txt', 'add_test(NAME CheekyGazeTests COMMAND CheekyTests)', '''add_test(NAME CheekyGazeTests COMMAND CheekyTests)
add_test(NAME DcsQuadFocusLayerTests COMMAND CheekyTests --dcs-quad-focus)''')
# Four-view layout side channel: the NGX gate's size-bijection proof and live
# diagnostics need the peripheral extents, which the two-slot gaze ABI omits.
replace('openxr_layer/openxr_layer.cpp', '        (dcs_quad_focus_enabled() && type == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO);\n}\n', """        (dcs_quad_focus_enabled() && type == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO);
}
// Last submitted VARJO layout (views 0/1 peripheral, 2/3 focus) for the NGX gate.
std::mutex dcs_quad_layout_mutex;
cheeky::foveated_dlss::DcsQuadLayoutV1 dcs_quad_layout{};
std::uint64_t dcs_quad_layout_sequence{};
""")
replace('openxr_layer/openxr_layer.cpp', """            if (!selected.projection) {
                for (auto& view : state.submitted_views) view = {};
            }""", """            if (dcs_quad_focus_enabled()) {
                cheeky::foveated_dlss::DcsQuadLayoutV1 layout{};
                layout.structure_size = sizeof(layout);
                layout.session_generation = state.generation;
                if (const auto* quad = selected.projection; quad && selected.first_view == 2U && !state.ambiguous_resource) {
                    layout.valid = 1U;
                    for (unsigned view = 0; view < 4U; ++view) {
                        const auto& image = quad->views[view].subImage;
                        layout.width[view] = image.imageRect.extent.width > 0 ? static_cast<std::uint32_t>(image.imageRect.extent.width) : 0U;
                        layout.height[view] = image.imageRect.extent.height > 0 ? static_cast<std::uint32_t>(image.imageRect.extent.height) : 0U;
                        layout.array_index[view] = image.imageArrayIndex;
                        layout.swapchain[view] = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(image.swapchain));
                    }
                }
                std::lock_guard layout_lock(dcs_quad_layout_mutex);
                const bool changed = layout.valid != dcs_quad_layout.valid || layout.width != dcs_quad_layout.width ||
                    layout.height != dcs_quad_layout.height || layout.array_index != dcs_quad_layout.array_index ||
                    layout.session_generation != dcs_quad_layout.session_generation;
                layout.sequence = ++dcs_quad_layout_sequence;
                layout.publication_qpc = query_qpc();
                dcs_quad_layout = layout;
                if (changed)
                    log_startup("dcs_quad_layout valid=%u generation=%llu peripheral=%ux%u,%ux%u focus=%ux%u,%ux%u arrays=%u,%u,%u,%u selected=%u first_view=%u selection_ambiguous=%u selection_unsupported=%u ambiguous_resource=%u\\n",
                        layout.valid, static_cast<unsigned long long>(layout.session_generation),
                        layout.width[0], layout.height[0], layout.width[1], layout.height[1],
                        layout.width[2], layout.height[2], layout.width[3], layout.height[3],
                        layout.array_index[0], layout.array_index[1], layout.array_index[2], layout.array_index[3],
                        selected.projection ? 1U : 0U, selected.first_view, selected.ambiguous ? 1U : 0U,
                        selected.unsupported ? 1U : 0U, state.ambiguous_resource ? 1U : 0U);
            }
            if (!selected.projection) {
                for (auto& view : state.submitted_views) view = {};
            }""")
replace('openxr_layer/openxr_layer.cpp', 'extern "C" __declspec(dllexport) void __cdecl\nCheekyOpenXR_SetSimulationPattern(', """extern "C" __declspec(dllexport) std::uint32_t __cdecl
CheekyOpenXR_GetDcsQuadLayout(void* const output, const std::uint32_t output_size) {
    if (output == nullptr || output_size < sizeof(cheeky::foveated_dlss::DcsQuadLayoutV1)) return 0U;
    std::lock_guard lock(dcs_quad_layout_mutex);
    std::memcpy(output, &dcs_quad_layout, sizeof(dcs_quad_layout));
    return dcs_quad_layout.structure_size != 0U ? 1U : 0U;
}

extern "C" __declspec(dllexport) void __cdecl
CheekyOpenXR_SetSimulationPattern(""")

# Session-only settings change for the in-flight toggle: same validation as "set", but never written to the INI,
# so every launch starts from the applied profile and restore never sees a hotkey state as a user edit.
replace('uevr/runtime.cpp', '        else if (action == "set") {', '        else if (action == "set" || action == "set_session") {')
replace('uevr/runtime.cpp', '        s.message = "Settings applied"; request_save(s); return true;', '        s.message = "Settings applied"; if (action != "set_session") request_save(s); return true;')

# With the Quad Views focus adapter nothing in Cheeky is placed by gaze (Quad Views owns foveation and DLSS-NR covers
# whole focus views), so the stereo marker calibration, which stamps coloured squares into the image and never
# converges on four views, stays off in DCS VR Control sessions.
replace('uevr/runtime.cpp', '        eye_calibration_enable(true);\n        s.cadence.reset();', '''        {
            wchar_t quad_focus[2]{};
            eye_calibration_enable(!(GetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", quad_focus, 2) == 1 && quad_focus[0] == L'1'));
        }
        s.cadence.reset();''')

# In-game DLSS-NR toggle: the key chosen in DCS VR Control (DCSVR_NR_HOTKEY), polled at the game's own Present.
shutil.copyfile(root / 'patches/cheeky/dcs_nr_hotkey.hpp', source / 'standalone/dcs_nr_hotkey.hpp')
replace('standalone/host.cpp', '#include "overlay.hpp"\n', '#include "overlay.hpp"\n#include "dcs_nr_hotkey.hpp"\n')
replace('standalone/host.cpp', '        cheeky::standalone::overlay_present(chain, queue.Get(), ui);\n', """        // DCS VR Control: the chosen key toggles DLSS-NR while the game window is in front.
        static cheeky::standalone::DcsNrHotkey nr_hotkey;
        static const cheeky::standalone::DcsNrHotkeySpec nr_key = [] {
            cheeky::standalone::DcsNrHotkeySpec spec{};
            char text[16]{};
            const auto length = GetEnvironmentVariableA("DCSVR_NR_HOTKEY", text, sizeof(text));
            if (length > 0 && length < sizeof(text)) cheeky::standalone::dcs_nr_parse_hotkey(text, spec);
            return spec;
        }();
        const auto foreground = GetForegroundWindow();
        DWORD foreground_process{};
        const bool game_foreground = foreground && GetWindowThreadProcessId(foreground, &foreground_process) &&
            foreground_process == GetCurrentProcessId();
        nr_hotkey.poll(cheeky::standalone::dcs_nr_hotkey_down(nr_key, [](unsigned key) { return (GetAsyncKeyState(int(key)) & 0x8000) != 0; }), game_foreground,
            [](std::string& json) {
                std::vector<char> buffer(32768);
                if (!runtime_snapshot || !runtime_snapshot(buffer.data(), static_cast<std::uint32_t>(buffer.size()))) return false;
                json = buffer.data();
                return true;
            },
            [](const char* text) { return runtime_command && runtime_command(attachment, text); },
            [](const char* message) { log_host(message); });
        cheeky::standalone::overlay_present(chain, queue.Get(), ui);
""")
replace('tests/openxr_calibration_tests.cpp', '#include "../openxr_layer/projection_selection.hpp"\n', '#include "../openxr_layer/projection_selection.hpp"\n#include "../src/dcs_quad_focus_policy.hpp"\n#include "../standalone/dcs_nr_hotkey.hpp"\n')
# Live status block for the in-headset diagnostic overlay (OFXR fork patch): Local\DcsVrControlStatus-<pid>,
# published from the runtime tick at most every 100 ms; the quad focus gate feeds its accept/reject counts.
# Each anchor below keeps the earlier insertions contiguous, so re-running stays idempotent.
shutil.copyfile(root / 'patches/cheeky/dcs_status_block.hpp', source / 'src/dcs_status_block.hpp')
shutil.copyfile(root / 'patches/cheeky/dcs_status_runtime.inc', source / 'uevr/dcs_status_runtime.inc')
shutil.copyfile(root / 'patches/cheeky/dcs_status_tests.inc', source / 'tests/dcs_status_tests.inc')
replace('src/gaze_foveation.cpp', '#include "dcs_quad_focus_policy.hpp"\n', '#include "dcs_quad_focus_policy.hpp"\n#include "dcs_status_block.hpp"\n')
replace('uevr/runtime.cpp', 'extern "C" __declspec(dllexport) void CheekyRuntime_Tick(', '#include "dcs_status_block.hpp"\n#include "../standalone/dcs_nr_hotkey.hpp"\n#include "dcs_status_runtime.inc"\nextern "C" __declspec(dllexport) void CheekyRuntime_Tick(')
replace('uevr/runtime.cpp', '        nr_was_down = nr_down;\n    } catch (...) { set_processing_allowed(false); }', '        nr_was_down = nr_down;\n        dcs_status_publish(s, renderer);\n    } catch (...) { set_processing_allowed(false); }')
replace('tests/openxr_calibration_tests.cpp', '#include "../standalone/dcs_nr_hotkey.hpp"\n', '#include "../standalone/dcs_nr_hotkey.hpp"\n#include "../src/dcs_status_block.hpp"\n')
replace('tests/openxr_calibration_tests.cpp', 'int run_dcs_quad_focus_layer_tests() {', '''#include "dcs_status_tests.inc"
int run_dcs_status_tests() {
    try { dcs_status_block_test(); return 0; }
    catch (const std::exception& e) { std::cerr << "DCS VR status block: " << e.what() << '\\n'; return 1; }
}
int run_dcs_quad_focus_layer_tests() {''')
replace('tests/gaze_tests.cpp', '    if (argc == 2 && std::strcmp(argv[1], "--dcs-quad-focus") == 0) return run_dcs_quad_focus_layer_tests();', '''    if (argc == 2 && std::strcmp(argv[1], "--dcs-quad-focus") == 0) return run_dcs_quad_focus_layer_tests();
    if (argc == 2 && std::strcmp(argv[1], "--dcs-status") == 0) { int run_dcs_status_tests(); return run_dcs_status_tests(); }''')
replace('CMakeLists.txt', 'add_test(NAME DcsQuadFocusLayerTests COMMAND CheekyTests --dcs-quad-focus)', 'add_test(NAME DcsQuadFocusLayerTests COMMAND CheekyTests --dcs-quad-focus)\nadd_test(NAME DcsVrStatusTests COMMAND CheekyTests --dcs-status)')
# DX11->DX12 transport: one texture set per view instead of one per ring slot. Every frame is serialized by the shared
# fence (D3D11 writes -> Signal -> D3D12 Wait ... D3D12 Signal -> D3D11 Wait before any later D3D11 command), so the
# extra copies never overlapped (~105 MB per slot at 1764x2480 NR). Allocators and timing queries stay per slot.
transport = 'src/d3d11_d3d12_transport.cpp'
texture_fields = ('color|depth|motion_vectors|output|peripheral_color|peripheral_depth|peripheral_motion_vectors|'
    'peripheral_output|nr_color|nr_depth|nr_motion_vectors|input_width|input_height|sr_motion_width|sr_motion_height|'
    'output_width|output_height|peripheral_render_width|peripheral_render_height|peripheral_output_width|'
    'peripheral_output_height|peripheral_motion_width|peripheral_motion_height|peripheral_enabled|nr_input_width|'
    'nr_input_height|nr_output_width|nr_output_height|nr_motion_width|nr_motion_height|color_format|motion_format|output_format')
replace(transport, """struct TransportSlot {
    SharedTexture color;
    SharedTexture depth;
    SharedTexture motion_vectors;
    SharedTexture output;
    SharedTexture peripheral_color;
    SharedTexture peripheral_depth;
    SharedTexture peripheral_motion_vectors;
    SharedTexture peripheral_output;
    bool nr_before{};
    SharedTexture nr_color;
    SharedTexture nr_depth;
    SharedTexture nr_motion_vectors;
    ID3D12CommandAllocator* allocator{};""", """// DCS VR Control: one shared texture set per view. D3D11 and the private D3D12
// queue are serialized by the shared fence on every frame: D3D11 writes the
// inputs, signals, D3D12 waits; D3D12 signals and D3D11 waits before any later
// D3D11 command (composite, NR copies, the next frame's input copies). A second
// or third texture copy therefore never overlapped. Only CPU-reset objects
// (command allocators, timing queries) need one copy per in-flight ring slot.
// Error paths that could not queue the D3D11 wait mark the view unordered and
// the next frame waits on the CPU (TransportView::unordered).
struct TransportTextures {
    SharedTexture color;
    SharedTexture depth;
    SharedTexture motion_vectors;
    SharedTexture output;
    SharedTexture peripheral_color;
    SharedTexture peripheral_depth;
    SharedTexture peripheral_motion_vectors;
    SharedTexture peripheral_output;
    bool nr_before{};
    SharedTexture nr_color;
    SharedTexture nr_depth;
    SharedTexture nr_motion_vectors;
    bool native_sr{}; // NR-only on the game's own DX11 DLSS: no SR textures.
    bool nr_in_place{}; // NR before upscaling runs on the SR input textures.
    std::uint32_t input_width{};
    std::uint32_t input_height{};
    std::uint32_t sr_motion_width{}, sr_motion_height{};
    std::uint32_t output_width{};
    std::uint32_t output_height{};
    std::uint32_t peripheral_render_width{};
    std::uint32_t peripheral_render_height{};
    std::uint32_t peripheral_output_width{};
    std::uint32_t peripheral_output_height{};
    std::uint32_t peripheral_motion_width{};
    std::uint32_t peripheral_motion_height{};
    bool peripheral_enabled{};
    std::uint32_t nr_input_width{};
    std::uint32_t nr_input_height{};
    std::uint32_t nr_output_width{};
    std::uint32_t nr_output_height{};
    std::uint32_t nr_motion_width{};
    std::uint32_t nr_motion_height{};
    DXGI_FORMAT color_format{DXGI_FORMAT_UNKNOWN};
    DXGI_FORMAT motion_format{DXGI_FORMAT_UNKNOWN};
    DXGI_FORMAT output_format{DXGI_FORMAT_UNKNOWN};
};

struct TransportSlot {
    bool nr_before{}; // Processing order of this slot's pending timing queries.
    ID3D12CommandAllocator* allocator{};""")
replace(transport, """    std::uint64_t done_value{};
    std::uint32_t input_width{};
    std::uint32_t input_height{};
    std::uint32_t sr_motion_width{}, sr_motion_height{};
    std::uint32_t output_width{};
    std::uint32_t output_height{};
    std::uint32_t peripheral_render_width{};
    std::uint32_t peripheral_render_height{};
    std::uint32_t peripheral_output_width{};
    std::uint32_t peripheral_output_height{};
    std::uint32_t peripheral_motion_width{};
    std::uint32_t peripheral_motion_height{};
    bool peripheral_enabled{};
    std::uint32_t nr_input_width{};
    std::uint32_t nr_input_height{};
    std::uint32_t nr_output_width{};
    std::uint32_t nr_output_height{};
    std::uint32_t nr_motion_width{};
    std::uint32_t nr_motion_height{};
    DXGI_FORMAT color_format{DXGI_FORMAT_UNKNOWN};
    DXGI_FORMAT motion_format{DXGI_FORMAT_UNKNOWN};
    DXGI_FORMAT output_format{DXGI_FORMAT_UNKNOWN};
};

struct TransportView {
    DlssViewId view_id{};
    std::array<TransportSlot, transport_slot_count> slots{};
    std::uint32_t next_slot{};
};""", """    std::uint64_t done_value{};
};

struct TransportView {
    DlssViewId view_id{};
    std::array<TransportSlot, transport_slot_count> slots{};
    std::uint32_t next_slot{};
    TransportTextures textures{};
    bool unordered{};
};""")
replace(transport, """    release_shared_texture(slot.output);
    release_shared_texture(slot.motion_vectors);
    release_shared_texture(slot.depth);
    release_shared_texture(slot.color);
    release_shared_texture(slot.peripheral_output);
    release_shared_texture(slot.peripheral_motion_vectors);
    release_shared_texture(slot.peripheral_depth);
    release_shared_texture(slot.peripheral_color);
    release_shared_texture(slot.nr_motion_vectors);
    release_shared_texture(slot.nr_depth);
    release_shared_texture(slot.nr_color);
    release(slot.nr_allocator);
    release(slot.allocator);
    slot = {};
}""", """    release(slot.nr_allocator);
    release(slot.allocator);
    slot = {};
}

void release_textures(TransportTextures& textures) noexcept {
    release_shared_texture(textures.output);
    release_shared_texture(textures.motion_vectors);
    release_shared_texture(textures.depth);
    release_shared_texture(textures.color);
    release_shared_texture(textures.peripheral_output);
    release_shared_texture(textures.peripheral_motion_vectors);
    release_shared_texture(textures.peripheral_depth);
    release_shared_texture(textures.peripheral_color);
    release_shared_texture(textures.nr_motion_vectors);
    release_shared_texture(textures.nr_depth);
    release_shared_texture(textures.nr_color);
    textures = {};
}""")
replace(transport, """        for (auto& slot : view.slots) release_slot(slot);
    }
    device.views.clear();""", """        for (auto& slot : view.slots) release_slot(slot);
        release_textures(view.textures);
    }
    device.views.clear();""")
replace(transport, """            for (auto& slot : iterator->slots) release_slot(slot);
            device.views.erase(iterator);""", """            for (auto& slot : iterator->slots) release_slot(slot);
            release_textures(iterator->textures);
            device.views.erase(iterator);""")
replace(transport, """    // Only called after the slot's completion fence has passed. Release the""",
    """    // Only called after the view's last private submission completed. Release the""")
replace(transport, """[[nodiscard]] bool slot_matches(
    const TransportSlot& slot,""", """[[nodiscard]] bool slot_matches(
    const TransportTextures& slot,""")
replace(transport, """    TransportDevice& device,
    TransportSlot& slot,
    const CropGeometry& crop,""", """    TransportDevice& device,
    TransportSlot& slot,
    TransportTextures& textures,
    const CropGeometry& crop,""")
replace(transport, """    const DXGI_FORMAT output_format,
    const bool nr_before
) noexcept {
    // Slot is idle; preserve textures""", """    const DXGI_FORMAT output_format,
    const bool nr_before,
    const bool textures_ready,
    const bool nr_in_place
) noexcept {
    // Slot is idle; preserve textures""")
replace(transport, """    // Disabled groups must not retain stale textures behind newly written""", """    // Matching textures may still be in use by queued work: never touch them.
    if (textures_ready) return true;
    // Disabled groups must not retain stale textures behind newly written""")
replace(transport, """        ))) {
        release_slot(slot);
        return false;
    }""", """        ))) {
        release_textures(textures);
        return false;
    }""")
# Texture fields inside initialize_slot (from its texture section to the end of the function).
value = (source / transport).read_text(encoding='utf-8')
start = value.index('    // Matching textures may still be in use by queued work: never touch them.')
end = value.index('\n}\n', start)
value = value[:start] + re.sub(r'\bslot\.(' + texture_fields + r'|nr_before)\b', r'textures.\1', value[start:end]) + value[end:]
(source / transport).write_text(value, encoding='utf-8', newline='\n')
replace(transport, """[[nodiscard]] bool wait_for_slot(TransportDevice& device,
    ID3D11DeviceContext* context, const TransportSlot& slot) noexcept {
    if (!slot.done_value) return true;""", """[[nodiscard]] bool wait_for_value(TransportDevice& device,
    ID3D11DeviceContext* context, const std::uint64_t done_value) noexcept {
    if (!done_value) return true;""")
value = (source / transport).read_text(encoding='utf-8')
start = value.index('[[nodiscard]] bool wait_for_value(TransportDevice& device,')
end = value.index('\n}\n', start)
value = value[:start] + value[start:end].replace('slot.done_value', 'done_value') + value[end:]
(source / transport).write_text(value, encoding='utf-8', newline='\n')
replace(transport, """    return ready;
}

[[nodiscard]] bool recover_init_contract(""", """    return ready;
}

[[nodiscard]] bool wait_for_slot(TransportDevice& device,
    ID3D11DeviceContext* context, const TransportSlot& slot) noexcept {
    return wait_for_value(device, context, slot.done_value);
}

// After a frame whose D3D11 wait was not queued (or whose Signal failed), fence
// the queue again and wait on the CPU before D3D11 touches the shared textures.
[[nodiscard]] bool wait_for_transport_idle(TransportDevice& device,
    ID3D11DeviceContext* context) noexcept {
    const auto target = device.next_fence_value++;
    if (FAILED(device.queue12->Signal(device.fence12, target))) return false;
    return wait_for_value(device, context, target);
}

[[nodiscard]] bool recover_init_contract(""")
# Texture fields in the evaluation path (slot -> view textures); timing/allocator fields stay per slot.
value = (source / transport).read_text(encoding='utf-8')
start = value.index('    auto& slot = view->slots[view->next_slot++ % transport_slot_count];')
# The DCS review round turned the function's return type into bool; match either spelling.
end = start + re.search(r'(?:void|bool) release_d3d11_transport_view\(', value[start:]).start()
value = value[:start] + re.sub(r'\bslot\.(' + texture_fields + r')\b', r'textures.\1', value[start:end]) + value[end:]
(source / transport).write_text(value, encoding='utf-8', newline='\n')
replace(transport, """    auto& slot = view->slots[view->next_slot++ % transport_slot_count];
    if (!wait_for_slot(*device, context, slot)) {""", """    auto& slot = view->slots[view->next_slot++ % transport_slot_count];
    auto& textures = view->textures;
    // Shared textures (create_shared_texture): any unordered view orders them all.
    const bool device_unordered = std::any_of(device->views.begin(), device->views.end(),
        [](const TransportView& other) { return other.unordered; });
    if (device_unordered) {
        if (!wait_for_transport_idle(*device, context)) {
            release(context4);
            return reject_transport(D3D11TransportStatus::transport_slot_busy);
        }
        for (auto& other : device->views) other.unordered = false;
    }
    if (!wait_for_slot(*device, context, slot)) {""")
replace(transport, """    if (!slot_matches(
            slot, reconstruction,""", """    const bool textures_match = textures.native_sr == native_sr && slot_matches(
            textures, reconstruction,""")
replace(transport, """        ) && !initialize_slot(
            *device, slot, reconstruction,""", """        );
    // Resizing frees textures the previous frame (any slot) may still use.
    if (!textures_match && !wait_for_value(*device, context, pending_work(*view))) {
        release(context4);
        return reject_transport(D3D11TransportStatus::transport_slot_busy);
    }
    if (!textures_match) textures.native_sr = native_sr;
    if ((!textures_match || !slot.allocator || !slot.timing_end || (settings.nr_enabled && !slot.nr_allocator)) &&
        !initialize_slot(
            *device, slot, textures, reconstruction,""")
replace(transport, """            color_desc.Format, motion_desc.Format, output_desc.Format, nr_before
        )) {
        release(context4);""", """            color_desc.Format, motion_desc.Format, output_desc.Format, nr_before, textures_match, nr_in_place
        )) {
        release(context4);""")
replace(transport, """    TimingScope timing{context, slot};""", """    slot.nr_before = nr_before;
    TimingScope timing{context, slot};""")
replace(transport, """    if (FAILED(device->queue12->Signal(device->fence12, slot.done_value)) ||
        FAILED(context4->Wait(device->fence11, slot.done_value))) {
        release(context4);""", """    if (FAILED(device->queue12->Signal(device->fence12, slot.done_value)) ||
        FAILED(context4->Wait(device->fence11, slot.done_value))) {
        view->unordered = true;
        release(context4);""")
replace(transport, """                    slot.done_value = nr_done_value;
                    if (SUCCEEDED(context4->Wait(
                            device->fence11, nr_done_value
                        )) && nr_succeeded) {""", """                    slot.done_value = nr_done_value;
                    const bool nr_ordered = SUCCEEDED(context4->Wait(
                            device->fence11, nr_done_value
                        ));
                    if (!nr_ordered) view->unordered = true;
                    if (nr_ordered && nr_succeeded) {""")
replace(transport, """                } else {
                    nr_succeeded = false;
                    slot.dlss_timing_query_count = 2U;
                }""", """                } else {
                    view->unordered = true;
                    nr_succeeded = false;
                    slot.dlss_timing_query_count = 2U;
                }""")

# DCS NR-only transport (Enabled=0, NrEnabled=1, full-view NR, no peripheral DLAA): switching to it rebuilds exactly
# one 7-texture set for the view (SR color/depth/motion/output + NR color/depth/motion), not one per ring slot, and
# steady frames allocate nothing.
replace('tests/runtime_host_tests.cpp', '''    require(command(attachment, "1\\n22\\nset\\nEnabled=false\\nNrEnabled=true"), "Enable independent NR-only transport");
    require(ngx_succeeded(evaluate(context, handle, &parameters, nullptr)), "NR-only transport evaluation");''', '''    const auto total_allocations = [&] { const auto counts = allocations(); return counts[0] + counts[1] + counts[2]; };
    const auto log_count = [&](const char* text) {
        std::ifstream log(log_path);
        unsigned count{};
        for (std::string line; std::getline(log, line);) count += line.find(text) != std::string::npos ? 1U : 0U;
        return count;
    };
    // Before NR over the whole view still uses the private SR feature; NR runs in place on its input:
    // one 4-texture set per view (SR colour/depth/motion/output), no separate NR textures.
    const auto before_nr_only = total_allocations();
    require(command(attachment, "1\\n22\\nset\\nEnabled=false\\nNrEnabled=true\\nNrFoveated=false\\nPeripheralDlaa=false\\nNrProcessingOrder=1"), "Enable independent NR-only transport");
    frames();
    const auto nr_only_allocations = total_allocations() - before_nr_only;
    printf("NR-only (before) switch allocated %u transport textures for one view\\n", nr_only_allocations);
    require(nr_only_allocations == 4, "NR-only (before) allocates exactly one 4-texture set per view (NR in place)");
    require(contains(snapshot(get), "\\"nr\\":\\"Active\\""), "NR before upscaling active in place on the SR input");
    frames();
    require(total_allocations() == before_nr_only + nr_only_allocations, "Steady NR-only frames allocate no transport textures");
    // After NR over the whole view: the game's DX11 evaluate runs natively, no private SR feature is created.
    const auto canonical_before = log_count("D3D12 canonical create");
    const auto evaluates_before = proc<unsigned(*)()>(ngx, "CheekyFakeEvaluates")();
    const auto native_allocations_before = total_allocations();
    require(command(attachment, "1\\n31\\nset\\nNrProcessingOrder=0"), "Switch NR-only to after upscaling");
    frames();
    frames();
    const auto native_evaluates = proc<unsigned(*)()>(ngx, "CheekyFakeEvaluates")() - evaluates_before;
    printf("NR-only (after) native DX11 evaluates=%u canonical creates=%u new transport textures=%u\\n", native_evaluates,
        log_count("D3D12 canonical create") - canonical_before, total_allocations() - native_allocations_before);
    require(log_count("game DX11 DLSS evaluated natively") > 0, "NR-only after upscaling evaluates the game's DX11 DLSS");
    require(native_evaluates >= 12, "The fake game DX11 evaluate runs every NR-only frame");
    require(log_count("D3D12 canonical create") == canonical_before, "NR-only after upscaling creates no private D3D12 SR feature");
    require(total_allocations() - native_allocations_before <= 3, "NR-only after upscaling allocates only NR textures");
    require(contains(snapshot(get), "\\"nr\\":\\"Active\\""), "NR active on the native DX11 SR output");''')

# NR-only After-upscaling mode (Enabled=0, NrEnabled=1, NrProcessingOrder=0 "after", full-view NR, no peripheral DLAA):
# the game's own DX11 DLSS evaluates its feature as usual and the transport only runs DLSS-NR on D3D12. No private
# D3D12 SR feature ("D3D12 canonical create"), no SR input/output textures, no SR input copies and no composite.
replace('src/d3d11_d3d12_transport.hpp', '''// Returns true only when the D3D12 transport owned the frame.''', '''// The game's own DX11 evaluation of the current frame (NR-only after-upscaling
// mode runs it instead of a private D3D12 SR feature).
struct D3D11NativeEvaluate {
    NgxResult (*invoke)(void* state) noexcept{};
    void* state{};
};
template<class F>
[[nodiscard]] D3D11NativeEvaluate make_d3d11_native_evaluate(F& evaluate) noexcept {
    return {[](void* state) noexcept -> NgxResult { return (*static_cast<F*>(state))(); }, &evaluate};
}

// Returns true only when the D3D12 transport owned the frame.''')
replace('src/d3d11_d3d12_transport.hpp', '''    const D3D11TransportNgx& ngx,
    NgxResult& result
) noexcept;''', '''    const D3D11TransportNgx& ngx,
    NgxResult& result,
    const D3D11NativeEvaluate* native = nullptr
) noexcept;''')
replace('src/hooks.cpp', '''        if (evaluate_d3d11_via_d3d12(
                context, handle, parameters, settings,
                current_transport_ngx(runtime), transport_result)) {''', '''        // NR-only after upscaling: the transport runs the game's own DX11 DLSS
        // on its handle and adds only DLSS-NR on D3D12.
        auto native_sr = [&]() noexcept { return original(context, handle, parameters, callback); };
        const auto native = make_d3d11_native_evaluate(native_sr);
        if (evaluate_d3d11_via_d3d12(
                context, handle, parameters, settings,
                current_transport_ngx(runtime), transport_result, &native)) {''', count=2)
replace(transport, '''    const D3D11TransportNgx& ngx,
    NgxResult& result
) noexcept {
    // The core can forward''', '''    const D3D11TransportNgx& ngx,
    NgxResult& result,
    const D3D11NativeEvaluate* const native
) noexcept {
    // The core can forward''')
replace(transport, '''    return slot.nr_before == nr_before && slot.color.resource12 != nullptr &&''',
    '''    return slot.nr_before == nr_before && (slot.native_sr || slot.color.resource12 != nullptr) &&''')
replace(transport, '''    if (!create_shared_texture(device, "color",''', '''    if (textures.native_sr) {
        release_shared_texture(textures.output);
        release_shared_texture(textures.motion_vectors);
        release_shared_texture(textures.depth);
        release_shared_texture(textures.color);
    }
    if ((!textures.native_sr && (!create_shared_texture(device, "color",''')
replace(transport, '''            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, textures.output) ||''',
    '''            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, textures.output))) ||''')
replace(transport, '''    const auto nr_processing_width = nr_before ? render_width : out_width;''', '''    // NR-only after upscaling needs no private SR feature: the game's own DX11
    // evaluation produces the upscaled output that NR consumes. That holds for the
    // whole view and for an independent NR region (NrFoveated without
    // NrUseSrFoveation, e.g. the centre of a Quad Views focus view): the NR stage
    // below copies only that region and writes back its feathered result.
    const bool native_sr = native != nullptr && native->invoke != nullptr && !settings.enabled &&
        settings.nr_enabled && (!settings.nr_foveated || !settings.nr_use_sr_foveation) &&
        !settings.peripheral_dlaa_enabled &&
        settings.nr_processing_order != NrProcessingOrder::before_upscaling;
    const auto nr_processing_width = nr_before ? render_width : out_width;''')
replace(transport, '''    D3D11_BOX color_box{''', '''    if (!native_sr) { // The game's own DLSS reads its inputs directly.
    D3D11_BOX color_box{''')
replace(transport, '''        0U, 0U, 0U, motion, 0U, &mv_box);
''', '''        0U, 0U, 0U, motion, 0U, &mv_box);
    }
''')
replace(transport, '''
    const auto ready_value = device->next_fence_value++;''', '''
    const bool measure_dlss = !native_sr && slot.dlss_timing_heap != nullptr &&
        slot.dlss_timing_readback != nullptr &&
        device->timestamp_frequency != 0U &&
        diagnostic_should_sample_gpu_time(
            DiagnosticGpuTiming::foveated_dlss
        );
    ID3D12CommandList* lists[]{device->command_list12};
    struct InputHistoryCompletion {
        DlssViewId view;
        NrProcessingOrder order;
        std::uint32_t width, height;
        bool complete{};
        ~InputHistoryCompletion() {
            if (!complete) static_cast<void>(dlss_nr_input_history_reset(view, order, false, width, height));
        }
    } input_completion{contract.view_id, settings.nr_processing_order, render_width, render_height};
    if (native_sr) {
        contract.reset = dlss_nr_input_history_reset(contract.view_id, settings.nr_processing_order,
            false, render_width, render_height) || contract.reset;
        result = native->invoke(native->state);
        if (!ngx_succeeded(result)) {
            // The game's own evaluation ran and failed: report it, never run it twice.
            release(context4);
            diagnostic_note_d3d11_transport_status(D3D11TransportStatus::ngx_evaluation_failed);
            return true;
        }
        static std::atomic<std::uint64_t> native_frames{};
        const auto native_count = ++native_frames;
        if (native_count <= 4U || (native_count & (native_count - 1U)) == 0U)
            trace_event("DX11 transport NR-only: game DX11 DLSS evaluated natively; DLSS-NR only on D3D12 view=%llu frames=%llu",
                static_cast<unsigned long long>(contract.view_id), static_cast<unsigned long long>(native_count));
    } else {
    const auto ready_value = device->next_fence_value++;''')
replace(transport, '''    const bool measure_dlss = slot.dlss_timing_heap != nullptr &&
        slot.dlss_timing_readback != nullptr &&
        device->timestamp_frequency != 0U &&
        diagnostic_should_sample_gpu_time(
            DiagnosticGpuTiming::foveated_dlss
        );
    if (measure_dlss) {''', '''    // measure_dlss is decided before the native/private SR split.
    if (measure_dlss) {''')
replace(transport, '''    struct InputHistoryCompletion {
        DlssViewId view;
        NrProcessingOrder order;
        std::uint32_t width, height;
        bool complete{};
        ~InputHistoryCompletion() {
            if (!complete) static_cast<void>(dlss_nr_input_history_reset(view, order, false, width, height));
        }
    } input_completion{contract.view_id, settings.nr_processing_order, render_width, render_height};
    contract.reset = dlss_nr_input_history_reset(contract.view_id, settings.nr_processing_order,
        nr_before_succeeded,''', '''    // input_completion is declared before the native/private SR split.
    contract.reset = dlss_nr_input_history_reset(contract.view_id, settings.nr_processing_order,
        nr_before_succeeded,''')
replace(transport, '''    ID3D12CommandList* lists[]{device->command_list12};
    device->queue12->ExecuteCommandLists(1U, lists);''', '''    // lists is declared before the native/private SR split.
    device->queue12->ExecuteCommandLists(1U, lists);''')
replace(transport, '''        return reject_transport(D3D11TransportStatus::compositing_failed);
    }

    bool nr_succeeded{};''', '''        return reject_transport(D3D11TransportStatus::compositing_failed);
    }
    } // private D3D12 SR (skipped when native_sr)

    bool nr_succeeded{};''')

# Depth conversion views: the game's depth SRV and each shared texture's UAV were created and destroyed on every
# conversion (SR + NR, every view, every frame). Cache them; the cached SRV keeps its source alive, so a pointer can
# never be reused for a different resource while cached. The cache is device-owned and returns AddRef'ed views, so the
# conversion's existing release calls stay balanced.
replace(transport, '''struct SharedTexture {
    ID3D12Resource* resource12{};
    ID3D11Texture2D* texture11{};''', '''struct SharedTexture {
    ID3D12Resource* resource12{};
    ID3D11Texture2D* texture11{};
    ID3D11UnorderedAccessView* uav11{}; // Cached R32_FLOAT UAV for depth conversion.''')
replace(transport, '''void release_shared_texture(SharedTexture& texture) noexcept {
    release(texture.texture11);''', '''void release_shared_texture(SharedTexture& texture) noexcept {
    release(texture.uav11);
    release(texture.texture11);''')
replace(transport, '''    HANDLE slot_ready_event{};
    std::uint64_t slot_waits{};''', '''    HANDLE slot_ready_event{};
    std::uint64_t slot_waits{};
    struct DepthSourceView { ID3D11Resource* source{}; DXGI_FORMAT format{}; ID3D11ShaderResourceView* srv{}; };
    std::array<DepthSourceView, 4> depth_source_views{};
    std::uint32_t next_depth_source_view{};''')
replace(transport, '''    release(device.depth_constants);''', '''    for (auto& cached : device.depth_source_views) { release(cached.srv); cached = {}; }
    release(device.depth_constants);''')
replace(transport, '''[[nodiscard]] bool convert_depth_crop(''', '''[[nodiscard]] HRESULT cached_depth_srv(TransportDevice& device, ID3D11Resource* const depth,
    const D3D11_SHADER_RESOURCE_VIEW_DESC& desc, ID3D11ShaderResourceView*& srv) noexcept {
    for (auto& cached : device.depth_source_views) {
        if (cached.srv && cached.source == depth && cached.format == desc.Format) {
            srv = cached.srv; srv->AddRef(); return S_OK;
        }
    }
    const auto result = device.device11->CreateShaderResourceView(depth, &desc, &srv);
    if (FAILED(result)) return result;
    auto& slot = device.depth_source_views[device.next_depth_source_view++ % device.depth_source_views.size()];
    release(slot.srv);
    slot = {depth, desc.Format, srv};
    srv->AddRef();
    return result;
}

[[nodiscard]] HRESULT cached_shared_uav(TransportDevice& device, SharedTexture& texture,
    const D3D11_UNORDERED_ACCESS_VIEW_DESC& desc, ID3D11UnorderedAccessView*& uav) noexcept {
    if (!texture.uav11) {
        const auto result = device.device11->CreateUnorderedAccessView(texture.texture11, &desc, &texture.uav11);
        if (FAILED(result)) return result;
    }
    uav = texture.uav11; uav->AddRef();
    return S_OK;
}

[[nodiscard]] bool convert_depth_crop(''')
replace(transport, '''    const auto srv_result=device.device11->CreateShaderResourceView(depth, &srv_desc, &srv);''',
    '''    const auto srv_result=cached_depth_srv(device, depth, srv_desc, srv);''')
replace(transport, '''    const auto uav_result=device.device11->CreateUnorderedAccessView(destination.texture11, &uav_desc, &uav);''',
    '''    const auto uav_result=cached_shared_uav(device, destination, uav_desc, uav);''')

# DLSS-NR codec cache: entries (region*8 + working*28 bytes each) were kept until the six-entry cap even after a resize
# or order change made them unreachable. Release entries idle for 120 NR calls of the view once their recordings
# completed. With one transport texture set per view the steady state is one codec entry per view.
replace('src/dlss_nr.cpp', '''    const std::uint32_t working_height,
    const bool border_only = false
) noexcept {
    for (auto& gpu : view.gpu_resources) {''', '''    const std::uint32_t working_height,
    const bool border_only = false
) noexcept {
    for (auto it = view.gpu_resources.begin(); it != view.gpu_resources.end();) {
        if (it->last_use + 120U < view.gpu_use_sequence) {
            it->uses.collect();
            if (it->uses.empty()) {
                release_gpu(*it);
                it = view.gpu_resources.erase(it);
                continue;
            }
        }
        ++it;
    }
    for (auto& gpu : view.gpu_resources) {''')

# DLSS 5 area (DCS VR Control): an independent central NR region (NrFoveated without NrUseSrFoveation) keeps the
# native DX11 SR path; only that region is copied to D3D12, processed and written back with its feathered edge.
replace('tests/runtime_host_tests.cpp', """    require(contains(snapshot(get), "\\"nr\\":\\"Active\\""), "NR active on the native DX11 SR output");
    context->Flush();""", """    require(contains(snapshot(get), "\\"nr\\":\\"Active\\""), "NR active on the native DX11 SR output");
    {
        const auto region_evaluates_before = proc<unsigned(*)()>(ngx, "CheekyFakeEvaluates")();
        require(command(attachment, "1\\n32\\nset\\nNrFoveated=true\\nNrUseSrFoveation=false\\nNrWidth=0.7\\nNrHeight=0.7"), "Select a central NR region");
        frames();
        frames();
        const auto text = snapshot(get);
        const auto details = text.substr(text.find("\\"nr_details\\":"));
        const auto region_evaluates = proc<unsigned(*)()>(ngx, "CheekyFakeEvaluates")() - region_evaluates_before;
        printf("NR-only (after) central region %gx%g of %gx%g native DX11 evaluates=%u\\n", field(details, "region_width"),
            field(details, "region_height"), field(details, "output_width"), field(details, "output_height"), region_evaluates);
        require(region_evaluates >= 12, "A central NR region keeps the game's DX11 evaluate on every frame");
        require(log_count("D3D12 canonical create") == canonical_before, "A central NR region creates no private D3D12 SR feature");
        require(contains(text, "\\"nr\\":\\"Active\\""), "NR active on the central region of the native DX11 SR output");
        require(field(details, "region_width") < field(details, "output_width") &&
            field(details, "region_height") < field(details, "output_height"), "NR covers only the central region");
        require(command(attachment, "1\\n33\\nset\\nNrFoveated=false"), "Restore whole-view NR");
        frames();
    }
    context->Flush();""")

# Feature ledger (DCS VR Control): every game-visible DLSS create/release is logged with process VRAM before/after,
# the number of live game features and each feature's evaluation count, so a log shows whether a recreated set of
# features replaced the old one (old handles released) or leaked it (never evaluated, never released).
hooks = 'src/hooks.cpp'
shutil.copyfile(root / 'patches/cheeky/dcs_feature_ledger.inc', source / 'src/dcs_feature_ledger.inc')
shutil.copyfile(root / 'patches/cheeky/dcs_deferred_feature.inc', source / 'src/dcs_deferred_feature.inc')
replace(hooks, '#include <MinHook.h>\n', '#include <MinHook.h>\n#include <dxgi1_4.h>\n')
replace(hooks, '// Bound creation diagnostics per route and feature: first eight, then powers of two.',
    '#include "dcs_feature_ledger.inc"\n\n// Bound creation diagnostics per route and feature: first eight, then powers of two.')
replace(hooks, '''    const auto result = original(context, feature, parameters, handle);
    if (report) trace_event("FEATURE_CREATE end''', '''    const auto dcs_vram_before = dcs_vram_sample(context);
    const auto result = original(context, feature, parameters, handle);
    // D3D11 routes are the game's features (D3D12 creates include the private transport features).
    dcs_trace_feature_create(route, feature, parameters, result, ngx_succeeded(result) && handle ? *handle : nullptr,
        dcs_vram_before, dcs_vram_sample(context), GetTickCount64() - creation_started,
        route < 2U && !dcs_materializing_feature);
    if (report) trace_event("FEATURE_CREATE end''')
replace(hooks, '''    if (depth.outer && !is_d3d11_private_handle(handle))
        log_ngx_exposure<ID3D11Resource>(11, handle, parameters);
    const auto result = invoke();''', '''    bool dcs_first_evaluation{};
    DcsVram dcs_first_before{};
    if (depth.outer && !is_d3d11_private_handle(handle)) {
        log_ngx_exposure<ID3D11Resource>(11, handle, parameters);
        // NGX allocates a feature's working set on its first evaluation, not at creation.
        dcs_first_evaluation = dcs_ledger_evaluated(handle);
        if (dcs_first_evaluation) {
            dcs_release_superseded_views(handle); // the finished mission's private features, before this view makes its own
            dcs_first_before = dcs_vram_sample(context);
        }
    }
    const auto result = invoke();
    if (dcs_first_evaluation) {
        const auto dcs_first_after = dcs_vram_sample(context);
        trace_event("FEATURE_VRAM first-evaluation handle=%p result=0x%08X vram_before_mb=%.1f vram_after_mb=%.1f "
            "delta_mb=%+.1f (whichever path evaluated it: the game's own feature or the transport)", handle,
            unsigned(result), dcs_mb(dcs_first_before.usage), dcs_mb(dcs_first_after.usage),
            dcs_delta_mb(dcs_first_before, dcs_first_after));
    }''')
replace(hooks, 'NgxResult runtime_release_d3d11(const D3D11RuntimeCallbacks& runtime, NgxHandle* const handle) {',
    '#include "dcs_deferred_feature.inc"\n\nNgxResult runtime_release_d3d11(const D3D11RuntimeCallbacks& runtime, NgxHandle* const handle) {')
replace(hooks, '''    forget_gaze_view(view_id);
    return original == nullptr ? 0xBAD00007U : original(handle);
}

template<std::size_t Slot> struct D3D11RuntimeHooks {''', '''    forget_gaze_view(view_id);
    return dcs_traced_feature_release(0U, handle, [&]() -> NgxResult {
        return original == nullptr ? 0xBAD00007U : original(handle);
    });
}

template<std::size_t Slot> struct D3D11RuntimeHooks {''')
replace(hooks, '''    forget_gaze_view(view_id);
    return original == nullptr ? 0xBAD00007U : original(handle);
}

NgxResult runtime_create_d3d12(''', '''    forget_gaze_view(view_id);
    return dcs_traced_feature_release(1U, handle, [&]() -> NgxResult {
        return original == nullptr ? 0xBAD00007U : original(handle);
    });
}

NgxResult runtime_create_d3d12(''')
# Deferred DX11 game feature for Quad Views focus views (see dcs_deferred_feature.inc).
replace(hooks, '''NgxResult hook_core_release_d3d11(NgxHandle* const handle) {
    const auto original = real_core_release_d3d11.load(std::memory_order_acquire);''', '''NgxResult hook_core_release_d3d11(NgxHandle* const handle) {
    if (NgxResult deferred{}; dcs_release_deferred_d3d11(handle, deferred)) return deferred;
    const auto original = real_core_release_d3d11.load(std::memory_order_acquire);''')
replace(hooks, '''    const auto original = real_core_create_d3d11.load(std::memory_order_acquire);
    if (original == nullptr) return 0xBAD00007U;
    diagnostic_note_create(DiagnosticApi::d3d11);
''', '''    const auto original = real_core_create_d3d11.load(std::memory_order_acquire);
    if (original == nullptr) return 0xBAD00007U;
    diagnostic_note_create(DiagnosticApi::d3d11);
    if (NgxResult deferred{}; dcs_try_defer_d3d11_create(context, feature, parameters, handle, deferred)) return deferred;
''')
# The nested snippet create of a materialized feature belongs to the opaque handle DCS holds.
replace(hooks, '''    const auto result = traced_feature_create(original, context, feature, parameters, handle, 0);
    if (ngx_succeeded(result) && handle != nullptr && *handle != nullptr &&
        feature == 1U) {''', '''    const auto result = traced_feature_create(original, context, feature, parameters, handle, 0);
    if (ngx_succeeded(result) && handle != nullptr && *handle != nullptr &&
        feature == 1U && !dcs_materializing_feature) {''')
replace(hooks, '''        installed |= install_direct_hook(
            core_runtime,
            "NVSDK_NGX_D3D11_ReleaseFeature",
            reinterpret_cast<void*>(&hook_core_release_d3d11),
            real_core_release_d3d11,
            DiagnosticApi::d3d11
        );
''', '''        installed |= install_direct_hook(
            core_runtime,
            "NVSDK_NGX_D3D11_ReleaseFeature",
            reinterpret_cast<void*>(&hook_core_release_d3d11),
            real_core_release_d3d11,
            DiagnosticApi::d3d11
        );
        // DCS VR Control: opaque deferred handles must never reach the core.
        if (dcs_quad_focus_env()) {
            installed |= install_direct_hook(core_runtime, "NVSDK_NGX_D3D11_EvaluateFeature",
                reinterpret_cast<void*>(&hook_core_evaluate_d3d11), real_core_evaluate_d3d11, DiagnosticApi::d3d11);
            installed |= install_direct_hook(core_runtime, "NVSDK_NGX_D3D11_EvaluateFeature_C",
                reinterpret_cast<void*>(&hook_core_evaluate_d3d11_c), real_core_evaluate_d3d11_c, DiagnosticApi::d3d11);
            installed |= install_direct_hook(core_runtime, "NVSDK_NGX_D3D11_Shutdown",
                reinterpret_cast<void*>(&hook_core_shutdown_d3d11), real_core_shutdown_d3d11, DiagnosticApi::d3d11);
            installed |= install_direct_hook(core_runtime, "NVSDK_NGX_D3D11_Shutdown1",
                reinterpret_cast<void*>(&hook_core_shutdown_d3d11_1), real_core_shutdown_d3d11_1, DiagnosticApi::d3d11);
        }
''')
replace(hooks, '''        CHEEKY_REPLACE("NVSDK_NGX_D3D11_ReleaseFeature", real_core_release_d3d11, hook_core_release_d3d11, DiagnosticApi::d3d11)
''', '''        CHEEKY_REPLACE("NVSDK_NGX_D3D11_ReleaseFeature", real_core_release_d3d11, hook_core_release_d3d11, DiagnosticApi::d3d11)
        if (dcs_quad_focus_env()) {
            CHEEKY_REPLACE("NVSDK_NGX_D3D11_EvaluateFeature", real_core_evaluate_d3d11, hook_core_evaluate_d3d11, DiagnosticApi::d3d11)
            CHEEKY_REPLACE("NVSDK_NGX_D3D11_EvaluateFeature_C", real_core_evaluate_d3d11_c, hook_core_evaluate_d3d11_c, DiagnosticApi::d3d11)
            CHEEKY_REPLACE("NVSDK_NGX_D3D11_Shutdown", real_core_shutdown_d3d11, hook_core_shutdown_d3d11, DiagnosticApi::d3d11)
            CHEEKY_REPLACE("NVSDK_NGX_D3D11_Shutdown1", real_core_shutdown_d3d11_1, hook_core_shutdown_d3d11_1, DiagnosticApi::d3d11)
        }
''')
replace('src/gaze_foveation.hpp', 'bool dcs_quad_focus_processing_allowed(DlssViewId', 'int dcs_quad_focus_create_extent(unsigned width, unsigned height) noexcept;\nbool dcs_quad_focus_processing_allowed(DlssViewId')

# NR before upscaling in place (DCS VR Control): when the SR input already covers the whole render view (no SR crop,
# supersampling 1, no peripheral DLAA) and its depth/motion copies are exactly NR's guide regions, NR reads the SR
# input textures and writes its result straight into the SR colour input. The separate NR colour/depth/motion
# textures, their three copies and the copy-back disappear; every byte DLSS-NR and SR read is unchanged.
# (The texture-set field and the initialize_slot parameter/argument live in the one-texture-set block above.)
replace(transport, '''    const DXGI_FORMAT output_format,
    const bool nr_before
) noexcept {
    return slot.nr_before == nr_before &&''', '''    const DXGI_FORMAT output_format,
    const bool nr_before,
    const bool nr_in_place
) noexcept {
    return slot.nr_before == nr_before &&''')
replace(transport, '''        (!nr_enabled || (
            slot.nr_color.resource12 != nullptr &&''', '''        slot.nr_in_place == nr_in_place &&
        (!nr_enabled || nr_in_place || (
            slot.nr_color.resource12 != nullptr &&''')
replace(transport, '''    if (!nr_enabled) {
        release_shared_texture(textures.nr_color);''', '''    if (!nr_enabled || nr_in_place) {
        release_shared_texture(textures.nr_color);''')
replace(transport, '''    if ((!textures.native_sr && (!create_shared_texture(device, "color",
            crop.input_width, crop.input_height, color_format,
            D3D12_RESOURCE_FLAG_NONE, textures.color) ||''', '''    if ((!textures.native_sr && (!create_shared_texture(device, "color",
            crop.input_width, crop.input_height, color_format,
            nr_in_place ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE, textures.color) ||''')
replace(transport, '''        (nr_enabled && (
            !create_shared_texture(device, "NR composited color",''', '''        (nr_enabled && !nr_in_place && (
            !create_shared_texture(device, "NR composited color",''')
replace(transport, '    textures.nr_before = nr_before;\n', '    textures.nr_before = nr_before;\n    textures.nr_in_place = nr_in_place;\n')
replace(transport, '''    const auto nr_mv_capacity_y = settings.nr_enabled
        ? scaled_capacity(nr_geometry.height, nr_motion_height, nr_processing_height) : 0U;
''', '''    const auto nr_mv_capacity_y = settings.nr_enabled
        ? scaled_capacity(nr_geometry.height, nr_motion_height, nr_processing_height) : 0U;
    // DCS VR Control: NR before upscaling in place on the SR input. Only when the
    // SR input copies are byte-for-byte NR's inputs: the whole render colour,
    // the same depth region and the same motion region (same texture extents).
    const bool nr_in_place = nr_before && !native_sr && !settings.peripheral_dlaa_enabled &&
        reconstruction.input_width == crop.input_width && reconstruction.input_height == crop.input_height &&
        crop.input_base_x == 0U && crop.input_base_y == 0U &&
        crop.input_width == render_width && crop.input_height == render_height &&
        nr_depth_x.base == 0U && nr_depth_y.base == 0U &&
        nr_depth_x.extent == render_width && nr_depth_y.extent == render_height &&
        mv_crop_x == nr_mv_region_x.base && mv_crop_y == nr_mv_region_y.base &&
        mv_width == nr_mv_region_x.extent && mv_height == nr_mv_region_y.extent &&
        mv_width == nr_motion_width && mv_height == nr_motion_height;
''')
replace(transport, '''            color_desc.Format, motion_desc.Format, output_desc.Format, nr_before
        );''', '''            color_desc.Format, motion_desc.Format, output_desc.Format, nr_before, nr_in_place
        );''')
replace(transport, '''    if (settings.nr_enabled) {
        if (!convert_depth_crop(
                *device, context, depth, depth_desc.Format,
                depth_x + nr_depth_x.base,''', '''    if (settings.nr_enabled && !nr_in_place) { // In place: NR reads the SR depth/motion copies above.
        if (!convert_depth_crop(
                *device, context, depth, depth_desc.Format,
                depth_x + nr_depth_x.base,''')
replace(transport, '''    if (nr_before) {
        const D3D11_BOX nr_box{color_x, color_y, 0U,''', '''    if (nr_before && !nr_in_place) {
        const D3D11_BOX nr_box{color_x, color_y, 0U,''')
replace(transport, '''        slot.dlss_nr_timing_foveated = settings.nr_foveated;
        transition(device->command_list12, textures.nr_color.resource12,
            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        transition(device->command_list12, textures.nr_depth.resource12,
            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(device->command_list12, textures.nr_motion_vectors.resource12,
            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        DlssNrFrame nr_frame{contract.view_id, DlssNrRoute::d3d11_transport,
            device->command_list12, textures.nr_color.resource12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            textures.nr_depth.resource12, textures.nr_motion_vectors.resource12,''', '''        slot.dlss_nr_timing_foveated = settings.nr_foveated;
        // In place, the SR inputs are already readable (NON_PIXEL_SHADER_RESOURCE).
        auto& nr_color_input = nr_in_place ? textures.color : textures.nr_color;
        auto& nr_depth_input = nr_in_place ? textures.depth : textures.nr_depth;
        auto& nr_motion_input = nr_in_place ? textures.motion_vectors : textures.nr_motion_vectors;
        transition(device->command_list12, nr_color_input.resource12,
            nr_in_place ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (!nr_in_place) {
        transition(device->command_list12, textures.nr_depth.resource12,
            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(device->command_list12, textures.nr_motion_vectors.resource12,
            D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        DlssNrFrame nr_frame{contract.view_id, DlssNrRoute::d3d11_transport,
            device->command_list12, nr_color_input.resource12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            nr_depth_input.resource12, nr_motion_input.resource12,''')
replace(transport, '''        nr_before_succeeded = evaluate_dlss_nr(nr_frame, processing_settings);
        transition(device->command_list12, textures.nr_depth.resource12,''', '''        nr_before_succeeded = evaluate_dlss_nr(nr_frame, processing_settings);
        if (nr_in_place) {
            // NR wrote its result into the SR colour input; on failure it is untouched.
            transition(device->command_list12, textures.color.resource12,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        } else {
        transition(device->command_list12, textures.nr_depth.resource12,''')
replace(transport, '''        transition(device->command_list12, textures.nr_color.resource12,
            D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    if (nr_before && measure_dlss) {''', '''        transition(device->command_list12, textures.nr_color.resource12,
            D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        } // separate NR textures
    }
    if (nr_before && measure_dlss) {''')
replace(transport, '''    if (nr_before) transition(device->command_list12, textures.nr_color.resource12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);''', '''    if (nr_before && !nr_in_place) transition(device->command_list12, textures.nr_color.resource12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);''')
replace(transport, '''    ID3D11Resource* composite_base = nr_before_succeeded ? textures.nr_color.texture11 : color;''',
    '''    ID3D11Resource* composite_base = nr_before_succeeded
        ? (nr_in_place ? textures.color.texture11 : textures.nr_color.texture11) : color;''')

# Deferred DX11 feature regression test on the generic DX11 host (fixture core forwarding to the snippet).
shutil.copyfile(root / 'patches/cheeky/dcs_deferred_tests.inc', source / 'tests/dcs_deferred_tests.inc')
replace('tests/runtime_host_tests.cpp', '''int main(int argc, char** argv) {
    try {
        bool ota_transport{}, ota_only{};''', '''bool dcs_deferred_mode{};
int dcs_deferred_scenario{};
#include "dcs_deferred_tests.inc"

int main(int argc, char** argv) {
    try {
        bool ota_transport{}, ota_only{};''')
replace('tests/runtime_host_tests.cpp', '''            else if (arg == "--transport-forwarded") { transport = true; dx11 = true; forwarded_transport = true; }
''', '''            else if (arg == "--transport-forwarded") { transport = true; dx11 = true; forwarded_transport = true; }
            else if (arg == "--transport-dcs-deferred") { transport = dx11 = dcs_deferred_mode = true; }
            else if (arg == "--transport-dcs-deferred-unproven") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 1; }
            else if (arg == "--transport-dcs-deferred-nr-off") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 2; }
''')
replace('tests/runtime_host_tests.cpp', '''                proc<void(*)(HMODULE, bool)>(GetModuleHandleW(L"_nvngx.dll"),
                    "CheekyFakeForwardTo")(fake_ngx, false);
            }
''', '''                proc<void(*)(HMODULE, bool)>(GetModuleHandleW(L"_nvngx.dll"),
                    "CheekyFakeForwardTo")(fake_ngx, false);
            }
            if (dcs_deferred_mode) {
                // DCS: the game calls the core, which dispatches DX11 features into the SR snippet.
                SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", L"1");
                proc<void(*)(HMODULE)>(GetModuleHandleW(L"_nvngx.dll"), "CheekyFakeForwardDX11To")(fake_ngx);
            }
''')
replace('tests/runtime_host_tests.cpp', '''        if (transport) verify_transport(command, get, attachment,''', '''        if (dcs_deferred_mode) {
            verify_dcs_deferred(command, get, attachment, device11.Get(), context11.Get(), fake_ngx,
                directory / "CheekyFoveatedDLSS-Standalone.log", bin, dcs_deferred_scenario);
            detach(attachment);
            puts(dcs_deferred_scenario == 1 ? "PASS: DCS deferred focus view before the Quad Views proof: private D3D12 SR without NR, NR on the same textures, never DCS's own feature"
                : dcs_deferred_scenario == 2 ? "PASS: DCS deferred focus view with DLSS 5 off in flight: private D3D12 SR without NR, never DCS's own feature"
                : "PASS: DCS deferred DX11 feature: no VRAM until evaluated, bounded bilinear hold without a layout, then materialized once, released once");
            return 0;
        }
        if (transport) verify_transport(command, get, attachment,''')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportInitFailure COMMAND CheekyRuntimeHostTests --transport-init-failure)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportInitFailure COMMAND CheekyRuntimeHostTests --transport-init-failure)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferred COMMAND CheekyRuntimeHostTests --transport-dcs-deferred)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredUnproven COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-unproven)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredNrOff COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-nr-off)
''')

# DCS VR Control: a deferred Quad Views focus view never creates DCS's own DX11 DLSS feature (whose VRAM NGX keeps
# until shutdown) while the private D3D12 SR can produce it: before the Quad Views proof (first frames after a mission
# load) and with DLSS 5 toggled off in flight the transport runs SR without NR on the same feature and textures; with no
# layout at all a bounded bilinear hold (dcs_hold_upscale.hpp). The genuine fallbacks still create it.
shutil.copyfile(root / 'patches/cheeky/dcs_hold_upscale.hpp', source / 'src/dcs_hold_upscale.hpp')
replace(hooks, '#include "settings.hpp"\n', '#include "settings.hpp"\n#include "dcs_hold_upscale.hpp"\n')
replace('src/settings.hpp', """    float nr_motion_scale_y_multiplier{1.0F};
};""", """    float nr_motion_scale_y_multiplier{1.0F};
    // DCS VR Control (transient, never persisted): the D3D11 transport runs SR only and skips the NR pass.
    bool dcs_nr_suppressed{};
};""")
replace(transport, """    } nr_attempt{settings, view_id};
""", """    } nr_attempt{settings, view_id};
    // DCS VR Control: SR only (the caller holds NR off and has reset its history).
    if (settings.dcs_nr_suppressed) nr_attempt.attempted = true;
""")
replace(transport, """    bool nr_before_succeeded{};
    if (nr_before) {
        if (measure_dlss) device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 4U);
        slot.dlss_nr_timing_foveated = settings.nr_foveated;
""", """    bool nr_before_succeeded{};
    if (nr_before && settings.dcs_nr_suppressed) {
        // DCS VR Control: SR only. Same textures and private SR feature as with NR; the NR pass is skipped.
        if (measure_dlss) device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 4U);
        slot.dlss_nr_timing_foveated = settings.nr_foveated;
    } else if (nr_before) {
        if (measure_dlss) device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 4U);
        slot.dlss_nr_timing_foveated = settings.nr_foveated;
""")
replace(transport, '    if (settings.nr_enabled && !nr_before) {\n', '    if (settings.nr_enabled && !nr_before && !settings.dcs_nr_suppressed) {\n')
replace(hooks, """            get_ui(parameters, "OutWidth"), get_ui(parameters, "OutHeight"), dcs_reset_original)) {
        release_d3d11_transport_view(handle);""", """            get_ui(parameters, "OutWidth"), get_ui(parameters, "OutHeight"), dcs_reset_original)) {
        // DCS VR Control: a deferred focus view whose proof is not ready yet never creates DCS's own feature.
        if (NgxResult held{}; dcs_deferred_hold_unproven(runtime, context, handle, parameters, held)) return held;
        release_d3d11_transport_view(handle);""", count=2)
replace(hooks, """    if (!settings.enabled &&
        !(settings.nr_enabled && settings.d3d11_use_d3d12_transport)) {
        diagnostic_note_state(DiagnosticApi::d3d11, DiagnosticState::disabled);""", """    if (!settings.enabled &&
        !(settings.nr_enabled && settings.d3d11_use_d3d12_transport)) {
        // DCS VR Control: DLSS 5 off in flight keeps a deferred focus view on the private D3D12 SR.
        if (NgxResult kept{}; dcs_deferred_keep_transport(runtime, context, handle, parameters, settings, kept)) return kept;
        diagnostic_note_state(DiagnosticApi::d3d11, DiagnosticState::disabled);""", count=2)
# The private SR of a deferred view (with or without NR) always sees DCS's creation-time DLSS parameters.
replace(hooks, """    if (settings.d3d11_use_d3d12_transport) {
        NgxPresetOverrideScope center_preset{
            parameters, settings.center_preset
        };""", """    if (settings.d3d11_use_d3d12_transport) {
        // DCS VR Control: a deferred view's private SR uses DCS's creation-time DLSS parameters.
        DcsDeferredCreateValuesScope dcs_create_values{handle, parameters};
        NgxPresetOverrideScope center_preset{
            parameters, settings.center_preset
        };""", count=2)
# Test fixture named CheekyOpenXRLayer.dll publishing the gate's snapshot and four-view layout.
shutil.copyfile(root / 'patches/cheeky/dcs_fake_layer.cpp', source / 'tests/dcs_fake_layer.cpp')
replace('cmake/Standalone.cmake', """add_dependencies(CheekyRuntimeHostTests CheekyFoveatedDLSSRuntime)
""", """add_dependencies(CheekyRuntimeHostTests CheekyFoveatedDLSSRuntime)
add_library(CheekyFakeDcsLayer MODULE tests/dcs_fake_layer.cpp)
target_include_directories(CheekyFakeDcsLayer PRIVATE src shared)
target_compile_features(CheekyFakeDcsLayer PRIVATE cxx_std_20)
target_compile_definitions(CheekyFakeDcsLayer PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
set_target_properties(CheekyFakeDcsLayer PROPERTIES PREFIX "" OUTPUT_NAME CheekyOpenXRLayer
    ARCHIVE_OUTPUT_NAME CheekyFakeDcsLayer PDB_NAME CheekyFakeDcsLayer
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/test-fixtures/dcs-layer"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/test-fixtures/dcs-layer")
add_dependencies(CheekyRuntimeHostTests CheekyFakeDcsLayer)
""")

# The transport's GPU-time readback polls its queries without flushing DCS's
# immediate context (a result not ready yet is simply read on a later frame),
# as the hooks' own timing already does.
replace(transport, '''    if (context->GetData(slot.timing_disjoint, &disjoint, sizeof(disjoint), 0U) != S_OK ||
        context->GetData(slot.timing_begin, &begin, sizeof(begin), 0U) != S_OK ||
        context->GetData(slot.timing_end, &end, sizeof(end), 0U) != S_OK) {''', '''    constexpr UINT no_flush = D3D11_ASYNC_GETDATA_DONOTFLUSH;
    if (context->GetData(slot.timing_disjoint, &disjoint, sizeof(disjoint), no_flush) != S_OK ||
        context->GetData(slot.timing_begin, &begin, sizeof(begin), no_flush) != S_OK ||
        context->GetData(slot.timing_end, &end, sizeof(end), no_flush) != S_OK) {''')

# One set of transport textures for the device's views. Nothing in them
# outlives a frame (every frame transitions them COMMON -> use -> COMMON), and
# the views run strictly one after the other: D3D11 queues its wait for a
# view's private D3D12 work before any later D3D11 command, the next view's
# input copies included. So the two Quad Views focus views can use the same
# textures; a view adopts another view's texture of the same role, size,
# format and flags (one COM reference each, so either view's release keeps
# the other's alive). An unordered view (an error path that could not queue
# that wait) now makes every view of the device wait on the CPU.
replace(transport, '''    if (texture.resource12 && texture.texture11 && texture.width == width &&
        texture.height == height && texture.format == format && texture.flags == flags) return true;
''', '''    if (texture.resource12 && texture.texture11 && texture.width == width &&
        texture.height == height && texture.format == format && texture.flags == flags) return true;
    // DCS VR Control: another view's texture in the same role (the same member
    // of TransportTextures), size, format and flags, shared with one more
    // reference instead of a new allocation.
    const TransportTextures* own{};
    for (const auto& view : device.views) {
        const auto* begin = reinterpret_cast<const char*>(&view.textures);
        const auto* at = reinterpret_cast<const char*>(&texture);
        if (at >= begin && at < begin + sizeof(TransportTextures)) { own = &view.textures; break; }
    }
    if (own) {
        const auto offset = reinterpret_cast<const char*>(&texture) - reinterpret_cast<const char*>(own);
        for (const auto& view : device.views) {
            if (&view.textures == own) continue;
            const auto& other = *reinterpret_cast<const SharedTexture*>(
                reinterpret_cast<const char*>(&view.textures) + offset);
            if (!other.resource12 || !other.texture11 || other.width != width || other.height != height ||
                other.format != format || other.flags != flags) continue;
            release_shared_texture(texture);
            texture = other;
            texture.resource12->AddRef();
            texture.texture11->AddRef();
            if (texture.uav11) texture.uav11->AddRef();
            trace_event("Transport texture %s %ux%u shared with view=%llu", label, width, height,
                static_cast<unsigned long long>(view.view_id));
            return true;
        }
    }
''')


# DLSS-NR's three intermediate textures (original HDR output, colour proxy,
# neural output) hold nothing past the frame that writes them (the model's
# history lives in the NR feature), and the private D3D12 work of the views is
# serialized as above. Every cache entry of the same sizes on the same device
# therefore uses one set (one COM reference each), instead of one per view.
replace('src/dlss_nr.cpp', '''    if (!gpu.border_only) {
        result = device->CreateCommittedResource(
            &heap,
            D3D12_HEAP_FLAG_NONE,
            &texture,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            nullptr,
            IID_PPV_ARGS(&gpu.original_output)
        );''', '''    // DCS VR Control: adopt another cache entry's intermediates of the same sizes.
    bool dcs_adopted{};
    if (!gpu.border_only) {
        for (auto& other_view : views) {
            for (auto& other : other_view.gpu_resources) {
                if (dcs_adopted || &other == &gpu || other.border_only || !other.original_output ||
                    !other.color_proxy || !other.neural_output || other.width != gpu.width ||
                    other.height != gpu.height || other.working_width != working_width ||
                    other.working_height != working_height) continue;
                ID3D12Device* other_device{};
                if (FAILED(other.original_output->GetDevice(IID_PPV_ARGS(&other_device)))) continue;
                const bool same_device = other_device == device;
                other_device->Release();
                if (!same_device) continue;
                gpu.original_output = other.original_output; gpu.original_output->AddRef();
                gpu.color_proxy = other.color_proxy; gpu.color_proxy->AddRef();
                gpu.neural_output = other.neural_output; gpu.neural_output->AddRef();
                dcs_adopted = true;
                trace_event("DLSS-NR intermediates %ux%u (working %ux%u) shared between views",
                    gpu.width, gpu.height, working_width, working_height);
            }
        }
    }
    if (!gpu.border_only && !dcs_adopted) {
        result = device->CreateCommittedResource(
            &heap,
            D3D12_HEAP_FLAG_NONE,
            &texture,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            nullptr,
            IID_PPV_ARGS(&gpu.original_output)
        );''')

# The final composite's views (the game's colour, our DLSS output, the game's
# output) were created and released on every focus evaluation, six creations a
# frame on DCS's render thread. A view of the same resource with the default
# description is the same view: a small ring keeps them. Each kept view holds
# its resource, so an address cannot be reused while it is cached; an evicted
# view lets its resource go.
replace('src/d3d11_backend.cpp', '''bool composite_d3d11_crop(
    ID3D11DeviceContext* const context,''', '''// DCS VR Control: cached default views for composite_d3d11_crop.
template<class View>
struct DcsCompositeViewRing {
    struct Entry { ID3D11Resource* resource{}; View* view{}; std::uint64_t last_use{}; };
    std::array<Entry, 8> entries{};
    std::size_t next{};
    std::uint64_t uses{};
};
std::mutex dcs_composite_view_mutex;
DcsCompositeViewRing<ID3D11ShaderResourceView> dcs_composite_srvs;
DcsCompositeViewRing<ID3D11UnorderedAccessView> dcs_composite_uavs;

template<class View, class Create>
[[nodiscard]] HRESULT dcs_cached_composite_view(DcsCompositeViewRing<View>& ring, ID3D11Resource* const resource,
    View*& view, Create create) noexcept {
    std::lock_guard lock(dcs_composite_view_mutex);
    const std::uint64_t now = ++ring.uses;
    View* found{};
    for (auto& entry : ring.entries) {
        if (!entry.view) continue;
        if (entry.resource == resource) { entry.last_use = now; found = entry.view; continue; }
        // A view unused for 64 composites (a few frames) lets its resource go:
        // the game recreates its targets between missions.
        if (now - entry.last_use > 64U) { entry.view->Release(); entry = {}; }
    }
    if (found) { view = found; view->AddRef(); return S_OK; }
    const HRESULT result = create(&view);
    if (FAILED(result)) return result;
    auto& slot = ring.entries[ring.next++ % ring.entries.size()];
    if (slot.view) slot.view->Release();
    slot = {resource, view, now};
    view->AddRef();
    return result;
}

void dcs_flush_composite_views() noexcept {
    std::lock_guard lock(dcs_composite_view_mutex);
    for (auto& entry : dcs_composite_srvs.entries) { if (entry.view) entry.view->Release(); entry = {}; }
    for (auto& entry : dcs_composite_uavs.entries) { if (entry.view) entry.view->Release(); entry = {}; }
}

bool composite_d3d11_crop(
    ID3D11DeviceContext* const context,''')
replace('src/backend.hpp', '''    const Settings& settings
) noexcept;

[[nodiscard]] D3D11Evaluation* prepare_d3d11(''', '''    const Settings& settings
) noexcept;
// DCS VR Control: drops the composite's cached views (a new mission's features).
void dcs_flush_composite_views() noexcept;

[[nodiscard]] D3D11Evaluation* prepare_d3d11(''')
replace('src/d3d11_backend.cpp', '''    const bool views_ready = device != nullptr &&
        SUCCEEDED(device->CreateShaderResourceView(game_color, nullptr, &color_srv)) &&
        SUCCEEDED(device->CreateShaderResourceView(packed_dlss_output, nullptr, &dlss_srv)) &&
        SUCCEEDED(device->CreateUnorderedAccessView(game_output, nullptr, &output_uav));''', '''    const bool views_ready = device != nullptr &&
        SUCCEEDED(dcs_cached_composite_view(dcs_composite_srvs, game_color, color_srv,
            [&](ID3D11ShaderResourceView** created) { return device->CreateShaderResourceView(game_color, nullptr, created); })) &&
        SUCCEEDED(dcs_cached_composite_view(dcs_composite_srvs, packed_dlss_output, dlss_srv,
            [&](ID3D11ShaderResourceView** created) { return device->CreateShaderResourceView(packed_dlss_output, nullptr, created); })) &&
        SUCCEEDED(dcs_cached_composite_view(dcs_composite_uavs, game_output, output_uav,
            [&](ID3D11UnorderedAccessView** created) { return device->CreateUnorderedAccessView(game_output, nullptr, created); }));''')

# DLSS-NR's encode and decode sample their textures bilinearly; at working
# scale 1.0 every sample falls on a texel centre, where the weights are
# 1, 0, 0, 0. One load then gives the same bits as four.
# DCS Control (2026-10-18): the test is uniform (the working size equals the
# region), not per pixel: at other scales (0.75 by default) the decode then
# costs what upstream's does (the per-pixel test cost +5 % there).
replace('src/nr_codec_shader.hpp', '''    return lerp(
        lerp(Source0.Load(int3(p00, 0)), Source0.Load(int3(p10, 0)), fraction.x),
        lerp(Source0.Load(int3(p01, 0)), Source0.Load(int3(p11, 0)), fraction.x),
        fraction.y
    );''', '''    float4 result = Source0.Load(int3(p00, 0));
    [branch] if (any(ProxySize != SourceSize)) {
        result = lerp(
            lerp(result, Source0.Load(int3(p10, 0)), fraction.x),
            lerp(Source0.Load(int3(p01, 0)), Source0.Load(int3(p11, 0)), fraction.x),
            fraction.y
        );
    }
    return result;''')
replace('src/nr_codec_shader.hpp', '''    return lerp(
        lerp(Source1.Load(int3(p00, 0)), Source1.Load(int3(p10, 0)), fraction.x),
        lerp(Source1.Load(int3(p01, 0)), Source1.Load(int3(p11, 0)), fraction.x),
        fraction.y
    );''', '''    float4 result = Source1.Load(int3(p00, 0));
    [branch] if (any(ProxySize != RegionSize)) {
        result = lerp(
            lerp(result, Source1.Load(int3(p10, 0)), fraction.x),
            lerp(Source1.Load(int3(p01, 0)), Source1.Load(int3(p11, 0)), fraction.x),
            fraction.y
        );
    }
    return result;''')
replace('src/nr_codec_shader.hpp', '''    return lerp(
        lerp(Source2.Load(int3(p00, 0)), Source2.Load(int3(p10, 0)), fraction.x),
        lerp(Source2.Load(int3(p01, 0)), Source2.Load(int3(p11, 0)), fraction.x),
        fraction.y
    );''', '''    float4 result = Source2.Load(int3(p00, 0));
    [branch] if (any(ProxySize != RegionSize)) {
        result = lerp(
            lerp(result, Source2.Load(int3(p10, 0)), fraction.x),
            lerp(Source2.Load(int3(p01, 0)), Source2.Load(int3(p11, 0)), fraction.x),
            fraction.y
        );
    }
    return result;''')

# VRAM_STAGE lines: what the private D3D12 path costs in video memory, stage by
# stage (device + NGX initialization, the private SR feature, the DLSS-NR
# runtime and feature), to tell which part a saving would come from.
shutil.copyfile(root / 'patches/cheeky/dcs_vram_probe.hpp', source / 'src/dcs_vram_probe.hpp')
replace(transport, '#include "depth_formats.hpp"\n', '#include "dcs_vram_probe.hpp"\n#include "depth_formats.hpp"\n')
replace(transport, '''    TransportDevice created{};
    if (!create_transport_device(device11, ngx, created)) {''', '''    TransportDevice created{};
    const double dcs_vram_before = dcs_process_vram_mb();
    const bool dcs_device_created = create_transport_device(device11, ngx, created);
    const double dcs_vram_after = dcs_process_vram_mb();
    if (dcs_device_created) // Failed attempts retry every 5 s; only the one that succeeds is measured.
        trace_event("VRAM_STAGE private D3D12 device + NGX init vram_before_mb=%.1f vram_after_mb=%.1f delta_mb=%+.1f",
            dcs_vram_before, dcs_vram_after, dcs_vram_after - dcs_vram_before);
    if (!dcs_device_created) {''')
backend12 = 'src/d3d12_backend.cpp'
replace(backend12, '#include "backend.hpp"\n', '#include "backend.hpp"\n#include "dcs_vram_probe.hpp"\n')
replace(backend12, '''            NgxHandle* created{};
            result = callbacks.create_feature(
                command_list,
                contract.feature_id,
                parameters,
                &created
            );''', '''            NgxHandle* created{};
            const double dcs_vram_before = dcs_process_vram_mb();
            result = callbacks.create_feature(
                command_list,
                contract.feature_id,
                parameters,
                &created
            );
            const double dcs_vram_after = dcs_process_vram_mb();
            trace_event("VRAM_STAGE private SR feature create view=%llu output=%ux%u vram_before_mb=%.1f "
                "vram_after_mb=%.1f delta_mb=%+.1f", static_cast<unsigned long long>(contract.view_id),
                crop.output_width, crop.output_height, dcs_vram_before, dcs_vram_after, dcs_vram_after - dcs_vram_before);''')
nr = 'src/dlss_nr.cpp'
replace(nr, '#include "dlss_nr_input.hpp"\n', '#include "dlss_nr_input.hpp"\n#include "dcs_vram_probe.hpp"\n', count=1)
replace(nr, '''    const auto result = initialize(''', '''    const double dcs_vram_before = dcs_process_vram_mb();
    const auto result = initialize(''')
replace(nr, '''    trace_event("DLSS-NR 310.8 feature-18 runtime initialized");''', '''    trace_event("DLSS-NR 310.8 feature-18 runtime initialized");
    const double dcs_vram_after = dcs_process_vram_mb();
    trace_event("VRAM_STAGE DLSS-NR runtime init vram_before_mb=%.1f vram_after_mb=%.1f delta_mb=%+.1f",
        dcs_vram_before, dcs_vram_after, dcs_vram_after - dcs_vram_before);''')
replace(nr, '''    constexpr std::uint32_t neural_feature_id = 18U;
    result = runtime.create_feature(''', '''    constexpr std::uint32_t neural_feature_id = 18U;
    const double dcs_vram_before_feature = dcs_process_vram_mb();
    result = runtime.create_feature(''')
replace(nr, '''    view.settings_signature = 0U;
    trace_event(
        "DLSS-NR feature 18 created view=%llu''', '''    view.settings_signature = 0U;
    const double dcs_vram_after_feature = dcs_process_vram_mb();
    trace_event("VRAM_STAGE DLSS-NR feature create view=%llu input=%ux%u vram_before_mb=%.1f vram_after_mb=%.1f delta_mb=%+.1f",
        static_cast<unsigned long long>(frame.view_id), working_width, working_height, dcs_vram_before_feature,
        dcs_vram_after_feature, dcs_vram_after_feature - dcs_vram_before_feature);
    trace_event(
        "DLSS-NR feature 18 created view=%llu''')

# DCS Control (2026-10-18): the DLSS 5 focus round.
# 1. The DLSS 5 edge fade (NrTransitionWidth) may span 0.45 of the NR area, so it can match the bundled Quad Views
#    focus fade band (radius 0.6 to 1.0). The SR TransitionWidth keeps upstream's 0.30. The fade lies inside the NR
#    region (decode weight 1 - smoothstep(1 - width / min(NrWidth, NrHeight), 1, distance)), so a wider fade moves
#    its start inward and never grows the region, its textures or the NR cost.
replace('src/settings.cpp', '''    store_float(
        nr_transition_bits,
        std::clamp(settings.nr_transition_width, 0.0F, 0.30F)
    );''', '''    // DCS Control: the DLSS 5 edge fade may be as wide as the Quad Views focus fade (0.45); SR keeps 0.30.
    store_float(
        nr_transition_bits,
        std::clamp(settings.nr_transition_width, 0.0F, 0.45F)
    );''')
replace('standalone/overlay_ui.cpp', 'slider("NR transition width", s.nr_transition_width, 0.0F, .3F, "%.3f");',
    'slider("NR transition width", s.nr_transition_width, 0.0F, .45F, "%.3f"); // DCS Control: settings.cpp cap')
replace('src/addon.cpp', '''                "NR transition width", &settings.nr_transition_width,
                0.0F, 0.30F, "%.3f", ImGuiSliderFlags_AlwaysClamp''', '''                "NR transition width", &settings.nr_transition_width, // DCS Control: settings.cpp cap
                0.0F, 0.45F, "%.3f", ImGuiSliderFlags_AlwaysClamp''')
replace('uevr/scripts/cheeky_foveated_dlss.lua', 'slider("NR transition", "NrTransitionWidth", 0, 0.3)',
    'slider("NR transition", "NrTransitionWidth", 0, 0.45) -- DCS Control: settings.cpp cap')
shutil.copyfile(root / 'patches/cheeky/dcs_nr_focus_tests.inc', source / 'tests/dcs_nr_focus_tests.inc')
replace('tests/openxr_calibration_tests.cpp', '''#include "dcs_status_tests.inc"
int run_dcs_status_tests() {''', '''#include "dcs_nr_focus_tests.inc"
int run_dcs_nr_focus_tests() {
    try { dcs_nr_focus_test(); return 0; }
    catch (const std::exception& e) { std::cerr << "DCS NR focus shape: " << e.what() << '\\n'; return 1; }
}
#include "dcs_status_tests.inc"
int run_dcs_status_tests() {''')
replace('tests/gaze_tests.cpp', '''    if (argc == 2 && std::strcmp(argv[1], "--dcs-status") == 0) { int run_dcs_status_tests(); return run_dcs_status_tests(); }''',
    '''    if (argc == 2 && std::strcmp(argv[1], "--dcs-status") == 0) { int run_dcs_status_tests(); return run_dcs_status_tests(); }
    if (argc == 2 && std::strcmp(argv[1], "--dcs-nr-focus") == 0) { int run_dcs_nr_focus_tests(); return run_dcs_nr_focus_tests(); }''')
replace('CMakeLists.txt', 'add_test(NAME DcsVrStatusTests COMMAND CheekyTests --dcs-status)',
    'add_test(NAME DcsVrStatusTests COMMAND CheekyTests --dcs-status)\nadd_test(NAME DcsNrFocusTests COMMAND CheekyTests --dcs-nr-focus)')

# 3. DLSS 5 evaluations that keep failing stop for the session (dcs_nr_failure_latch.hpp): after
#    dcs_nr_failure_limit consecutive failures on a view, or at once on a device-removed/hung result, instead of a
#    retry with a history reset on every frame. The transport then runs SR only, as with DLSS 5 off.
shutil.copyfile(root / 'patches/cheeky/dcs_nr_failure_latch.hpp', source / 'src/dcs_nr_failure_latch.hpp')
replace(nr, '#include "dlss_nr_input.hpp"\n#include "dcs_vram_probe.hpp"\n',
    '#include "dlss_nr_input.hpp"\n#include "dcs_vram_probe.hpp"\n#include "dcs_nr_failure_latch.hpp"\n')
replace(nr, '''    std::deque<GpuResources> gpu_resources;
    std::uint64_t gpu_use_sequence{};
};''', '''    std::deque<GpuResources> gpu_resources;
    std::uint64_t gpu_use_sequence{};
    std::uint32_t dcs_failed_run{}; // DCS Control: consecutive failed evaluations (dcs_nr_failure_latch.hpp)
};''')
replace(nr, '''    if (!settings.nr_enabled) {
        diagnostics.state = DlssNrState::disabled;
        for (auto& view : views) view.was_enabled = false;
        return false;
    }
''', '''    if (!settings.nr_enabled) {
        diagnostics.state = DlssNrState::disabled;
        for (auto& view : views) view.was_enabled = false;
        return false;
    }
    // DCS Control: DLSS 5 stopped for this session after repeated failures; nothing is recorded.
    if (dcs_nr_failure_latch().active()) {
        diagnostics.state = DlssNrState::evaluation_failed;
        diagnostics.skip_reason = dcs_nr_failure_latch_reason;
        for (auto& view : views) view.was_enabled = false;
        return false;
    }
''')
replace(nr, '''        trace_event(
            "DLSS-NR feature 18 evaluation failed view=%llu result=0x%08X",
            static_cast<unsigned long long>(frame.view_id),
            result
        );
        return false;''', '''        trace_event(
            "DLSS-NR feature 18 evaluation failed view=%llu result=0x%08X",
            static_cast<unsigned long long>(frame.view_id),
            result
        );
        // DCS Control: a run of failures or a lost device stops DLSS 5 for the session (dcs_nr_failure_latch.hpp).
        HRESULT dcs_removed = S_OK;
        if (ID3D12Device* dcs_device{}; SUCCEEDED(frame.command_list->GetDevice(IID_PPV_ARGS(&dcs_device))) && dcs_device) {
            dcs_removed = dcs_device->GetDeviceRemovedReason();
            dcs_device->Release();
        }
        if (dcs_nr_failure_latch().failed(++view.dcs_failed_run, static_cast<std::uint32_t>(result),
                static_cast<std::uint32_t>(dcs_removed)))
            trace_event("DLSS-NR stopped for this session after %u consecutive failed evaluations view=%llu "
                "result=0x%08X deviceRemovedReason=0x%08X; the game's DLSS image is used without DLSS 5",
                view.dcs_failed_run, static_cast<unsigned long long>(frame.view_id), result,
                static_cast<unsigned>(dcs_removed));
        return false;''')
replace(nr, '''    view.was_enabled = true;
    history_guard.succeeded = true;''', '''    view.was_enabled = true;
    view.dcs_failed_run = 0U; // DCS Control: the failure run is consecutive.
    history_guard.succeeded = true;''')
replace(transport, '#include "dcs_vram_probe.hpp"\n#include "depth_formats.hpp"\n',
    '#include "dcs_vram_probe.hpp"\n#include "depth_formats.hpp"\n#include "dcs_nr_failure_latch.hpp"\n')
replace(transport, '''    const NgxParameters* const parameters,
    const Settings& settings,
    const D3D11TransportNgx& ngx,
    NgxResult& result,
    const D3D11NativeEvaluate* const native
) noexcept {
''', '''    const NgxParameters* const parameters,
    const Settings& dcs_input_settings,
    const D3D11TransportNgx& ngx,
    NgxResult& result,
    const D3D11NativeEvaluate* const native
) noexcept {
''')
replace(transport, '''    D3D12NgxInterceptionScope private_dx12_scope;
    result = 0xBAD00005U;
''', '''    D3D12NgxInterceptionScope private_dx12_scope;
    // DCS Control: once DLSS 5 has stopped for the session (dcs_nr_failure_latch.hpp) the transport runs SR only:
    // the same private SR feature and textures, no NR pass, as with DLSS 5 off.
    Settings dcs_sr_only{};
    const bool dcs_nr_stopped = dcs_input_settings.nr_enabled && !dcs_input_settings.dcs_nr_suppressed &&
        dcs_nr_failure_latch().active();
    if (dcs_nr_stopped) { dcs_sr_only = dcs_input_settings; dcs_sr_only.dcs_nr_suppressed = true; }
    const Settings& settings = dcs_nr_stopped ? dcs_sr_only : dcs_input_settings;
    result = 0xBAD00005U;
''')
replace('tests/runtime_host_tests.cpp', '''            else if (arg == "--transport-dcs-deferred-nr-off") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 2; }
''', '''            else if (arg == "--transport-dcs-deferred-nr-off") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 2; }
            else if (arg == "--transport-dcs-deferred-nr-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 3; }
''')
replace('tests/runtime_host_tests.cpp', '''        if (dcs_deferred_mode) {
            verify_dcs_deferred(command, get, attachment,''', '''        if (dcs_deferred_mode && dcs_deferred_scenario == 3) { // DCS Control: failing DLSS 5 (dcs_nr_failure_latch.hpp)
            verify_dcs_deferred(command, get, attachment, device11.Get(), context11.Get(), fake_ngx,
                directory / "CheekyFoveatedDLSS-Standalone.log", bin, dcs_deferred_scenario);
            detach(attachment);
            puts("PASS: DCS focus view with failing DLSS 5: stopped for the session after the failure limit, private D3D12 SR goes on");
            return 0;
        }
        if (dcs_deferred_mode) {
            verify_dcs_deferred(command, get, attachment,''')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredNrOff COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-nr-off)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredNrOff COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-nr-off)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredNrFail COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-nr-fail)
''')

# 4. Filtered fetches (SampleLevel through a linear clamp sampler) for the NR decode's proxy and neural reads were
#    measured and rejected: the texture unit's 8-bit subtexel weights and reduced fp16 filter precision put the decode
#    up to 2/1023 off in SDR and many fp16 ULPs off in HDR, where UpgradeToneMap divides by the proxy's luminance
#    (tests/dcs_nr_codec_tests.cpp --sampled prints the numbers). The decode keeps its exact four-load bilinear.
#    The fixture instead proves the shipped codec bit-identical to upstream's unconditional four-load lerp and the
#    embedded bytecode current (see the regeneration step below).
shutil.copyfile(root / 'patches/cheeky/dcs_nr_codec_tests.cpp', source / 'tests/dcs_nr_codec_tests.cpp')
replace('CMakeLists.txt', '''add_test(NAME CheekyNrObserverTestsNoDebugLayer COMMAND CheekyNrObserverTests)
''', '''add_test(NAME CheekyNrObserverTestsNoDebugLayer COMMAND CheekyNrObserverTests)
# DCS Control: the shipped NR codec against upstream's four-load lerp, bit for bit (WARP and the hardware GPU).
add_executable(CheekyDcsNrCodecTests tests/dcs_nr_codec_tests.cpp)
target_compile_features(CheekyDcsNrCodecTests PRIVATE cxx_std_20)
target_compile_definitions(CheekyDcsNrCodecTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_include_directories(CheekyDcsNrCodecTests PRIVATE src)
target_link_libraries(CheekyDcsNrCodecTests PRIVATE d3d12 dxgi d3dcompiler)
set_target_properties(CheekyDcsNrCodecTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
if(MSVC)
    target_compile_options(CheekyDcsNrCodecTests PRIVATE /W4 /permissive- /utf-8 /EHsc)
endif()
add_test(NAME DcsNrCodecTests COMMAND CheekyDcsNrCodecTests)
set_tests_properties(DcsNrCodecTests PROPERTIES TIMEOUT 300)
# The runtime of the profiles without Quad Views (scripts/cheeky-stereo-runtime.py, made by scripts/build-upstream.ps1).
add_test(NAME DcsStereoRuntimeTests COMMAND CheekyDcsNrCodecTests --stereo)
set_tests_properties(DcsStereoRuntimeTests PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
''')

# Review round 2026-10-19 (DCS Control).
# 1. A brief transport failure on an accepted deferred focus view is held with a bilinear upscale for at most
#    dcs_deferred_unknown_hold_ms of consecutive failures instead of creating DCS's own ~254 MiB feature, which is
#    never freed (dcs_deferred_hold_transport_failure in dcs_deferred_feature.inc). A transport success ends the run.
replace(hooks, '''    D3D11PeripheralDlaaResult peripheral{};''', '''    // DCS VR Control: a brief transport failure on an accepted deferred focus view never creates DCS's own feature.
    if (NgxResult held{}; settings.d3d11_use_d3d12_transport &&
        dcs_deferred_hold_transport_failure(context, handle, parameters, held)) return held;
    D3D11PeripheralDlaaResult peripheral{};''', count=2)
replace(hooks, '''                current_transport_ngx(runtime), transport_result, &native)) {
            release_d3d11_peripheral_dlaa_view(handle);''', '''                current_transport_ngx(runtime), transport_result, &native)) {
            dcs_deferred_transport_ok(handle); // DCS VR Control: ends a run of transport failures.
            release_d3d11_peripheral_dlaa_view(handle);''', count=2)

# 3. The DLSS 5 key's session-only change ("set_session") must never reach the INI, but every later save wrote the
#    whole live settings. The runtime keeps the persisted value of each field a session change overrode
#    (dcs_session_settings.hpp) and the save worker writes those. Under DCS quad focus the two upstream Alt+Shift keys
#    (DLSS toggle and DLSS-NR toggle, both saved to the INI) are off: DCS Control's own key owns DLSS 5 there.
shutil.copyfile(root / 'patches/cheeky/dcs_session_settings.hpp', source / 'uevr/dcs_session_settings.hpp')
replace('uevr/runtime.cpp', '#include "version.h"\n', '#include "version.h"\n#include "dcs_session_settings.hpp"\n')
replace('uevr/runtime.cpp', '''                { std::lock_guard lock(s.mutex); settings = configured_settings(); revision = s.revision; }''',
    '''                { std::lock_guard lock(s.mutex); settings = configured_settings(); revision = s.revision;
                    // DCS VR Control: fields changed only for this session are saved with their persisted values.
                    cheeky::dcsvr::dcs_session_overrides().apply([&](const std::string& key, const std::string& value) {
                        static_cast<void>(set_named_setting(settings, key, value)); });
                }''')
replace('uevr/runtime.cpp', '''        auto settings = configured_settings();
        if (action == "defaults") {''', '''        auto settings = configured_settings();
        std::vector<std::string> dcs_keys; // DCS VR Control: the keys this transaction sets.
        if (action == "defaults") {''')
replace('uevr/runtime.cpp', '''                if (++count > 64) { s.message = "Too many settings"; return false; }''',
    '''                if (++count > 64) { s.message = "Too many settings"; return false; }
                dcs_keys.emplace_back(std::string_view(line).substr(0, eq));''')
replace('uevr/runtime.cpp', '''        update_settings(settings); ++s.revision; s.applied_request = id;''', '''        {
            const auto before = serialize_settings(configured_settings()), after = serialize_settings(settings);
            if (action == "set_session") cheeky::dcsvr::dcs_session_overrides().session(before, after, dcs_keys);
            else if (action.starts_with("defaults")) cheeky::dcsvr::dcs_session_overrides().clear();
            else cheeky::dcsvr::dcs_session_overrides().persistent(before, after, dcs_keys);
        }
        update_settings(settings); ++s.revision; s.applied_request = id;''')
replace('uevr/runtime.cpp', '''        static bool was_down{};
        const bool down = (GetAsyncKeyState(VK_MENU)''', '''        // DCS VR Control: under DCS quad focus DCS Control's own key owns DLSS 5; these keys would save to the INI.
        const bool dcs_quad_focus = cheeky::dcsvr::dcs_quad_focus_env(); // read once per process
        static bool was_down{};
        const bool down = (GetAsyncKeyState(VK_MENU)''')
replace('uevr/runtime.cpp', '        if (down && !was_down) {', '        if (!dcs_quad_focus && down && !was_down) {')
replace('uevr/runtime.cpp', '        if (nr_down && !nr_was_down) {', '        if (!dcs_quad_focus && nr_down && !nr_was_down) {')
replace('tests/openxr_calibration_tests.cpp', '#include "../src/dcs_status_block.hpp"\n',
    '#include "../src/dcs_status_block.hpp"\n#include "../uevr/dcs_session_settings.hpp"\n')

# 4. The depth conversion's cached SRVs keep the game's depth buffers alive; a new mission's create drops them along
#    with the composite's cached views (dcs_release_idle_views).
# 5. Waiting for private DX12 work has a deadline where the DCS patches call it on DCS's render thread (gate rejection,
#    bilinear hold, idle release): on timeout the view is kept whole and released on a later call. Teardown and the
#    game's own ReleaseFeature keep the unbounded wait (their owners go away right after it).
replace(transport, '''void drain_transport_work(TransportDevice& device, const std::uint64_t pending) noexcept {
    if (!pending) return; // No private submissions (including partial initialization).''', '''// DCS VR Control: wait_ms bounds the wait; false when it ran out with the work still pending.
bool drain_transport_work(TransportDevice& device, const std::uint64_t pending,
    const std::uint32_t wait_ms = dcs_transport_release_wait_forever) noexcept {
    if (!pending) return true; // No private submissions (including partial initialization).''')
replace(transport, '''    if (removed()) return;
    if (device.device11 != nullptr) {''', '''    if (removed()) return true;
    if (device.device11 != nullptr) {''')
replace(transport, '''    for (;;) {
        if (removed()) return;
        if (!signaled && device.queue12 && device.fence12)
            signaled = SUCCEEDED(device.queue12->Signal(device.fence12, target));
        const auto completed = device.fence12 ? device.fence12->GetCompletedValue() : 0;
        if (signaled && completed >= target) return;''', '''    for (;;) {
        if (removed()) return true;
        if (!signaled && device.queue12 && device.fence12)
            signaled = SUCCEEDED(device.queue12->Signal(device.fence12, target));
        const auto completed = device.fence12 ? device.fence12->GetCompletedValue() : 0;
        if (signaled && completed >= target) return true;
        if (wait_ms != dcs_transport_release_wait_forever && GetTickCount64() - start >= wait_ms) {
            trace_event("Transport release gave up waiting for private DX12 work after %u ms fence=%llu completed=%llu "
                "signaled=%u; resources kept, released on a later call", wait_ms, static_cast<unsigned long long>(target),
                static_cast<unsigned long long>(completed), signaled ? 1U : 0U);
            return false;
        }''')
replace(transport, '''void release_d3d11_transport_view(const NgxHandle* const game_handle) noexcept {
    D3D12NgxInterceptionScope private_dx12_scope;
    if (game_handle == nullptr) return;''', '''bool release_d3d11_transport_view(const NgxHandle* const game_handle, const std::uint32_t wait_ms) noexcept {
    D3D12NgxInterceptionScope private_dx12_scope;
    if (game_handle == nullptr) return true;''')
replace(transport, '''            drain_transport_work(device, pending_work(*iterator));
            release_peripheral_dlaa_view(view_id);''', '''            // DCS VR Control: on timeout nothing is freed; the view stays whole for a later release.
            if (!drain_transport_work(device, pending_work(*iterator), wait_ms)) return false;
            release_peripheral_dlaa_view(view_id);''')
replace(transport, '''            device.views.erase(iterator);
            break;
        }
    }
}

void release_d3d11_d3d12_transport() noexcept {''', '''            device.views.erase(iterator);
            break;
        }
    }
    return true;
}

// DCS VR Control: drops the depth conversion's cached views of the game's depth
// buffers (each keeps its buffer alive), e.g. the previous mission's.
void dcs_flush_transport_depth_views() noexcept {
    std::lock_guard lock(transport_mutex);
    for (auto& device : transport_devices)
        for (auto& cached : device.depth_source_views) { release(cached.srv); cached = {}; }
}

void release_d3d11_d3d12_transport() noexcept {''')
replace('src/d3d11_d3d12_transport.hpp', '''void release_d3d11_transport_view(const NgxHandle* game_handle) noexcept;''', '''// DCS VR Control: wait_ms bounds the wait for the view's private DX12 work; on
// timeout nothing is released and false is returned (call again later).
inline constexpr std::uint32_t dcs_transport_release_wait_forever = 0xFFFFFFFFU;
inline constexpr std::uint32_t dcs_transport_release_wait_ms = 1500U;
bool release_d3d11_transport_view(const NgxHandle* game_handle,
    std::uint32_t wait_ms = dcs_transport_release_wait_ms) noexcept;''')
# The game's ReleaseFeature frees the handle for good: keep upstream's unbounded wait there.
replace(hooks, '''    release_d3d11_transport_view(handle);
    release_d3d11_peripheral_dlaa_view(handle);
    unregister_d3d11_game_feature(handle);''', '''    release_d3d11_transport_view(handle, dcs_transport_release_wait_forever);
    release_d3d11_peripheral_dlaa_view(handle);
    unregister_d3d11_game_feature(handle);''', count=2)
replace('src/backend.hpp', '''void release_d3d11_resources() noexcept;
''', '''// DCS VR Control: drops the transport's cached depth views (d3d11_d3d12_transport.cpp).
void dcs_flush_transport_depth_views() noexcept;
void release_d3d11_resources() noexcept;
''')

# 6. A create is classified only by a layout of this session published within 250 ms; an older one only keeps a view
#    on the private SR (dcs_quad_focus_layout_extent), never creates DCS's own feature.
#    Inserted before the create_extent line, so the declaration step above still finds its own text on a re-run.
replace('src/gaze_foveation.hpp', 'int dcs_quad_focus_create_extent(unsigned width, unsigned height) noexcept;\nbool dcs_quad_focus_processing_allowed(',
    'int dcs_quad_focus_layout_extent(unsigned width, unsigned height) noexcept;\n'
    'int dcs_quad_focus_create_extent(unsigned width, unsigned height) noexcept;\nbool dcs_quad_focus_processing_allowed(')

# Fixture: transport failures on an accepted deferred focus view (dcs_deferred_tests.inc scenario 4).
replace('tests/runtime_host_tests.cpp', '''            else if (arg == "--transport-dcs-deferred-nr-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 3; }
''', '''            else if (arg == "--transport-dcs-deferred-nr-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 3; }
            else if (arg == "--transport-dcs-deferred-transport-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 4; }
''')
replace('tests/runtime_host_tests.cpp', '''        if (dcs_deferred_mode && dcs_deferred_scenario == 3) {''', '''        if (dcs_deferred_mode && dcs_deferred_scenario == 4) { // DCS Control: transport failures (dcs_deferred_feature.inc)
            verify_dcs_deferred(command, get, attachment, device11.Get(), context11.Get(), fake_ngx,
                directory / "CheekyFoveatedDLSS-Standalone.log", bin, dcs_deferred_scenario);
            detach(attachment);
            puts("PASS: DCS deferred focus view with a failing transport: brief failures held, only a lasting one creates DCS's own feature");
            return 0;
        }
        if (dcs_deferred_mode && dcs_deferred_scenario == 3) {''')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredNrFail COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-nr-fail)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredNrFail COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-nr-fail)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredTransportFail COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-transport-fail)
''')

# Live INI reload (2026-10-26, DCS Control Live mode). Cheeky read CheekyFoveatedDLSS.ini once at start and wrote it back
# itself, so a DLSS 5 tuning change from DCS Control needed a DCS restart and Cheeky's next save erased it. The
# persistence worker now also wakes once a second, re-reads the INI when its stamp changes and applies the changed live
# keys (dcs_live_keys: DLSS 5 tuning) through update_settings like the overlay's "set"; changed start-only keys are
# staged and every later save writes them as DCS Control left them. Only keys changed against the previous file
# content count, Cheeky's own saves are recognised by their content hash (no reload loop), and a save first takes a
# pending INI change so it never overwrites it. One log line per reload (dcs_live_reload_runtime.inc).
shutil.copyfile(root / 'patches/cheeky/dcs_live_reload.hpp', source / 'uevr/dcs_live_reload.hpp')
shutil.copyfile(root / 'patches/cheeky/dcs_live_reload_runtime.inc', source / 'uevr/dcs_live_reload_runtime.inc')
replace('uevr/runtime.cpp', '#include "dcs_session_settings.hpp"\n', '#include "dcs_session_settings.hpp"\n#include "dcs_live_reload.hpp"\n')
replace('uevr/runtime.cpp', """DWORD WINAPI persistence_worker(void*) {
    auto& s = state();
    for (;;) {
        WaitForSingleObject(s.save_event, INFINITE);
        try {
            if (s.save_requested.exchange(false)) {
                Settings settings; std::uint64_t revision;
                { std::lock_guard lock(s.mutex); settings = configured_settings(); revision = s.revision;
                    // DCS VR Control: fields changed only for this session are saved with their persisted values.
                    cheeky::dcsvr::dcs_session_overrides().apply([&](const std::string& key, const std::string& value) {
                        static_cast<void>(set_named_setting(settings, key, value)); });
                }
                std::string error;
                const auto success = write_settings_file(s.config, settings, error);
                std::lock_guard lock(s.mutex);""", """#include "dcs_live_reload_runtime.inc"
DWORD WINAPI persistence_worker(void*) {
    auto& s = state();
    cheeky::dcsvr::DcsSaveRetry save; // DCS Control: a failed save stays pending and is tried again after a pause.
    for (;;) {
        // DCS Control: wakes at least once a second for the live INI reload (dcs_live_reload_runtime.inc).
        WaitForSingleObject(s.save_event, 1000);
        try {
            dcs_live_reload_check(s);
            if (s.save_requested.exchange(false)) save.request();
            if (const auto now = GetTickCount64(); save.due(now)) {
                const auto save_try = save.attempt(now);
                Settings settings; std::uint64_t revision{};
                // DCS VR Control: fields changed only for this session are saved with their persisted values, start-only
                // keys DCS Control changed with their staged values; an INI change that arrived meanwhile is taken first.
                // One that still cannot be read is not overwritten: this save waits.
                bool unread = false;
                for (unsigned attempt = 0;; ++attempt) {
                    dcs_live_reload_check(s);
                    { std::lock_guard lock(s.mutex); settings = dcs_persisted_settings_locked(); revision = s.revision; }
                    unread = cheeky::dcsvr::dcs_live_reload().stamp_changed(dcs_ini_stamp(s.config));
                    if (attempt == 2 || !unread) break;
                }
                std::string error = "Cannot read the changed settings file";
                const bool success = !unread && write_settings_file(s.config, settings, error);
                if (success) { const auto saved = serialize_settings(settings); cheeky::dcsvr::dcs_live_reload().note_content(saved, saved); }
                std::lock_guard lock(s.mutex);""")
# 2026-12-16: a save that failed was dropped (the request flag is cleared before the write). Now it stays pending
# (DcsSaveRetry); one line for the first failure, one when a later attempt worked.
replace('uevr/runtime.cpp', """                if (success) s.saved_revision = revision;
                else { s.message = error; log_error(error.c_str()); }
""", """                if (success) {
                    s.saved_revision = revision;
                    if (save.saved() > 1) {
                        s.message = "Settings saved";
                        trace_event("DCS Control: settings saved at attempt %u", save_try);
                    }
                } else if (save_try == 1) {
                    error += "; trying again until it works";
                    s.message = error; log_error(error.c_str());
                }
""")
replace('uevr/runtime.cpp', '            update_settings(settings); s.revision = 1;\n',
    '            update_settings(settings); s.revision = 1;\n            dcs_live_reload_start(s.config, settings); // DCS Control: the INI read at start is no reload.\n')
replace('uevr/runtime.cpp', """            else if (action.starts_with("defaults")) cheeky::dcsvr::dcs_session_overrides().clear();
            else cheeky::dcsvr::dcs_session_overrides().persistent(before, after, dcs_keys);""",
    """            else if (action.starts_with("defaults")) {
                cheeky::dcsvr::dcs_session_overrides().clear();
                cheeky::dcsvr::dcs_live_reload().clear(); // DCS Control: staged INI values end with the defaults.
            } else {
                cheeky::dcsvr::dcs_session_overrides().persistent(before, after, dcs_keys);
                cheeky::dcsvr::dcs_live_reload().forget(dcs_keys); // DCS Control: the overlay's own value replaces a staged one.
            }""")
# The host test names its data folder, so a failed run's kept logs can be told apart (scripts/keep-failed-tests.ps1).
replace('tests/runtime_host_tests.cpp', '        const auto directory_text = directory.wstring();\n',
    '        const auto directory_text = directory.wstring();\n        printf("Test data: %s\\n", directory.filename().string().c_str());\n')
# Tests: the reload logic in CheekyUEVRTests (links settings_io.cpp), the resident runtime end to end in
# CheekyRuntimeHostTests --dcs-live-reload.
shutil.copyfile(root / 'patches/cheeky/dcs_live_reload_tests.inc', source / 'tests/dcs_live_reload_tests.inc')
shutil.copyfile(root / 'patches/cheeky/dcs_live_reload_host_tests.inc', source / 'tests/dcs_live_reload_host_tests.inc')
replace('tests/uevr_tests.cpp', '#include "support_bundle.hpp"\n', '#include "support_bundle.hpp"\n#include "dcs_live_reload.hpp"\n')
replace('tests/uevr_tests.cpp', 'void settings_tests(const std::filesystem::path& root) {\n',
    '#include "dcs_live_reload_tests.inc"\nvoid settings_tests(const std::filesystem::path& root) {\n    dcs_live_reload_tests();\n')
replace('tests/runtime_host_tests.cpp', '#include "dcs_deferred_tests.inc"\n', '#include "dcs_deferred_tests.inc"\n#include "dcs_live_reload_host_tests.inc"\n')
replace('tests/runtime_host_tests.cpp',
    '            else if (arg == "--transport-dcs-deferred-transport-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 4; }\n',
    '            else if (arg == "--transport-dcs-deferred-transport-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 4; }\n'
    '            else if (arg == "--dcs-live-reload") dcs_live_reload_mode = true;\n')
replace('tests/runtime_host_tests.cpp', '        require(start(&input) && attachment != 0, "Start before graphics discovery");\n',
    '        if (dcs_live_reload_mode) { std::ofstream saved(directory / "CheekyFoveatedDLSS.ini"); saved << dcs_writer_ini("1", "0.6", "1"); }\n'
    '        require(start(&input) && attachment != 0, "Start before graphics discovery");\n'
    '        if (dcs_live_reload_mode) {\n'
    '            verify_dcs_live_reload(command, get, attachment, directory);\n'
    '            detach(attachment);\n'
    '            puts("PASS: DCS Control live INI reload: live keys applied, start-only keys staged, no reload of Cheeky\'s own saves");\n'
    '            return 0;\n'
    '        }\n')
replace('cmake/Standalone.cmake',
    '    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredTransportFail COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-transport-fail)\n',
    '    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredTransportFail COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-transport-fail)\n'
    '    add_test(NAME CheekyRuntimeStandalone-DcsLiveReload COMMAND CheekyRuntimeHostTests --dcs-live-reload)\n')

# Chromium child processes (DCS's embedded browser, CEF: its gpu-process, renderer and utility processes, started with
# --type=...) load the DCS folder's dxgi.dll too (regress-07). There the proxy only forwards DXGI: Cheeky's host never
# starts (no hooks, no host log), the Vulkan layer path is not published, and the loader log DCS's own process wrote is
# not overwritten. Bootstrap status 4 says so. The same holds for any other program that loads the proxy while DCS.exe
# lies beside it (a DCS tool, updater or crash reporter run from bin): its Cheeky session would otherwise append a new
# startup marker to the runtime log and replace the flight's session in Last flight and the DLSS diagnosis.
replace('bootstrap/loader.hpp', '''// 0 = idle, 1 = worker queued/starting, 2 = host started, 3 = startup failed.''',
    '''// DCS Control: true in a Chromium child process (a "--type=" argument on the command line).
bool cheeky_bootstrap_chromium_child() noexcept;
// DCS Control: true in a Chromium child, or in a program other than DCS.exe that loaded the proxy beside DCS.exe.
bool cheeky_bootstrap_helper_process() noexcept;

// 0 = idle, 1 = worker queued/starting, 2 = host started, 3 = startup failed,
// 4 = not started: a Chromium child or another program beside DCS.exe (DCS Control).''')
replace('bootstrap/loader.cpp', '''void cheeky_bootstrap_attach(HMODULE module) noexcept {
    g_module = module;
    enable_local_vulkan(module);
}''', '''bool cheeky_bootstrap_chromium_child() noexcept {
    const wchar_t* line = GetCommandLineW();
    for (const wchar_t* at = line ? wcsstr(line, L"--type=") : nullptr; at; at = wcsstr(at + 1, L"--type="))
        if (at > line && (at[-1] == L' ' || at[-1] == L'\\t' || at[-1] == L'"')) return true;
    return false;
}

// A program other than the game that loaded this module while DCS.exe lies beside it. Without DCS.exe in the folder
// (another game, the tests) nothing changes.
static bool cheeky_bootstrap_foreign_image() noexcept {
    HMODULE self{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&cheeky_bootstrap_foreign_image), &self)) return false;
    wchar_t path[4096]{}, image[4096]{};
    const DWORD length = GetModuleFileNameW(self, path, ARRAYSIZE(path));
    const DWORD image_length = GetModuleFileNameW(nullptr, image, ARRAYSIZE(image));
    if (!length || length >= ARRAYSIZE(path) || !image_length || image_length >= ARRAYSIZE(image)) return false;
    auto* filename = wcsrchr(path, L'\\\\');
    constexpr wchar_t game[] = L"DCS.exe";
    if (!filename || static_cast<size_t>(filename + 1 - path) + ARRAYSIZE(game) > ARRAYSIZE(path)) return false;
    wcscpy_s(filename + 1, ARRAYSIZE(path) - static_cast<size_t>(filename + 1 - path), game);
    const DWORD attributes = GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    const wchar_t* name = wcsrchr(image, L'\\\\');
    return _wcsicmp(name ? name + 1 : image, game) != 0;
}

bool cheeky_bootstrap_helper_process() noexcept {
    return cheeky_bootstrap_chromium_child() || cheeky_bootstrap_foreign_image();
}

void cheeky_bootstrap_attach(HMODULE module) noexcept {
    g_module = module;
    if (!cheeky_bootstrap_helper_process()) enable_local_vulkan(module);
}''')
replace('bootstrap/loader.cpp', '''void cheeky_bootstrap_start(CheekyBootstrapHost host) noexcept {
    if (InterlockedCompareExchange(&g_state, 1, 0) != 0) return;
''', '''void cheeky_bootstrap_start(CheekyBootstrapHost host) noexcept {
    if (cheeky_bootstrap_helper_process()) {
        if (InterlockedCompareExchange(&g_state, 4, 0) == 0)
            report(cheeky_bootstrap_chromium_child()
                ? L"Cheeky: a Chromium child process (--type=): not started; DXGI is only forwarded.\\n"
                : L"Cheeky: not DCS.exe (another program beside it): not started; DXGI is only forwarded.\\n");
        return;
    }
    if (InterlockedCompareExchange(&g_state, 1, 0) != 0) return;
''')
# The DXGI proxy itself is DCS Control's own build of upstream's file (patches/cheeky/dcs_dxgi_proxy.cpp, GitHub #80):
# Windows' dxgi.dll is loaded by whichever call needs it first, also from inside that load (no fail-fast for a call a
# hooked-in program makes during it), every failure is logged before anything else, and the log starts with the loader's
# version when it attaches. It keeps the rule above: a helper process never writes the loader log.
shutil.copyfile(root / 'patches/cheeky/dcs_dxgi_proxy.cpp', source / 'bootstrap/dxgi_proxy.cpp')
# The test: the dxgi proxy loaded by a process with "--type=gpu-process" on its command line forwards DXGI, never
# starts the host and writes no loader log.
replace('bootstrap/tests.cpp', '''        require(argc == 5 || argc == 6, "Usage''', '''        const bool chromium_child = std::wstring(argv[1]) == L"chromium-child";
        require(argc == 5 || argc == 6, "Usage''')
replace('bootstrap/tests.cpp', '''        if (argc == 6) fs::copy_file(argv[5], chain_path);''', '''        if (argc == 6 && !chromium_child) fs::copy_file(argv[5], chain_path);
        // DCS Control: "foreign-image" puts a DCS.exe beside the proxy; this test program is another image.
        const bool foreign_image = std::wstring(argv[1]) == L"foreign-image";
        if (foreign_image) std::ofstream(directory / L"DCS.exe") << "MZ";''')
replace('bootstrap/tests.cpp', '''            require(fs::file_size(directory / L"CheekyFoveatedDLSS-Loader.log") > 2, "loader log missing");
            require(wait_for_start(status) == (missing ? 3U : 2U), "proxy host startup status");
        }
        if (!missing) {''', '''            if (chromium_child) {
                require(std::wstring(GetCommandLineW()).find(L" --type=") != std::wstring::npos, "test run without --type=");
                require(status() == 4U, "Chromium child: the host must not start (bootstrap status 4)");
                require(!fs::exists(directory / L"CheekyFoveatedDLSS-Loader.log"), "Chromium child: no loader log");
                require(GetModuleHandleW(host_path.c_str()) == nullptr, "Chromium child: the host must not load");
                FreeLibrary(loader);
                std::puts("PASS bootstrap in a Chromium child process: DXGI forwarded, Cheeky not started");
                return 0;
            }
            if (foreign_image) {
                require(status() == 4U, "Another program beside DCS.exe: the host must not start (bootstrap status 4)");
                require(!fs::exists(directory / L"CheekyFoveatedDLSS-Loader.log"), "Another program beside DCS.exe: no loader log");
                require(GetModuleHandleW(host_path.c_str()) == nullptr, "Another program beside DCS.exe: the host must not load");
                FreeLibrary(loader);
                std::puts("PASS bootstrap in a program other than DCS.exe beside it: DXGI forwarded, Cheeky not started");
                return 0;
            }
            require(fs::file_size(directory / L"CheekyFoveatedDLSS-Loader.log") > 2, "loader log missing");
            require(wait_for_start(status) == (missing ? 3U : 2U), "proxy host startup status");
        }
        if (!missing) {''')
replace('cmake/Standalone.cmake', '''foreach(mode proxy asi missing)
    add_test(NAME CheekyBootstrap-${mode} COMMAND CheekyBootstrapTests ${mode}
        $<TARGET_FILE:CheekyStandaloneProxy> $<TARGET_FILE:CheekyOptiScaler> $<TARGET_FILE:CheekyBootstrapFakeHost>)
endforeach()''', '''foreach(mode proxy asi missing)
    add_test(NAME CheekyBootstrap-${mode} COMMAND CheekyBootstrapTests ${mode}
        $<TARGET_FILE:CheekyStandaloneProxy> $<TARGET_FILE:CheekyOptiScaler> $<TARGET_FILE:CheekyBootstrapFakeHost>)
endforeach()
add_test(NAME CheekyBootstrap-chromium-child COMMAND CheekyBootstrapTests chromium-child
    $<TARGET_FILE:CheekyStandaloneProxy> $<TARGET_FILE:CheekyOptiScaler> $<TARGET_FILE:CheekyBootstrapFakeHost> --type=gpu-process)
add_test(NAME CheekyBootstrap-foreign-image COMMAND CheekyBootstrapTests foreign-image
    $<TARGET_FILE:CheekyStandaloneProxy> $<TARGET_FILE:CheekyOptiScaler> $<TARGET_FILE:CheekyBootstrapFakeHost>)''')

# GitHub #80: the loader's own tests (patches/cheeky/dcs_loader_tests.cpp), on the shipping loader and on a test build
# of it whose "system" dxgi.dll is redirected by CHEEKY_TEST_SYSTEM_DXGI (CHEEKY_DCSC_LOADER_TEST_HOOKS, never shipped).
for name in ('dcs_loader_tests.cpp', 'dcs_loader_fake_system.cpp', 'dcs_loader_early.cpp', 'dcs_loader_import.cpp'):
    shutil.copyfile(root / 'patches/cheeky' / name, source / 'bootstrap' / name)
replace('cmake/Standalone.cmake', '''add_test(NAME CheekyBootstrap-foreign-image COMMAND CheekyBootstrapTests foreign-image
    $<TARGET_FILE:CheekyStandaloneProxy> $<TARGET_FILE:CheekyOptiScaler> $<TARGET_FILE:CheekyBootstrapFakeHost>)''', '''add_test(NAME CheekyBootstrap-foreign-image COMMAND CheekyBootstrapTests foreign-image
    $<TARGET_FILE:CheekyStandaloneProxy> $<TARGET_FILE:CheekyOptiScaler> $<TARGET_FILE:CheekyBootstrapFakeHost>)
# DCS Control (GitHub #80): the loader's start-up robustness tests.
add_library(CheekyStandaloneProxyTestHooks MODULE bootstrap/loader.cpp bootstrap/dxgi_proxy.cpp
    bootstrap/dxgi_exports.asm bootstrap/dxgi.def)
target_compile_definitions(CheekyStandaloneProxyTestHooks PRIVATE CHEEKY_DCSC_LOADER_TEST_HOOKS)
add_executable(CheekyLoaderTests bootstrap/dcs_loader_tests.cpp)
add_library(CheekyLoaderFakeSystemDxgi MODULE bootstrap/dcs_loader_fake_system.cpp)
add_library(CheekyLoaderEarly MODULE bootstrap/dcs_loader_early.cpp)
add_executable(CheekyLoaderImport WIN32 bootstrap/dcs_loader_import.cpp)
target_link_libraries(CheekyLoaderImport PRIVATE dxgi)
foreach(target CheekyStandaloneProxyTestHooks CheekyLoaderTests CheekyLoaderFakeSystemDxgi CheekyLoaderEarly CheekyLoaderImport)
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/utf-8>)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF PREFIX ""
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
endforeach()
# Away from the test executables, like the shipping loader (a dxgi.dll beside them would load before main()).
set_target_properties(CheekyStandaloneProxyTestHooks PROPERTIES OUTPUT_NAME dxgi
    ARCHIVE_OUTPUT_NAME CheekyStandaloneProxyTestHooks PDB_NAME CheekyStandaloneProxyTestHooks
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/standalone-loader-test"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/standalone-loader-test")
add_dependencies(CheekyLoaderTests CheekyStandaloneProxy CheekyStandaloneProxyTestHooks CheekyBootstrapFakeHost
    CheekyLoaderFakeSystemDxgi CheekyLoaderEarly CheekyLoaderImport)
add_test(NAME CheekyLoader-compat-layer COMMAND CheekyLoaderTests compat-layer
    $<TARGET_FILE:CheekyStandaloneProxy> $<TARGET_FILE:CheekyBootstrapFakeHost> $<TARGET_FILE:CheekyLoaderImport>)
foreach(mode race early)
    add_test(NAME CheekyLoader-${mode} COMMAND CheekyLoaderTests ${mode}
        $<TARGET_FILE:CheekyStandaloneProxy> $<TARGET_FILE:CheekyBootstrapFakeHost> $<TARGET_FILE:CheekyLoaderEarly>)
endforeach()
foreach(mode reentrant private-first before-attach missing missing-export)
    add_test(NAME CheekyLoader-${mode} COMMAND CheekyLoaderTests ${mode}
        $<TARGET_FILE:CheekyStandaloneProxyTestHooks> $<TARGET_FILE:CheekyBootstrapFakeHost> $<TARGET_FILE:CheekyLoaderFakeSystemDxgi>)
endforeach()
foreach(mode race early compat-layer reentrant private-first before-attach missing missing-export)
    set_tests_properties(CheekyLoader-${mode} PROPERTIES TIMEOUT 120)
endforeach()''')

# DLSS 5 brightness match (DCS Control 0.7, NrBrightnessMatch, default 0). DLSS 5 runs on the Quad Views focus views
# only, and its model output is a little darker than its input (the decode keeps the model's luminance: UpgradeToneMap
# with transfer and colour strength 1), so the focus showed as a disc ~5 % darker than the periphery around it.
# With the key on, a one-group pass (MatchMain, 32x32 samples of the NR region, weighted by the decode's edge fade)
# runs between DLSS-NR and the decode: it recomputes what the decode would write, takes the weighted mean log ratio
# input / output (luminance, or per channel with 2), clamps it to 0.9..1.1 and smooths it per evaluation (rate 0.05;
# snapped on the first frame of a codec, on an NR history reset and when the key is turned on again or changes mode;
# a frame with nothing to measure keeps the gain).
# The gain lives in a 16-byte buffer per codec (u2, descriptor 8); the decode multiplies its processed colour by it
# before the edge fade. Off, the decode reads no gain and writes the same bits as before; DLSS 5 off runs none of it.
nr_codec = 'src/nr_codec_shader.hpp'
replace(nr_codec, '''RWTexture2D<float4> Output1 : register(u1);
''', '''RWTexture2D<float4> Output1 : register(u1);
// DCS Control: brightness match state (MatchMain writes it, DecodeMain reads it): words 0-2 the gain per channel,
// word 3 = 1 once valid. A new buffer is zero (not valid).
RWByteAddressBuffer MatchState : register(u2);
''')
replace(nr_codec, '''    uint2 MaskPadding;
''', '''    uint MatchMode;   // DCS Control: 0 off, 1 brightness, 2 brightness per colour channel
    uint MatchFlags;  // DCS Control: bit 0 = NR history reset this frame (the match snaps)
''')
replace(nr_codec, '''[numthreads(16, 16, 1)]
void EncodeMain(''', '''// DCS Control: the decode's processed colour of one pixel before its edge fade (shared with MatchMain, so the match
// measures exactly what the decode writes).
float3 DcsCodecProcessed(float3 original_rgb, float3 proxy_rgb, float3 neural_rgb) {
    if (HdrMode == 0) return lerp(original_rgb, neural_rgb, TransferStrength * ColorStrength);
    const float3 original = max(original_rgb / max(PaperWhiteScale, 0.0001), 0.0);
    const float3 upgraded = UpgradeToneMap(original, SrgbDecode(proxy_rgb), SrgbDecode(neural_rgb));
    return max(lerp(original, upgraded, ColorStrength) * PaperWhiteScale, 0.0);
}

float3 DcsMatchGain() {
    if (MatchMode == 0U) return float3(1.0, 1.0, 1.0);
    const uint4 state = MatchState.Load4(0);
    return state.w == 1U ? asfloat(state.xyz) : float3(1.0, 1.0, 1.0);
}

// The decode's edge-fade weight (0 outside the region).
float DcsFoveationWeight(float2 pixel) {
    if (any(pixel < float2(RegionBase)) || any(pixel >= float2(RegionBase + RegionSize))) return 0.0;
    const float distance_from_center = FoveationShapeDistance(pixel);
    const float normalized_feather = FoveationFeather /
        max(0.0001, min(FoveationWidth, FoveationHeight));
    return FoveationFeather <= 0.0
        ? (distance_from_center <= 1.0 ? 1.0 : 0.0)
        : 1.0 - smoothstep(max(0.0, 1.0 - normalized_feather), 1.0, distance_from_center);
}

static const uint DcsMatchGrid = 32U;    // samples per axis over the region, 4 per thread
static const float DcsMatchRate = 0.05;  // per evaluation: ~1 s to 90 % at 45 fps
static const float DcsMatchLimit = 0.1;  // the gain stays within 0.9..1.1
groupshared float4 DcsMatchSum[256];
groupshared float DcsMatchLevel[256];

// One group of 16x16 threads. Bound as the decode: t0 original, t1 proxy, t2 neural, u2 the state.
[numthreads(16, 16, 1)]
void MatchMain(uint3 thread_id : SV_GroupThreadID) {
    const float epsilon = 0.002 * (HdrMode != 0 ? max(PaperWhiteScale, 0.0001) : 1.0);
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);  // xyz: weighted log(input / output), w: weight
    float level = 0.0;                         // weighted input luminance
    [loop] for (uint j = 0U; j < DcsMatchGrid / 16U; ++j) {
        [loop] for (uint i = 0U; i < DcsMatchGrid / 16U; ++i) {
            const uint2 cell = thread_id.xy + uint2(i, j) * 16U;
            const uint2 pixel = min(uint2((float2(cell) + 0.5) * float2(Size) / float(DcsMatchGrid)),
                max(Size, uint2(1U, 1U)) - 1U);
            const float weight = DcsFoveationWeight(float2(pixel));
            if (weight <= 0.0) continue;
            const float4 original_sample = Source0.Load(int3(pixel, 0));
            const float2 proxy_position =
                (float2(pixel - RegionBase) + 0.5) * float2(ProxySize) / float2(RegionSize) - 0.5;
            const float3 output = max(DcsCodecProcessed(original_sample.rgb,
                LoadSource1Bilinear(proxy_position, ProxySize).rgb,
                LoadSource2Bilinear(proxy_position, ProxySize).rgb), 0.0);
            const float3 original = max(original_sample.rgb, 0.0);
            const float3 ratio = MatchMode == 2U
                ? log((original + epsilon) / (output + epsilon))
                : log((Luminance(original) + epsilon) / (Luminance(output) + epsilon)).xxx;
            sum += float4(weight * ratio, weight);
            level += weight * Luminance(original);
        }
    }
    const uint index = thread_id.y * 16U + thread_id.x;
    DcsMatchSum[index] = sum;
    DcsMatchLevel[index] = level;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stride = 128U; stride > 0U; stride >>= 1U) {
        if (index < stride) {
            DcsMatchSum[index] += DcsMatchSum[index + stride];
            DcsMatchLevel[index] += DcsMatchLevel[index + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (index != 0U) return;
    const float4 total = DcsMatchSum[0];
    const uint4 state = MatchState.Load4(0);
    const bool valid = state.w == 1U;
    // Nothing to measure (no weighted sample, a black frame): keep the gain; a first measurement snaps.
    if (total.w < 1.0 || DcsMatchLevel[0] < epsilon * total.w) return;
    const float3 target = clamp(exp(total.xyz / total.w), 1.0 - DcsMatchLimit, 1.0 + DcsMatchLimit);
    const float3 gain = !valid || (MatchFlags & 1U) != 0U
        ? target : lerp(asfloat(state.xyz), target, DcsMatchRate);
    MatchState.Store4(0, uint4(asuint(gain), 1U));
}

[numthreads(16, 16, 1)]
void EncodeMain(''')
replace(nr_codec, '''    if (HdrMode == 0) {
        const float4 processed = float4(lerp(original_sample.rgb, neural_sample.rgb,
            TransferStrength * ColorStrength), original_sample.a);
        Output0[SourceBase + dispatch_id.xy] = lerp(original_sample, processed, foveation_weight);
        return;
    }
    const float3 original = max(
        original_sample.rgb / max(PaperWhiteScale, 0.0001),
        0.0
    );
    const float3 proxy = SrgbDecode(proxy_sample.rgb);
    const float3 neural = SrgbDecode(neural_sample.rgb);
    const float3 upgraded = UpgradeToneMap(original, proxy, neural);
    const float3 decoded = lerp(original, upgraded, ColorStrength) * PaperWhiteScale;
    const float4 processed = float4(max(decoded, 0.0), original_sample.a);
    Output0[SourceBase + dispatch_id.xy] = lerp(original_sample, processed, foveation_weight);
}''', '''    // DCS Control: the same arithmetic as before (DcsCodecProcessed), times the brightness match gain (1 when off).
    const float4 processed = float4(DcsCodecProcessed(original_sample.rgb, proxy_sample.rgb, neural_sample.rgb) *
        DcsMatchGain(), original_sample.a);
    Output0[SourceBase + dispatch_id.xy] = lerp(original_sample, processed, foveation_weight);
}''')
replace('scripts/build-d3d-shaders.py', '''    ("nr_border", "src/nr_codec_shader.hpp", "nr_codec_shader", "BorderMain", "cs_5_0", 1),
''', '''    ("nr_border", "src/nr_codec_shader.hpp", "nr_codec_shader", "BorderMain", "cs_5_0", 1),
    ("nr_match", "src/nr_codec_shader.hpp", "nr_codec_shader", "MatchMain", "cs_5_1", 3),
''')
# Settings: NrBrightnessMatch 0/1/2, read per evaluation (a live key, never part of the NR feature or its signature).
replace('src/settings.hpp', '''    // DCS VR Control (transient, never persisted): the D3D11 transport runs SR only and skips the NR pass.
''', '''    // DCS Control: DLSS 5 brightness match (0 off, 1 brightness, 2 brightness per colour channel).
    std::uint32_t nr_brightness_match{};
    // DCS VR Control (transient, never persisted): the D3D11 transport runs SR only and skips the NR pass.
''')
replace('src/settings.cpp', '''std::atomic<std::uint32_t> nr_depth_convention{};
''', '''std::atomic<std::uint32_t> nr_depth_convention{};
std::atomic<std::uint32_t> nr_brightness_match{};  // DCS Control
''')
replace('src/settings.cpp', '''    settings.nr_depth_convention =
        nr_depth_convention.load(std::memory_order_acquire);
''', '''    settings.nr_depth_convention =
        nr_depth_convention.load(std::memory_order_acquire);
    settings.nr_brightness_match = nr_brightness_match.load(std::memory_order_acquire);
''')
replace('src/settings.cpp', '''    nr_depth_convention.store(
        (std::min)(settings.nr_depth_convention, 2U),
        std::memory_order_release
    );
''', '''    nr_depth_convention.store(
        (std::min)(settings.nr_depth_convention, 2U),
        std::memory_order_release
    );
    nr_brightness_match.store((std::min)(settings.nr_brightness_match, 2U), std::memory_order_release);
''')
replace('uevr/settings_fields.inc', '''CHEEKY_SETTING("NrDepthConvention", nr_depth_convention)
''', '''CHEEKY_SETTING("NrDepthConvention", nr_depth_convention)
CHEEKY_SETTING("NrBrightnessMatch", nr_brightness_match)
''')
replace('src/addon.cpp', '''    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "NrDepthConvention",
        settings.nr_depth_convention
    ));
''', '''    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "NrDepthConvention",
        settings.nr_depth_convention
    ));
    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    ));
''')
replace('src/addon.cpp', '''    reshade::set_config_value(
        nullptr, config_section, "NrDepthConvention",
        settings.nr_depth_convention
    );
''', '''    reshade::set_config_value(
        nullptr, config_section, "NrDepthConvention",
        settings.nr_depth_convention
    );
    reshade::set_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    );
''')
replace('src/support_report.cpp', '''    out << "nr_depth_convention=" << s.nr_depth_convention << '\\n';
''', '''    out << "nr_depth_convention=" << s.nr_depth_convention << '\\n';
    out << "nr_brightness_match=" << s.nr_brightness_match << '\\n';
''')
# The codec: a 16-byte state buffer (UAV descriptor 8, so the decode's UAV table 6..8 is u0-u2), the match pipeline,
# its one-group dispatch before the decode, and a log line with the gain about every 10 s per view (a 16-byte copy to
# a mapped readback buffer, read 10 evaluations later).
replace(nr, '''    ID3D12PipelineState* border_pipeline{};
''', '''    ID3D12PipelineState* border_pipeline{};
    ID3D12PipelineState* dcs_match_pipeline{};  // DCS Control: brightness match
    ID3D12Resource* dcs_match_state{};
    ID3D12Resource* dcs_match_readback{};
    const float* dcs_match_mapped{};
    std::uint64_t dcs_match_evaluations{};
    std::uint32_t dcs_match_mode{};
''')
replace(nr, '''    release(gpu.border_pipeline);
''', '''    release(gpu.border_pipeline);
    release(gpu.dcs_match_pipeline);
    if (gpu.dcs_match_readback && gpu.dcs_match_mapped) gpu.dcs_match_readback->Unmap(0U, nullptr);
    release(gpu.dcs_match_readback);
    release(gpu.dcs_match_state);
''')
replace(nr, 'descriptor_heap.NumDescriptors = 8U;', 'descriptor_heap.NumDescriptors = 9U; // DCS Control: 8 = brightness match state')
replace(nr, '''    device->CreateUnorderedAccessView(game_output, nullptr, &game_uav, cpu);

    if (shared && shared->root_signature''', '''    device->CreateUnorderedAccessView(game_output, nullptr, &game_uav, cpu);
    {
        // DCS Control: the brightness match state (u2 of the decode's UAV table), zero (not valid) when created, and
        // its readback copy for the log.
        D3D12_RESOURCE_DESC state_desc{};
        state_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        state_desc.Width = 16U;
        state_desc.Height = 1U;
        state_desc.DepthOrArraySize = 1U;
        state_desc.MipLevels = 1U;
        state_desc.SampleDesc.Count = 1U;
        state_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        state_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        result = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &state_desc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&gpu.dcs_match_state));
        if (FAILED(result)) return fail("CreateCommittedResource(brightness match)", result);
        D3D12_HEAP_PROPERTIES readback_heap{};
        readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
        state_desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        if (SUCCEEDED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &state_desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&gpu.dcs_match_readback)))) {
            void* mapped{};
            if (SUCCEEDED(gpu.dcs_match_readback->Map(0U, nullptr, &mapped))) gpu.dcs_match_mapped = static_cast<const float*>(mapped);
        }
        cpu.ptr += gpu.descriptor_size;
        D3D12_UNORDERED_ACCESS_VIEW_DESC state_uav{};
        state_uav.Format = DXGI_FORMAT_R32_TYPELESS;
        state_uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        state_uav.Buffer.NumElements = 4U;
        state_uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
        device->CreateUnorderedAccessView(gpu.dcs_match_state, nullptr, &state_uav, cpu);
    }

    if (shared && shared->root_signature''')
replace(nr, '''            gpu.decode_pipeline = shared->decode_pipeline; gpu.decode_pipeline->AddRef();
''', '''            gpu.decode_pipeline = shared->decode_pipeline; gpu.decode_pipeline->AddRef();
            if (shared->dcs_match_pipeline) { gpu.dcs_match_pipeline = shared->dcs_match_pipeline; gpu.dcs_match_pipeline->AddRef(); }
''')
replace(nr, 'ranges[1].NumDescriptors = 2U;', 'ranges[1].NumDescriptors = 3U; // DCS Control: u2 = brightness match state')
replace(nr, '''        if (FAILED(result)) return fail("CreateComputePipelineState(decode)", result);
''', '''        if (FAILED(result)) return fail("CreateComputePipelineState(decode)", result);
        pipeline.CS = {d3d_shaders::nr_match.data, d3d_shaders::nr_match.size};
        result = device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&gpu.dcs_match_pipeline));
        if (FAILED(result)) return fail("CreateComputePipelineState(brightness match)", result);
''')
replace(nr, '''    const Settings& settings,
    const NrRegion& region
) noexcept {
    ID3D12DescriptorHeap* heaps[]{gpu.descriptors};''', '''    const Settings& settings,
    const NrRegion& region,
    const std::uint32_t dcs_match_flags = 0U,  // DCS Control: brightness match flags (bit 0: NR history reset)
    const bool dcs_one_group = false           // DCS Control: the brightness match runs one group
) noexcept {
    ID3D12DescriptorHeap* heaps[]{gpu.descriptors};''')
replace(nr, '''    std::memcpy(constants.mask_bounds, region.mask.bounds, sizeof(constants.mask_bounds));
''', '''    std::memcpy(constants.mask_bounds, region.mask.bounds, sizeof(constants.mask_bounds));
    constants.padding[0] = (std::min)(settings.nr_brightness_match, 2U);  // DCS Control: MatchMode
    constants.padding[1] = dcs_match_flags;                               // DCS Control: MatchFlags
''')
replace(nr, '''    frame.command_list->Dispatch(
        (dispatch_width + 15U) / 16U,''', '''    if (dcs_one_group) {
        frame.command_list->Dispatch(1U, 1U, 1U);
        return;
    }
    frame.command_list->Dispatch(
        (dispatch_width + 15U) / 16U,''')
replace(nr, '''    dispatch_codec(
        frame,
        *gpu,
        gpu->decode_pipeline,''', '''    // DCS Control: brightness match, measured on this frame's codec inputs, used by the decode below.
    if (settings.nr_brightness_match != 0U && gpu->dcs_match_pipeline && gpu->dcs_match_state) {
        // Turned on again (the live key) or to the other mode: the gain kept from before is another scene's or
        // another measure's, so the first measurement snaps as on an NR history reset.
        bool dcs_match_snap = reset;
        if (gpu->dcs_match_mode != settings.nr_brightness_match) {
            trace_event("DLSS-NR brightness match on (mode %u) view=%llu", settings.nr_brightness_match,
                static_cast<unsigned long long>(frame.view_id));
            gpu->dcs_match_mode = settings.nr_brightness_match;
            dcs_match_snap = true;
        }
        dispatch_codec(frame, *gpu, gpu->dcs_match_pipeline, 1U, 6U, settings, codec_region, dcs_match_snap ? 1U : 0U, true);
        uav_barrier(frame.command_list, gpu->dcs_match_state);
        const auto phase = gpu->dcs_match_evaluations++ % 450U;
        if (phase == 440U && gpu->dcs_match_readback) {
            transition(frame.command_list, gpu->dcs_match_state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COPY_SOURCE);
            frame.command_list->CopyBufferRegion(gpu->dcs_match_readback, 0U, gpu->dcs_match_state, 0U, 16U);
            transition(frame.command_list, gpu->dcs_match_state, D3D12_RESOURCE_STATE_COPY_SOURCE,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        } else if (phase == 0U && gpu->dcs_match_evaluations > 1U && gpu->dcs_match_mapped) {
            std::uint32_t valid{};
            std::memcpy(&valid, gpu->dcs_match_mapped + 3, sizeof(valid));
            trace_event("DLSS-NR brightness match view=%llu gain=%.4f,%.4f,%.4f valid=%u (10 evaluations ago)",
                static_cast<unsigned long long>(frame.view_id), gpu->dcs_match_mapped[0], gpu->dcs_match_mapped[1],
                gpu->dcs_match_mapped[2], valid);
        }
    } else if (gpu->dcs_match_mode != 0U) {
        trace_event("DLSS-NR brightness match off view=%llu", static_cast<unsigned long long>(frame.view_id));
        gpu->dcs_match_mode = 0U;
    }
    dispatch_codec(
        frame,
        *gpu,
        gpu->decode_pipeline,''')
# Fixture: the brightness match on WARP and the hardware GPU (dcs_nr_codec_tests.cpp, run_match_tests).

# DLSS 5 colour of bright pixels (DCS Control; the colour half of upstream f94ec4d9). DLSS 5 sees the scene clipped at
# paper white. The decode put the clipped part back by scaling the model's colour to the scene's luminance, so a bright
# saturated colour came back pale even where the model changed nothing: (4, 1, 0.5) became (1.66, 1.66, 0.83). Now it
# keeps the original and carries over what the model changed, per channel: added where the scene is at or above the
# proxy (upstream's form), as a ratio where it is below. The two are equal at working scale 1 on unclipped pixels.
# Upstream adds everywhere: below scale 1 the proxy is a blurred copy, so a dark pixel beside a bright one gets the
# bright one's change (dark fringes, negative colours); the ratio keeps the change in proportion, never below 0.
replace(nr_codec, '''    float original_y = Luminance(original);
    float proxy_y = Luminance(proxy);
    float neural_y = Luminance(neural);
    float ratio;
    if (original_y < proxy_y) {
        ratio = proxy_y > 0.0 ? original_y / proxy_y : 0.0;
    } else {
        float new_y = neural_y + max(0.0, original_y - proxy_y);
        ratio = neural_y > 0.0 ? new_y / neural_y : 0.0;
    }
    return lerp(original, max(neural * ratio, 0.0), TransferStrength);
''', '''    // DCS Control: the original with the model's change, per channel, so a colour above paper white keeps its hue.
    const float3 below = neural * (original / max(proxy, 1.0e-20));  // proxy > original >= 0
    const float3 above = neural + (original - proxy);
    return lerp(original, original < proxy ? below : above, TransferStrength);
''')

# The game's exposure for DLSS 5 (DCS Control; the exposure half of upstream f94ec4d9, for the D3D11 transport), key
# NrGameExposure, default 1. The model takes a display picture, and paper white was a constant in DCS's scene-linear
# colour: at dusk and at night it got a nearly black one. Paper white now follows DCS's exposure texture (why and how:
# dcs_nr_exposure.hpp): one GPU buffer for all views (root UAV u3), a one-group pass (ExposureMain) before the first
# encode of a frame, and the encode, the brightness match and the decode of a frame read the same value. Off, or without
# an exposure, every pass writes the same bits as before. The transport copies the texture for DLSS 5 whatever DLSS's
# auto exposure does (dcs_transport_exposure.inc; DLSS itself gets what it got before).
shutil.copyfile(root / 'patches/cheeky/dcs_nr_exposure.hpp', source / 'src/dcs_nr_exposure.hpp')
shutil.copyfile(root / 'patches/cheeky/dcs_nr_exposure.inc', source / 'src/dcs_nr_exposure.inc')
replace(nr_codec, '''        float mask_bounds[4][4];
    };
    static_assert(sizeof(CodecConstants) == 40U * sizeof(std::uint32_t));
''', '''        float mask_bounds[4][4];
        float exposure_multiplier;  // DCS Control: pre-exposure / exposure scale
        std::uint32_t exposure_flags, exposure_padding[2];  // DCS Control: dcs_nr_exposure.hpp
    };
    static_assert(sizeof(CodecConstants) == 44U * sizeof(std::uint32_t));
''')
replace(nr_codec, '''RWByteAddressBuffer MatchState : register(u2);
''', '''RWByteAddressBuffer MatchState : register(u2);
// DCS Control: the game's exposure (ExposureMain writes it, the others read it): word 0 the factor on paper white,
// word 1 = 1 once valid; byte 512 on the exposure texel as the game wrote it. A new buffer is zero (not valid).
RWByteAddressBuffer ExposureState : register(u3);
''')
replace(nr_codec, '''    float4 MaskBounds[4];
};
''', '''    float4 MaskBounds[4];
    float ExposureMultiplier;  // DCS Control: pre-exposure / exposure scale
    uint ExposureFlags;        // DCS Control: bit 0 use the exposure; ExposureMain: 1 texel copied, 2 16-bit, 3 snap
    uint2 ExposurePadding;
};
''')
replace(nr_codec, '''float3 UpgradeToneMap(''', '''// DCS Control: paper white in the units of the game's colour, the same in every pass of a frame.
float DcsPaperWhite() {
    const float white = max(PaperWhiteScale, 0.0001);
    if ((ExposureFlags & 1U) == 0U) return white;
    const uint2 state = ExposureState.Load2(0);
    return state.y == 1U ? white * asfloat(state.x) : white;
}

float3 UpgradeToneMap(''')
replace(nr_codec, '''    const float3 original = max(original_rgb / max(PaperWhiteScale, 0.0001), 0.0);
    const float3 upgraded = UpgradeToneMap(original, SrgbDecode(proxy_rgb), SrgbDecode(neural_rgb));
    return max(lerp(original, upgraded, ColorStrength) * PaperWhiteScale, 0.0);
''', '''    const float white = DcsPaperWhite();
    const float3 original = max(original_rgb / white, 0.0);
    const float3 upgraded = UpgradeToneMap(original, SrgbDecode(proxy_rgb), SrgbDecode(neural_rgb));
    return max(lerp(original, upgraded, ColorStrength) * white, 0.0);
''')
replace(nr_codec, '''    const float epsilon = 0.002 * (HdrMode != 0 ? max(PaperWhiteScale, 0.0001) : 1.0);
''', '''    const float epsilon = 0.002 * (HdrMode != 0 ? DcsPaperWhite() : 1.0);
''')
replace(nr_codec, '''            proxy_source.rgb / max(PaperWhiteScale, 0.0001),
''', '''            proxy_source.rgb / DcsPaperWhite(),
''')
replace(nr_codec, '''[numthreads(16, 16, 1)]
void EncodeMain(''', '''static const float DcsExposureGlide = 1.02;  // the largest change per frame

// One thread, once a frame before the first encode.
[numthreads(1, 1, 1)]
void ExposureMain() {
    const uint2 state = ExposureState.Load2(0);
    const uint texel = ExposureState.Load(512);
    const float exposure = (ExposureFlags & 4U) != 0U ? f16tof32(texel & 0xFFFFU) : asfloat(texel);
    const bool usable = (ExposureFlags & 2U) != 0U && (asuint(exposure) & 0x7F800000U) != 0x7F800000U && exposure > 0.0;
    const bool snap = (ExposureFlags & 8U) != 0U || state.y != 1U;
    if (!usable) {
        if (snap) ExposureState.Store2(0, uint2(0U, 0U));
        return;
    }
    const float target = clamp(ExposureMultiplier / exposure, 1.0 / 1024.0, 1024.0);
    const float last = asfloat(state.x);
    ExposureState.Store2(0, uint2(asuint(snap ? target : clamp(target, last / DcsExposureGlide, last * DcsExposureGlide)), 1U));
}

[numthreads(16, 16, 1)]
void EncodeMain(''')
replace('scripts/build-d3d-shaders.py', '''    ("nr_match", "src/nr_codec_shader.hpp", "nr_codec_shader", "MatchMain", "cs_5_1", 3),
''', '''    ("nr_match", "src/nr_codec_shader.hpp", "nr_codec_shader", "MatchMain", "cs_5_1", 3),
    ("nr_exposure", "src/nr_codec_shader.hpp", "nr_codec_shader", "ExposureMain", "cs_5_1", 3),
''')
replace('src/dlss_nr.hpp', '''    std::uint32_t view_output_base_x{}, view_output_base_y{}; // Retained when Before NR switches color to input space.
''', '''    std::uint32_t view_output_base_x{}, view_output_base_y{}; // Retained when Before NR switches color to input space.
    // DCS Control (NrGameExposure): the game's exposure texture, in NON_PIXEL_SHADER_RESOURCE, and its pre-exposure
    // divided by its exposure scale. Read on the D3D11 transport's route only.
    ID3D12Resource* dcs_exposure{};
    float dcs_exposure_multiplier{1.0F};
''')
replace(nr, '#include "nr_codec_shader.hpp"\n', '#include "nr_codec_shader.hpp"\n#include "dcs_nr_exposure.hpp"\n')
replace(nr, '#include <deque>\n#include <mutex>\n', '#include <deque>\n#include <memory>\n#include <mutex>\n')
replace(nr, '''    std::uint32_t dcs_match_mode{};
''', '''    std::uint32_t dcs_match_mode{};
    std::shared_ptr<cheeky::dcsvr::DcsNrExposure> dcs_exposure;  // DCS Control: the game's exposure, all views' one
    ID3D12PipelineState* dcs_exposure_pipeline{};
    float dcs_exposure_multiplier{1.0F};
    std::uint32_t dcs_exposure_flags{};  // of the evaluation being recorded
''')
replace(nr, '''std::deque<ViewState> views;
''', '''std::deque<ViewState> views;
std::weak_ptr<cheeky::dcsvr::DcsNrExposure> dcs_nr_exposure_shared;  // DCS Control: under nr_mutex
void dcs_attach_nr_exposure(ID3D12Device* device, GpuResources& gpu) noexcept;
''')
replace(nr, '''    release(gpu.dcs_match_pipeline);
''', '''    release(gpu.dcs_match_pipeline);
    release(gpu.dcs_exposure_pipeline);
''')
replace(nr, '''        device->CreateUnorderedAccessView(gpu.dcs_match_state, nullptr, &state_uav, cpu);
    }
''', '''        device->CreateUnorderedAccessView(gpu.dcs_match_state, nullptr, &state_uav, cpu);
        if (!gpu.border_only) dcs_attach_nr_exposure(device, gpu); // DCS Control
    }
''')
replace(nr, '''            if (shared->dcs_match_pipeline) { gpu.dcs_match_pipeline = shared->dcs_match_pipeline; gpu.dcs_match_pipeline->AddRef(); }
''', '''            if (shared->dcs_match_pipeline) { gpu.dcs_match_pipeline = shared->dcs_match_pipeline; gpu.dcs_match_pipeline->AddRef(); }
            if (shared->dcs_exposure_pipeline) { gpu.dcs_exposure_pipeline = shared->dcs_exposure_pipeline; gpu.dcs_exposure_pipeline->AddRef(); }
''')
replace(nr, '    D3D12_ROOT_PARAMETER root_parameters[3]{};\n', '    D3D12_ROOT_PARAMETER root_parameters[4]{};\n')
replace(nr, '''    root_parameters[2].Constants.Num32BitValues = 40U;
''', '''    root_parameters[2].Constants.Num32BitValues = 44U;
    root_parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV; // DCS Control: u3 = the game's exposure
    root_parameters[3].Descriptor.ShaderRegister = 3U;
''')
replace(nr, '    root_desc.NumParameters = 3U;\n    root_desc.pParameters = root_parameters;\n',
    '    root_desc.NumParameters = 4U;\n    root_desc.pParameters = root_parameters;\n')
replace(nr, '''        if (FAILED(result)) return fail("CreateComputePipelineState(brightness match)", result);
''', '''        if (FAILED(result)) return fail("CreateComputePipelineState(brightness match)", result);
        pipeline.CS = {d3d_shaders::nr_exposure.data, d3d_shaders::nr_exposure.size};
        result = device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&gpu.dcs_exposure_pipeline));
        if (FAILED(result)) return fail("CreateComputePipelineState(exposure)", result);
''')
replace(nr, '''    constants.padding[1] = dcs_match_flags;                               // DCS Control: MatchFlags
    frame.command_list->SetComputeRoot32BitConstants(2U, 40U, &constants, 0U);
''', '''    constants.padding[1] = dcs_match_flags;                               // DCS Control: MatchFlags
    constants.exposure_multiplier = gpu.dcs_exposure_multiplier;          // DCS Control: the game's exposure
    constants.exposure_flags = gpu.dcs_exposure_flags;
    frame.command_list->SetComputeRoot32BitConstants(2U, 44U, &constants, 0U);
    // Always bound: without an exposure the flags keep the passes from reading it.
    if (auto* const dcs_state = gpu.dcs_exposure ? gpu.dcs_exposure->state.Get() : gpu.dcs_match_state)
        frame.command_list->SetComputeRootUnorderedAccessView(3U, dcs_state->GetGPUVirtualAddress());
''')
replace(nr, '''// Resolve NR independently of SR: changing NR dimensions must not resize the
''', '''#include "dcs_nr_exposure.inc"

// Resolve NR independently of SR: changing NR dimensions must not resize the
''')
replace(nr, '''    dispatch_codec(
        frame,
        *gpu,
        gpu->encode_pipeline,''', '''    // DCS Control: the game's exposure for this evaluation's passes.
    dcs_begin_nr_exposure(frame, *gpu, settings, codec_region, frame.reset || !view.was_enabled);
    dispatch_codec(
        frame,
        *gpu,
        gpu->encode_pipeline,''')
replace(nr, '''    if (!ngx_succeeded(result)) {
        transition(
            frame.command_list,
            gpu->original_output,''', '''    if (!ngx_succeeded(result)) {
        dcs_finish_nr_exposure(frame, *gpu); // DCS Control
        transition(
            frame.command_list,
            gpu->original_output,''')
replace(nr, '''        gpu->decode_pipeline,
        1U,
        6U,
        settings,
        codec_region
    );
''', '''        gpu->decode_pipeline,
        1U,
        6U,
        settings,
        codec_region
    );
    dcs_finish_nr_exposure(frame, *gpu); // DCS Control
''')
# Turning the key on or off changes the model's picture at once: its history starts afresh, as with NrPaperWhiteScale.
replace('src/nr_parameters.hpp', '''    append(settings.nr_ui_correction ? 1U : 0U);
    append(settings.nr_depth_convention);
''', '''    append(settings.nr_ui_correction ? 1U : 0U);
    append(settings.nr_depth_convention);
    append(settings.nr_game_exposure ? 1U : 0U); // DCS Control
''')
# Settings: NrGameExposure 0/1, read per evaluation (a live key). At its default (on) it is written to the ini only when
# the ini already has it.
replace('src/settings.hpp', '''    // DCS Control: DLSS 5 brightness match (0 off, 1 brightness, 2 brightness per colour channel).
    std::uint32_t nr_brightness_match{};
''', '''    // DCS Control: DLSS 5 brightness match (0 off, 1 brightness, 2 brightness per colour channel).
    std::uint32_t nr_brightness_match{};
    // DCS Control: DLSS 5 sees the scene with the game's exposure (dcs_nr_exposure.hpp).
    bool nr_game_exposure{true};
''')
replace('src/settings.cpp', '''std::atomic<std::uint32_t> nr_brightness_match{};  // DCS Control
''', '''std::atomic<std::uint32_t> nr_brightness_match{};  // DCS Control
std::atomic<bool> nr_game_exposure{true};  // DCS Control
''')
replace('src/settings.cpp', '''    settings.nr_brightness_match = nr_brightness_match.load(std::memory_order_acquire);
''', '''    settings.nr_brightness_match = nr_brightness_match.load(std::memory_order_acquire);
    settings.nr_game_exposure = nr_game_exposure.load(std::memory_order_acquire);
''')
replace('src/settings.cpp', '''    nr_brightness_match.store((std::min)(settings.nr_brightness_match, 2U), std::memory_order_release);
''', '''    nr_brightness_match.store((std::min)(settings.nr_brightness_match, 2U), std::memory_order_release);
    nr_game_exposure.store(settings.nr_game_exposure, std::memory_order_release);
''')
replace('uevr/settings_fields.inc', '''CHEEKY_SETTING("NrBrightnessMatch", nr_brightness_match)
''', '''CHEEKY_SETTING("NrBrightnessMatch", nr_brightness_match)
CHEEKY_SETTING("NrGameExposure", nr_game_exposure)
''')
replace('src/addon.cpp', '''    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    ));
''', '''    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    ));
    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "NrGameExposure",
        settings.nr_game_exposure
    ));
''')
replace('src/addon.cpp', '''    reshade::set_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    );
''', '''    reshade::set_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    );
    if (bool stored{}; !settings.nr_game_exposure || reshade::get_config_value(
            nullptr, config_section, "NrGameExposure", stored))
        reshade::set_config_value(
            nullptr, config_section, "NrGameExposure",
            settings.nr_game_exposure
        );
''')
replace('src/support_report.cpp', '''    out << "nr_brightness_match=" << s.nr_brightness_match << '\\n';
''', '''    out << "nr_brightness_match=" << s.nr_brightness_match << '\\n';
    out << "nr_game_exposure=" << s.nr_game_exposure << '\\n';
''')

# Log rotation (dcs_log_roll.hpp): the crash log took no line after 8 MiB, ever (a fault storm of one session hid
# every later real crash); the first write of each process now rolls one above 1 MiB to .prev.log and writes a header
# line (time, pid, exe). The runtime logs (-Standalone.log, -Host.log) roll above 8 MiB at runtime start. Tests in
# dcs_status_tests.inc (dcs_log_roll_test).
shutil.copyfile(root / 'patches/cheeky/dcs_log_roll.hpp', source / 'src/dcs_log_roll.hpp')
replace('tests/openxr_calibration_tests.cpp', '#include "../src/dcs_status_block.hpp"\n', '#include "../src/dcs_status_block.hpp"\n#include "../src/dcs_log_roll.hpp"\n#include <filesystem>\n#include <fstream>\n')
replace('src/hooks.cpp', '#include "vulkan_observer.hpp"\n', '#include "vulkan_observer.hpp"\n#include "dcs_log_roll.hpp"\n')
replace('src/hooks.cpp', '''    OutputDebugStringA(buffer);
    if (hook_debug_crash_log_path[0] == L'\\0') return;
''', '''    OutputDebugStringA(buffer);
    if (hook_debug_crash_log_path[0] == L'\\0') return;
    // DCS VR Control: the first write of this process rolls a full log to .prev.log and starts with a header line.
    static std::atomic<bool> dcs_crash_log_started{};
    const bool dcs_first_write = !dcs_crash_log_started.exchange(true, std::memory_order_relaxed);
    if (dcs_first_write)
        static_cast<void>(cheeky::dcsvr::dcs_roll_log_above(hook_debug_crash_log_path, cheeky::dcsvr::dcs_crash_log_roll_bytes));
''')
replace('src/hooks.cpp', '''    if (GetFileSizeEx(file, &existing) && existing.QuadPart >= 8LL*1024*1024) { CloseHandle(file); return; }
    DWORD written{};
''', '''    if (GetFileSizeEx(file, &existing) && existing.QuadPart >= 8LL*1024*1024) { CloseHandle(file); return; }
    DWORD written{};
    if (dcs_first_write) {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        wchar_t exe[MAX_PATH]{};
        static_cast<void>(GetModuleFileNameW(nullptr, exe, MAX_PATH));
        char header[256]{};
        const auto header_length = cheeky::dcsvr::dcs_crash_log_header(header, sizeof(header), now, GetCurrentProcessId(), exe);
        if (header_length) static_cast<void>(WriteFile(file, header, static_cast<DWORD>(header_length), &written, nullptr));
    }
''')
replace('uevr/runtime.cpp', '''            s.log = CreateFileW((s.directory / runtime_log_filename(s.host)).c_str(), FILE_APPEND_DATA,''', '''            // DCS VR Control: a runtime log above 8 MiB is rolled to .prev.log first (dcs_log_roll.hpp).
            static_cast<void>(cheeky::dcsvr::dcs_roll_log_above((s.directory / runtime_log_filename(s.host)).c_str(),
                cheeky::dcsvr::dcs_runtime_log_roll_bytes));
            s.log = CreateFileW((s.directory / runtime_log_filename(s.host)).c_str(), FILE_APPEND_DATA,''')
replace('uevr/runtime.cpp', '#include "dcs_live_reload.hpp"\n', '#include "dcs_live_reload.hpp"\n#include "../src/dcs_log_roll.hpp"\n')
replace('standalone/host.cpp', '#include "dcs_nr_hotkey.hpp"\n', '#include "dcs_nr_hotkey.hpp"\n#include "../src/dcs_log_roll.hpp"\n')
# The runtime snapshot says when DLSS 5 stopped for the session (dcs_nr_failure_latch.hpp): the in-game key then logs
# "DLSS-NR hotkey ignored: DLSS 5 stopped ..." instead of flipping NrEnabled with no effect (dcs_nr_hotkey.hpp).
replace('uevr/runtime.cpp', '#include "../src/dcs_log_roll.hpp"\n', '#include "../src/dcs_log_roll.hpp"\n#include "dcs_nr_failure_latch.hpp"\n')
replace('uevr/runtime.cpp', '''        << ",\\"processing\\":" << current_settings().enabled\n''',
    '''        << ",\\"processing\\":" << current_settings().enabled\n        << ",\\"DcsNrLatched\\":" << dcs_nr_failure_latch().active()\n''')
replace('standalone/host.cpp', '''        if (host_log==INVALID_HANDLE_VALUE) host_log=CreateFileW((directory/L"CheekyFoveatedDLSS-Host.log").c_str(),FILE_APPEND_DATA,''', '''        // DCS VR Control: a host log above 8 MiB is rolled to .prev.log first (dcs_log_roll.hpp).
        if (host_log==INVALID_HANDLE_VALUE) static_cast<void>(cheeky::dcsvr::dcs_roll_log_above(
            (directory/L"CheekyFoveatedDLSS-Host.log").c_str(),cheeky::dcsvr::dcs_runtime_log_roll_bytes));
        if (host_log==INVALID_HANDLE_VALUE) host_log=CreateFileW((directory/L"CheekyFoveatedDLSS-Host.log").c_str(),FILE_APPEND_DATA,''')

# The game's exposure on the D3D11 -> D3D12 transport (2026-12-07, final audit O_DLSS_MASKS §4; CHEEKY_EXPOSURE.md).
# Upstream gave the private D3D12 feature ExposureTexture = null and wrote the pre-exposure under "Pre.Exposure" /
# "Exposure.Scale", names NGX never reads ("DLSS.Pre.Exposure" / "DLSS.Exposure.Scale"). With DLSS auto exposure off
# DLSS saw DCS's night scene unexposed. Now, with auto exposure off only, the game's exposure texture is copied into a
# shared texture like the other inputs and passed with the game's pre-exposure and scale; with auto exposure on the
# private parameter block gets exactly what it got before (dcs_transport_exposure.inc), and so it does without bundled
# Quad Views whatever the option: those profiles ran the released runtime. DLSS 5 gets the copy in every case
# (NrGameExposure, below). One log line per view when that changes: "DCS transport exposure view=...". Fixtures:
# --transport-dcs-exposure and, with Quad Views, --transport-dcs-exposure-focus (dcs_transport_exposure_tests.inc).
shutil.copyfile(root / 'patches/cheeky/dcs_transport_exposure.inc', source / 'src/dcs_transport_exposure.inc')
replace(transport, '#include "dcs_vram_probe.hpp"\n', '#include "dcs_vram_probe.hpp"\n#include "dcs_quad_focus_env.hpp"\n')
replace(transport, '''    SharedTexture nr_motion_vectors;
    bool native_sr{};''', '''    SharedTexture nr_motion_vectors;
    SharedTexture dcs_exposure; // DCS Control: the game's ExposureTexture (auto exposure off, or for DLSS 5).
    bool native_sr{};''')
replace(transport, '''    release_shared_texture(textures.nr_color);
    textures = {};''', '''    release_shared_texture(textures.nr_color);
    release_shared_texture(textures.dcs_exposure);
    textures = {};''')
replace(transport, '''    TransportTextures textures{};
    bool unordered{};
};''', '''    TransportTextures textures{};
    bool unordered{};
    // DCS Control: the last exposure state logged for this view (dcs_transport_exposure.inc).
    std::uint64_t dcs_exposure_logged{~0ULL};
    float dcs_exposure_logged_pre{-1.0F}, dcs_exposure_logged_scale{-1.0F};
};''')
replace(transport, '''    bool format_support_logged{};
''', '''    bool format_support_logged{};
    bool dcs_exposure_named{}; // DCS Control: DLSS.Pre.Exposure / DLSS.Exposure.Scale written to ngx_parameters.
''')
replace(transport, '''void mirror_transport_parameters(
''', '''#include "dcs_transport_exposure.inc"

void mirror_transport_parameters(
''')
replace(transport, '''    contract.pre_exposure = get_float(parameters, "Pre.Exposure", 1.0F);
    contract.exposure_scale = get_float(parameters, "Exposure.Scale", 1.0F);''', '''    // DCS Control: the NGX names (DLSS.*); upstream read only the unprefixed ones, so the values were always 1.
    contract.pre_exposure = dcs_exposure_float(parameters, "DLSS.Pre.Exposure", "Pre.Exposure");
    contract.exposure_scale = dcs_exposure_float(parameters, "DLSS.Exposure.Scale", "Exposure.Scale");''')
replace(transport, '''    if (!native_sr) { // The game's own DLSS reads its inputs directly.
''', '''    // DCS Control: the game's exposure, for DLSS (auto exposure off) and for DLSS 5 (NrGameExposure).
    ID3D12Resource* dcs_exposure12{};
    const bool dcs_nr_exposure = settings.nr_enabled && settings.nr_game_exposure && !settings.dcs_nr_suppressed;
    if (!native_sr) { // The game's own DLSS reads its inputs directly.
''')
replace(transport, '''        0U, 0U, 0U, motion, 0U, &mv_box);
    }
''', '''        0U, 0U, 0U, motion, 0U, &mv_box);
    }
    if (!native_sr || dcs_nr_exposure) dcs_exposure12 = dcs_copy_transport_exposure(
        *device, *view, context, parameters, contract, !native_sr, dcs_nr_exposure);
''')
replace(transport, '''        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

    // measure_dlss is decided''', '''        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    // measure_dlss is decided''')
replace(transport, '''        mirror_transport_parameters(
            device->ngx_parameters,
            parameters,
            contract
        );
''', '''        mirror_transport_parameters(
            device->ngx_parameters,
            parameters,
            contract
        );
        dcs_mirror_transport_exposure(*device, contract, dcs_exposure12);
''')
replace(transport, '''    inputs.output = textures.output.resource12;
    mirror_transport_parameters(device->ngx_parameters, parameters, contract);
''', '''    inputs.output = textures.output.resource12;
    inputs.exposure = dcs_sr_exposure(contract, dcs_exposure12);
    mirror_transport_parameters(device->ngx_parameters, parameters, contract);
    dcs_mirror_transport_exposure(*device, contract, dcs_exposure12);
''')
replace(transport, '''    if (FAILED(device->command_list12->Close())) {
        release(context4);
        return reject_transport(D3D11TransportStatus::synchronization_failed);
    }
    // lists is declared''', '''    if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (FAILED(device->command_list12->Close())) {
        release(context4);
        return reject_transport(D3D11TransportStatus::synchronization_failed);
    }
    // lists is declared''')
# DLSS 5's half (NrGameExposure): the same texture, for the evaluation before and the one after upscaling.
replace(transport, '''        nr_frame.processing_width = render_width;
        nr_frame.processing_height = render_height;
''', '''        nr_frame.processing_width = render_width;
        nr_frame.processing_height = render_height;
        nr_frame.dcs_exposure = dcs_exposure12; // DCS Control
        nr_frame.dcs_exposure_multiplier = dcs_nr_exposure_multiplier(contract);
''')
replace(transport, '''            nr_attempt.attempted = true;
            nr_succeeded = evaluate_dlss_nr(nr_frame, nr_settings);
''', '''            nr_attempt.attempted = true;
            nr_frame.dcs_exposure = dcs_exposure12; // DCS Control
            nr_frame.dcs_exposure_multiplier = dcs_nr_exposure_multiplier(contract);
            if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
                D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            nr_succeeded = evaluate_dlss_nr(nr_frame, nr_settings);
            if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
''')
shutil.copyfile(root / 'patches/cheeky/dcs_transport_exposure_tests.inc', source / 'tests/dcs_transport_exposure_tests.inc')
replace('tests/runtime_host_tests.cpp', '#include "dcs_live_reload_host_tests.inc"\n',
    '#include "dcs_live_reload_host_tests.inc"\n#include "dcs_transport_exposure_tests.inc"\n')
replace('tests/runtime_host_tests.cpp', '''            else if (arg == "--transport-dcs-deferred-transport-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 4; }
''', '''            else if (arg == "--transport-dcs-deferred-transport-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 4; }
            else if (arg == "--transport-dcs-exposure-focus") transport = dx11 = dcs_exposure_mode = dcs_exposure_focus = true;
            else if (arg == "--transport-dcs-exposure") {
                transport = dx11 = dcs_exposure_mode = true;
                // The transport worker takes over at once (its warm-start gate has its own fixture).
                SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_WARM_FRAMES", L"0");
                SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_WARM_MS", L"0");
                if (ComPtr<ID3D12Debug> debug; SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
            }
''')
replace('tests/runtime_host_tests.cpp', '''        if (dcs_deferred_mode && dcs_deferred_scenario == 4) {''', '''        if (dcs_exposure_mode) { // DCS Control: the game's exposure on the transport (dcs_transport_exposure.inc)
            verify_dcs_transport_exposure(command, attachment, get, device11.Get(), context11.Get(), fake_ngx,
                directory / "CheekyFoveatedDLSS-Standalone.log", bin);
            detach(attachment);
            puts(dcs_exposure_focus
                ? "PASS: DCS transport exposure: auto exposure off passes the game's texture and DLSS.Pre.Exposure, on passes exactly what upstream did"
                : "PASS: DCS transport exposure without Quad Views: DLSS gets exactly what upstream gave it, DLSS 5 the game's exposure");
            return 0;
        }
        if (dcs_deferred_mode && dcs_deferred_scenario == 4) {''')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredTransportFail COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-transport-fail)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredTransportFail COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-transport-fail)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsExposure COMMAND CheekyRuntimeHostTests --transport-dcs-exposure)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsExposureFocus COMMAND CheekyRuntimeHostTests --transport-dcs-exposure-focus)
''')

# P1 (final audit P_EFFICIENCY, 2026-12-07): the interception worker rescanned every loaded module every 250 ms for the
# whole session (~2.8 % of a core in DCS, the loader lock thousands of times a second). The hooks depend only on the
# loaded modules and Cheeky already counts DLL loads/unloads (LdrRegisterDllNotification): scan on every tick for 20 s
# after start and for 5 s after any load or unload, otherwise every 10 s; every tick as before when the notification
# is not registered (dcs_hook_scan_policy.hpp). The OpenVR poll and the loader event drain keep their cadence.
# LibOVR's search (poll_libovr_hooks: every loaded module asked for LibOVR's exports once a second for the whole session,
# on every headset without LibOVR) runs under the same policy, still at most once a second (upstream bda3c6d9 and 84a418fd
# skip it while the module list is the same). What follows once LibOVR is found keeps its cadence.
# Tests: dcs_hook_scan_policy_test (--dcs-status); the late-load runtime host fixtures (OTA, deferred) end to end;
# --libovr-idle: no search while nothing loads, and a LibOVR loaded then is hooked within a second or two.
shutil.copyfile(root / 'patches/cheeky/dcs_hook_scan_policy.hpp', source / 'src/dcs_hook_scan_policy.hpp')
replace(hooks, '#include "dcs_log_roll.hpp"\n', '#include "dcs_log_roll.hpp"\n#include "dcs_hook_scan_policy.hpp"\n')
replace(hooks, '''    std::uint32_t worker_tick{};
''', '''    std::uint32_t worker_tick{};
    cheeky::dcsvr::DcsHookScanPolicy dcs_scan_policy{}; // DCS Control (P1): module rescans only when needed.
''')
replace(hooks, '''        poll_libovr_hooks();
''', '''        const bool dcs_scan = dcs_scan_policy.due(hook_debug_loader_cookie.load(std::memory_order_acquire) != nullptr,
            hook_debug_loader_event_sequence.load(std::memory_order_acquire), GetTickCount64());
        poll_libovr_hooks(dcs_scan);
''')
libovr = source / 'src/libovr_gaze.cpp'
replace('src/libovr_gaze.hpp', '''void poll_libovr_hooks() noexcept;
''', '''// DCS Control (P1): search = false leaves out the search for a runtime that is not found yet.
void poll_libovr_hooks(bool search) noexcept;
''')
replace(libovr, 'ULONGLONG next_scan{};\n', 'ULONGLONG next_scan{};\nstd::atomic<unsigned long long> module_searches{}; // DCS Control (P1), in the snapshot\n')
replace(libovr, 'void poll_libovr_hooks() noexcept {', 'void poll_libovr_hooks(const bool search) noexcept {')
replace(libovr, '''            if (now < next_scan) return;
            next_scan = now + 1000;
''', '''            if (!search || now < next_scan) return;
            next_scan = now + 1000;
            module_searches.fetch_add(1);
''')
replace(libovr, '''    out << ",\\"calibration_pair_deferrals\\":" << calibration_deferrals.load();
''', '''    out << ",\\"module_searches\\":" << module_searches.load();
    out << ",\\"calibration_pair_deferrals\\":" << calibration_deferrals.load();
''')
replace(hooks, '''        if (worker_tick < 20U) trace_event("HOOKDBG worker tick=%u begin tid=%lu", worker_tick, static_cast<unsigned long>(GetCurrentThreadId()));
''', '''        if (worker_tick < 20U) trace_event("HOOKDBG worker tick=%u begin tid=%lu", worker_tick, static_cast<unsigned long>(GetCurrentThreadId()));
        if (!dcs_scan) {
            if (dcs_scan_policy.skipped == 1U || dcs_scan_policy.skipped % 14400U == 0U)
                trace_event("Module rescan idle: no DLL loaded or unloaded (scans=%llu skipped=%llu; safety rescan every %llu s)",
                    static_cast<unsigned long long>(dcs_scan_policy.scans),
                    static_cast<unsigned long long>(dcs_scan_policy.skipped),
                    static_cast<unsigned long long>(cheeky::dcsvr::dcs_hook_scan_safety_ms / 1000U));
            ++worker_tick;
            continue;
        }
''')
replace('tests/openxr_calibration_tests.cpp', '#include "../src/dcs_status_block.hpp"\n',
    '#include "../src/dcs_status_block.hpp"\n#include "../src/dcs_hook_scan_policy.hpp"\n')
replace('tests/openxr_calibration_tests.cpp', '''    try { dcs_status_block_test(); return 0; }''',
    '''    try { dcs_status_block_test(); dcs_hook_scan_policy_test(); return 0; }''')
shutil.copyfile(root / 'patches/cheeky/dcs_efficiency_tests.inc', source / 'tests/dcs_efficiency_tests.inc')
replace('tests/openxr_calibration_tests.cpp', '#include "dcs_status_tests.inc"\n', '#include "dcs_status_tests.inc"\n#include "dcs_efficiency_tests.inc"\n')

# P4 (final audit P_EFFICIENCY, 2026-12-07): DLSS-NR's lifetime tracking created (and destroyed) an ID3D12Fence for
# every recording on every queue, i.e. one per DLSS 5 submission (2 focus views per frame). One fence per queue now
# (process table keyed by queue and device; nothing is called on the queue but GetDevice and Signal, as before), with
# an increasing value: each point signals the next value and is complete when the fence reaches it, as before. A value
# is taken only when its Signal succeeds, so a retried signal never goes backwards. An entry no point uses for 5 s is
# dropped with its fence. If no shared fence can be made, a fence per point (upstream). nr_lifetime_tests.cpp counts
# the fence objects.
lifetime = 'src/dlss_nr_lifetime.cpp'
replace(lifetime, '''namespace cheeky::foveated_dlss {
using Microsoft::WRL::ComPtr;
struct NrRecording {
    struct Point {
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<ID3D12Fence> fence;''', '''namespace cheeky::foveated_dlss {
using Microsoft::WRL::ComPtr;
// DCS Control (P4): one fence per queue; last = the last value signaled on it.
struct NrQueueFence {
    ID3D12CommandQueue* queue{}; // Identity only, never dereferenced: points hold the queue.
    ID3D12Device* device{};      // Identity only: a queue at a reused address on another device gets a new fence.
    ComPtr<ID3D12Fence> fence;
    std::uint64_t last{};
    ULONGLONG used{};
};
static std::atomic<std::uint64_t> nr_fence_objects{};
struct NrRecording {
    struct Point {
        ComPtr<ID3D12CommandQueue> queue;
        std::shared_ptr<NrQueueFence> shared; // DCS Control (P4): null when no shared fence could be made.
        ComPtr<ID3D12Fence> fence;''')
replace(lifetime, '''void signal_point(NrRecording& recording, NrRecording::Point& point, NrSignal submit_signal) {
    if (!point.fence) {
        ComPtr<ID3D12Device> device;
        if (FAILED(point.queue->GetDevice(IID_PPV_ARGS(&device))) ||
            FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&point.fence)))) return;
        ++recording.created;
    }
    if (point.needs_signal && SUCCEEDED(submit_signal(point.queue.Get(), point.fence.Get(), point.value)))
        point.needs_signal = false;
}''', '''// Kept for the process, under calibration12_execution_mutex. Nothing is called on a queue but GetDevice and Signal
// (opaque VR proxies forward only those; nr_observer_tests --opaque-vr). An entry no point uses for 5 s is dropped,
// with its fence: a queue that is gone never keeps its device alive for long. A queue with a pending point cannot be
// destroyed (the point holds it), so a reused address never meets a signal still in flight on the old queue.
std::vector<std::shared_ptr<NrQueueFence>> queue_fences;
std::shared_ptr<NrQueueFence> queue_fence(ID3D12CommandQueue* queue) {
    ComPtr<ID3D12Device> device;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device)))) return {};
    const auto now = GetTickCount64();
    std::erase_if(queue_fences, [&](const std::shared_ptr<NrQueueFence>& entry) {
        return entry.use_count() == 1 && (entry->queue == queue ? entry->device != device.Get() : now - entry->used > 5000U);
    });
    for (const auto& entry : queue_fences) {
        if (entry->queue != queue || entry->device != device.Get()) continue;
        entry->used = now;
        return entry;
    }
    auto created = std::make_shared<NrQueueFence>();
    if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&created->fence)))) return {};
    ++nr_fence_objects;
    created->queue = queue;
    created->device = device.Get();
    created->used = now;
    queue_fences.push_back(created);
    return created;
}
void signal_point(NrRecording& recording, NrRecording::Point& point, NrSignal submit_signal) {
    if (!point.fence) {
        if (auto shared = queue_fence(point.queue.Get())) {
            point.fence = shared->fence;
            point.shared = std::move(shared);
        } else {
            ComPtr<ID3D12Device> device;
            if (FAILED(point.queue->GetDevice(IID_PPV_ARGS(&device))) ||
                FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&point.fence)))) return;
            ++nr_fence_objects;
        }
        ++recording.created;
    }
    if (!point.needs_signal) return;
    // The next value on this fence: above every value already signaled on it, so the fence never goes backwards and
    // reaching it means this execution (and everything before it on the queue) completed.
    const auto value = (point.shared ? point.shared->last : point.value) + 1U;
    if (SUCCEEDED(submit_signal(point.queue.Get(), point.fence.Get(), value))) {
        if (point.shared) point.shared->last = value;
        point.value = value;
        point.needs_signal = false;
    }
}''')
replace(lifetime, '''    ++found->value;
    found->needs_signal = true;''', '''    found->needs_signal = true; // DCS Control (P4): signal_point takes the value.''')
replace(lifetime, '''std::uint64_t NrLifetime::fences_created() const noexcept {''', '''std::uint64_t dlss_nr_fence_objects_created() noexcept { return nr_fence_objects.load(); }
std::uint64_t NrLifetime::fences_created() const noexcept {''')
replace('src/dlss_nr_lifetime.hpp', '''// Resources belong to recordings''', '''// DCS Control (P4): ID3D12Fence objects created for the lifetime tracking so far (one per queue).
std::uint64_t dlss_nr_fence_objects_created() noexcept;

// Resources belong to recordings''')
replace('tests/nr_lifetime_tests.cpp', '''        Gpu gpu;
''', '''        Gpu gpu;
        const auto fences0 = dlss_nr_fence_objects_created(); // DCS Control (P4)
''')
replace('tests/nr_lifetime_tests.cpp', '''        // A cached feature owns a snapshot of past recordings.''', '''        // DCS Control (P4): 2000 fence points on one queue, one fence object.
        require(dlss_nr_fence_objects_created() == fences0 + 1U, "One fence per queue, not one per submission");
        // A cached feature owns a snapshot of past recordings.''')
replace('tests/nr_lifetime_tests.cpp', '''        require(replay.fences_created() - replay.fences_released() == 1,
            "Independent queue completion was lost");''', '''        require(replay.fences_created() - replay.fences_released() == 1,
            "Independent queue completion was lost");
        require(dlss_nr_fence_objects_created() == fences0 + 2U, "The second queue has its own fence");''')

# Q_LOAD3D_BURST #1 (final audit, 2026-12-07): the first 3D frame lasted 2.5-3.7 s, ~2 s of it Cheeky making the private
# D3D12 device, NGX Init_Ext and (0.6-0.9 s later) the DLSS-NR runtime on the render thread at the first focus
# evaluation. They are now made when DCS creates the deferred focus feature (mission load, session start;
# dcs_try_defer_d3d11_create -> dcs_transport_prewarm.inc), same objects and calls; any failure leaves the lazy path
# as it was. One line per prewarm and one per device creation with its time and where it happened.
# Q_LOAD3D_BURST #3: DLSS 5 starts 2 s after a deferred focus view's proof is first accepted (SR only until then, the
# same feature and textures): dcs_deferred_nr_warmup in dcs_deferred_feature.inc; DCSVR_NR_WARMUP_MS overrides it.
# Fixture: --transport-dcs-deferred-prewarm (dcs_deferred_tests.inc scenario 5); the other deferred fixtures run with
# the warm-up off.
shutil.copyfile(root / 'patches/cheeky/dcs_transport_prewarm.inc', source / 'src/dcs_transport_prewarm.inc')
replace(hooks, '#include "dcs_hook_scan_policy.hpp"\n', '#include "dcs_hook_scan_policy.hpp"\n#include "dcs_nr_failure_latch.hpp"\n')
replace(transport, '''[[nodiscard]] TransportDevice* find_or_create_device(
''', '''// DCS Control (Q_LOAD3D_BURST #1): where the private device is being made (logged with its time); null = upstream's
// first focus evaluation.
thread_local const char* dcs_device_create_site{};

[[nodiscard]] TransportDevice* find_or_create_device(
''')
replace(transport, '''    TransportDevice created{};
    const double dcs_vram_before = dcs_process_vram_mb();
    const bool dcs_device_created = create_transport_device(device11, ngx, created);
    const double dcs_vram_after = dcs_process_vram_mb();
''', '''    TransportDevice created{};
    LARGE_INTEGER dcs_create_started{}, dcs_create_ended{}, dcs_create_frequency{};
    QueryPerformanceCounter(&dcs_create_started);
    const double dcs_vram_before = dcs_process_vram_mb();
    const bool dcs_device_created = create_transport_device(device11, ngx, created);
    const double dcs_vram_after = dcs_process_vram_mb();
    QueryPerformanceCounter(&dcs_create_ended);
    QueryPerformanceFrequency(&dcs_create_frequency);
    trace_event("Private D3D12 device + NGX init %s in %.1f ms at %s", dcs_device_created ? "made" : "failed",
        dcs_create_frequency.QuadPart ? 1000.0 * static_cast<double>(dcs_create_ended.QuadPart - dcs_create_started.QuadPart) /
            static_cast<double>(dcs_create_frequency.QuadPart) : 0.0,
        dcs_device_create_site ? dcs_device_create_site : "the first focus evaluation (render thread, inside the frame)");
''')
replace(transport, '''}  // namespace

void remember_d3d11_ngx_init(''', '''}  // namespace

#include "dcs_transport_prewarm.inc"

void remember_d3d11_ngx_init(''')
replace('src/d3d11_d3d12_transport.hpp', '''void release_d3d11_d3d12_transport() noexcept;''', '''void release_d3d11_d3d12_transport() noexcept;
// DCS Control (Q_LOAD3D_BURST #1): makes the private D3D12 device and NGX init for DCS's device (and the DLSS-NR
// runtime when with_nr) ahead of the first evaluation. False leaves the lazy path exactly as it was.
bool dcs_prewarm_d3d11_transport(ID3D11DeviceContext* context, const D3D11TransportNgx& ngx, bool with_nr) noexcept;''')
replace('src/dlss_nr.cpp', '''void reset_dlss_nr() noexcept {''', '''// DCS Control (Q_LOAD3D_BURST #1): the DLSS-NR runtime on the transport's private device before the first NR frame;
// the same initialization evaluate_dlss_nr makes lazily, under the same locks.
bool dcs_prewarm_dlss_nr_runtime(ID3D12Device* const device) noexcept {
    AfwPrivateWorkScope private_work;
    std::lock_guard execution_lock(calibration12_execution_mutex());
    std::lock_guard lock(nr_mutex);
    return initialize_runtime(device);
}
void reset_dlss_nr() noexcept {''')
replace('src/dlss_nr.hpp', '''void reset_dlss_nr() noexcept;''', '''void reset_dlss_nr() noexcept;
bool dcs_prewarm_dlss_nr_runtime(ID3D12Device* device) noexcept; // DCS Control (Q_LOAD3D_BURST #1)''')
replace(hooks, '''    const auto settings = current_settings();

    if (!settings.enabled &&
        !(settings.nr_enabled && settings.d3d11_use_d3d12_transport)) {''', '''    const auto settings = current_settings();
    // DCS Control (Q_LOAD3D_BURST #3): a deferred focus view starts DLSS 5 2 s after its proof (SR only until then).
    if (NgxResult warm{}; dcs_deferred_nr_warmup(runtime, context, handle, parameters, settings, warm)) return warm;

    if (!settings.enabled &&
        !(settings.nr_enabled && settings.d3d11_use_d3d12_transport)) {''', count=2)
replace('tests/runtime_host_tests.cpp', '''                SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", L"1");
''', '''                SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", L"1");
                // DCS Control: the DLSS 5 warm-up (dcs_deferred_nr_warmup) only in its own fixture.
                SetEnvironmentVariableW(L"DCSVR_NR_WARMUP_MS", dcs_deferred_scenario == 5 ? L"600" : L"0");
''')
replace('tests/runtime_host_tests.cpp', '''            else if (arg == "--transport-dcs-deferred-transport-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 4; }
''', '''            else if (arg == "--transport-dcs-deferred-transport-fail") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 4; }
            else if (arg == "--transport-dcs-deferred-prewarm") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 5; }
''')
replace('tests/runtime_host_tests.cpp', '''        if (dcs_deferred_mode && dcs_deferred_scenario == 4) {''', '''        if (dcs_deferred_mode && dcs_deferred_scenario == 5) { // DCS Control: Q_LOAD3D_BURST #1 and #3
            verify_dcs_deferred(command, get, attachment, device11.Get(), context11.Get(), fake_ngx,
                directory / "CheekyFoveatedDLSS-Standalone.log", bin, dcs_deferred_scenario);
            detach(attachment);
            puts("PASS: DCS focus create makes the private D3D12 device, NGX init and DLSS-NR runtime; the first frame finds them ready; DLSS 5 starts after the warm-up");
            return 0;
        }
        if (dcs_deferred_mode && dcs_deferred_scenario == 4) {''')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsExposure COMMAND CheekyRuntimeHostTests --transport-dcs-exposure)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsExposure COMMAND CheekyRuntimeHostTests --transport-dcs-exposure)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredPrewarm COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-prewarm)
''')

# GitHub #78: eyes whose images differ in size; fixture --transport-dcs-deferred-uneven (dcs_deferred_tests.inc scenario 8).
replace('tests/runtime_host_tests.cpp', '''            else if (arg == "--transport-dcs-deferred-prewarm") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 5; }
''', '''            else if (arg == "--transport-dcs-deferred-prewarm") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 5; }
            else if (arg == "--transport-dcs-deferred-uneven") { transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 8; }
''')
replace('tests/runtime_host_tests.cpp', '''        if (dcs_deferred_mode && dcs_deferred_scenario == 5) {''', '''        if (dcs_deferred_mode && dcs_deferred_scenario == 8) { // DCS Control: GitHub #78
            verify_dcs_deferred(command, get, attachment, device11.Get(), context11.Get(), fake_ngx,
                directory / "CheekyFoveatedDLSS-Standalone.log", bin, dcs_deferred_scenario);
            detach(attachment);
            puts("PASS: DCS focus views of eyes with different sizes: both proven by size, DLSS 5 at each size, nothing made again, also after a mission change");
            return 0;
        }
        if (dcs_deferred_mode && dcs_deferred_scenario == 5) {''')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredPrewarm COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-prewarm)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredPrewarm COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-prewarm)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredUneven COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-uneven)
''')

# A1 (Fable audit 2026-12-07): DcsTransportWorker=1 runs the private D3D12 part of a transport frame (DLSS 5 and DLSS
# SR NGX evaluation, command list, ExecuteCommandLists) on one Cheeky worker thread instead of DCS's render thread.
# The render thread keeps the D3D11 fence Signal, the copy of DCS's DLSS parameters, the D3D11 Wait and the
# composite; the GPU order is set by the same fence values. Off by default; a live key (read per evaluation). Only
# frames whose composite does not depend on the evaluation's outcome go to the worker (dcs_transport_worker.hpp,
# dcs_worker_route). Every hooked DCS NGX entry point and every transport lock first drains the worker, so NGX and the
# transport state are never used from two threads at once. Log: "DCS transport worker engaged ..." and a line about
# once a second with the frames evaluated off the render thread. Tests: --transport-dcs-worker* fixtures
# (dcs_transport_worker_tests.inc) and dcs_transport_worker_unit_tests (--dcs-status).
shutil.copyfile(root / 'patches/cheeky/dcs_transport_worker.hpp', source / 'src/dcs_transport_worker.hpp')
shutil.copyfile(root / 'patches/cheeky/dcs_transport_worker.inc', source / 'src/dcs_transport_worker.inc')
shutil.copyfile(root / 'patches/cheeky/dcs_transport_worker_branch.inc', source / 'src/dcs_transport_worker_branch.inc')
replace(transport, '#include "dcs_vram_probe.hpp"\n', '#include "dcs_vram_probe.hpp"\n#include "dcs_transport_worker.hpp"\n')
replace(transport, '#include <deque>\n#include <mutex>\n', '#include <deque>\n#include <memory>\n#include <mutex>\n')
replace(transport, '#include "dcs_transport_prewarm.inc"\n', '#include "dcs_transport_prewarm.inc"\n#include "dcs_transport_worker.inc"\n')
replace(transport, '''    D3D12NgxInterceptionScope private_dx12_scope;
    // DCS Control: once DLSS 5 has stopped''', '''    dcs_transport_worker_drain(); // DCS Control (A1): the previous frame's private work has been submitted
    D3D12NgxInterceptionScope private_dx12_scope;
    // DCS Control: once DLSS 5 has stopped''')
replace(transport, '''    if (native_sr) {
        contract.reset = dlss_nr_input_history_reset(''', '''    // DCS Control (A1): this frame's private D3D12 work on the transport worker (dcs_transport_worker.inc).
    const auto dcs_route = cheeky::dcsvr::dcs_worker_route({settings.dcs_transport_worker,
        dcs_worker_latched.load(std::memory_order_acquire), settings.peripheral_dlaa_enabled, settings.nr_enabled,
        settings.dcs_nr_suppressed, nr_before, nr_in_place, settings.eye_independent_coverage});
    const bool dcs_worker_frame = !native_sr && dcs_route == DcsWorkerRoute::worker;
    if (!native_sr && (settings.dcs_transport_worker ||
            dcs_worker_last_route.load(std::memory_order_relaxed) == static_cast<std::uint32_t>(DcsWorkerRoute::worker)))
        dcs_worker_note_route(dcs_route);
    if (native_sr) {
        contract.reset = dlss_nr_input_history_reset(''')
replace(transport, '''    } else {
    const auto ready_value = device->next_fence_value++;''', '''    } else if (dcs_worker_frame) {
#include "dcs_transport_worker_branch.inc"
    } else {
    const auto ready_value = device->next_fence_value++;''')
# Review H2: whether this frame (re)makes the view's textures or slot; such a first frame never goes to the worker.
replace(transport, '''    if (!textures_match) textures.native_sr = native_sr;
    if ((!textures_match || !slot.allocator || !slot.timing_end || (settings.nr_enabled && !slot.nr_allocator)) &&''',
    '''    if (!textures_match) textures.native_sr = native_sr;
    const bool dcs_slot_fresh = !textures_match || !slot.allocator || !slot.timing_end ||
        (settings.nr_enabled && !slot.nr_allocator); // DCS Control (A1 review H2)
    if (dcs_slot_fresh &&''')
replace('src/d3d12_backend.cpp', '''NgxResult evaluate_d3d12_backend(
    ID3D12GraphicsCommandList* const command_list,''', '''// DCS Control (A1 review H2): true when evaluate_d3d12_backend would reuse this view's private feature (no create).
bool dcs_d3d12_feature_ready(const DlssFrameContract& contract, const CropGeometry& crop,
    const NgxParameters* const parameters) noexcept {
    std::lock_guard lock(canonical_views_mutex);
    const auto* const view = find_view(contract.view_id);
    return view != nullptr && view->private_handle != nullptr && view->has_key &&
        same_key(view->key, make_key(contract, crop, parameters));
}

NgxResult evaluate_d3d12_backend(
    ID3D12GraphicsCommandList* const command_list,''')
replace('src/backend.hpp', '''void release_d3d12_view(DlssViewId view_id) noexcept;
''', '''void release_d3d12_view(DlssViewId view_id) noexcept;
// DCS Control (A1 review H2): true when the next evaluate_d3d12_backend of this view reuses its private feature.
[[nodiscard]] bool dcs_d3d12_feature_ready(const DlssFrameContract& contract, const CropGeometry& crop,
    const NgxParameters* parameters) noexcept;
''')
# Start-up stall (2026-12-11): the transport worker's warm-start gate (dcs_transport_worker.hpp, DcsWorkerWarmGate)
# keeps a view on the render thread until its DLSS-NR feature exists, so DLSS 5's feature create (130-690 ms at its
# start) runs there, as with the key off, never on the worker behind a wait of DCS's queue.
replace('src/dlss_nr.cpp', '''void reset_dlss_nr() noexcept {''', '''// DCS Control (start-up stall, transport worker warm-start gate): the view's DLSS-NR feature as an identity, 0 when it
// has none (or its create failed): then its next evaluate_dlss_nr creates it. Under nr_mutex (the caller holds
// transport_mutex with the worker drained, the order the worker's own evaluate_dlss_nr takes them in).
std::uintptr_t dcs_dlss_nr_feature_identity(const DlssViewId view_id) noexcept {
    std::lock_guard lock(nr_mutex);
    for (const auto& view : views)
        if (view.view_id == view_id && !view.retired)
            return view.handle != nullptr && view.has_key && !view.feature_failed
                ? reinterpret_cast<std::uintptr_t>(view.handle) : std::uintptr_t{};
    return std::uintptr_t{};
}
void reset_dlss_nr() noexcept {''')
replace('src/dlss_nr.hpp', '''bool dcs_prewarm_dlss_nr_runtime(ID3D12Device* device) noexcept; // DCS Control (Q_LOAD3D_BURST #1)''',
    '''bool dcs_prewarm_dlss_nr_runtime(ID3D12Device* device) noexcept; // DCS Control (Q_LOAD3D_BURST #1)
// DCS Control (start-up stall): the view's DLSS-NR feature (0: none yet; its next evaluation creates it).
[[nodiscard]] std::uintptr_t dcs_dlss_nr_feature_identity(DlssViewId view_id) noexcept;''')
replace(transport, '''bool release_d3d11_transport_view(const NgxHandle* const game_handle, const std::uint32_t wait_ms) noexcept {
    D3D12NgxInterceptionScope private_dx12_scope;''', '''bool release_d3d11_transport_view(const NgxHandle* const game_handle, const std::uint32_t wait_ms) noexcept {
    dcs_transport_worker_drain(); // DCS Control (A1)
    D3D12NgxInterceptionScope private_dx12_scope;''')
replace(transport, '''void dcs_flush_transport_depth_views() noexcept {
    std::lock_guard lock(transport_mutex);''', '''void dcs_flush_transport_depth_views() noexcept {
    dcs_transport_worker_drain(); // DCS Control (A1)
    std::lock_guard lock(transport_mutex);''')
replace(transport, '''void release_d3d11_d3d12_transport() noexcept {
    D3D12NgxInterceptionScope private_dx12_scope;''', '''void release_d3d11_d3d12_transport() noexcept {
    // DCS Control (A1, review M3): bounded; never waits when the process is exiting or the worker thread is gone.
    if (!dcs_transport_worker_drain_for_release()) return;
    D3D12NgxInterceptionScope private_dx12_scope;''')
replace(transport, ''') noexcept {
    std::lock_guard lock(transport_mutex);
    init_contract.application_id = application_id;''', ''') noexcept {
    dcs_transport_worker_drain(); // DCS Control (A1)
    std::lock_guard lock(transport_mutex);
    init_contract.application_id = application_id;''')
replace('src/d3d11_d3d12_transport.hpp', '''bool dcs_prewarm_d3d11_transport(ID3D11DeviceContext* context, const D3D11TransportNgx& ngx, bool with_nr) noexcept;
''', '''bool dcs_prewarm_d3d11_transport(ID3D11DeviceContext* context, const D3D11TransportNgx& ngx, bool with_nr) noexcept;
// DCS Control (A1): returns once the transport worker's queued frames have been submitted (no-op when idle, and on the
// worker itself). Called before every NGX entry point Cheeky hooks and every use of the transport state.
void dcs_transport_worker_drain() noexcept;
''')
# DCS's NGX entry points (hooks.cpp; the core's evaluate hooks drain in dcs_deferred_feature.inc).
replace(hooks, '''        return runtime_init_d3d11(d3d11_runtimes[Slot], app, path, device, info, sdk);''',
    '''        dcs_transport_worker_drain(); // DCS Control (A1)
        return runtime_init_d3d11(d3d11_runtimes[Slot], app, path, device, info, sdk);''')
replace(hooks, '''        return runtime_create_d3d11(d3d11_runtimes[Slot], context, feature, parameters, handle);''',
    '''        dcs_transport_worker_drain(); // DCS Control (A1)
        return runtime_create_d3d11(d3d11_runtimes[Slot], context, feature, parameters, handle);''')
replace(hooks, '''        const NgxParameters* parameters, NgxProgressCallback callback) {
        const auto& runtime = d3d11_runtimes[Slot];
        if (Slot != 0 || !calibration_evaluation_depth)''', '''        const NgxParameters* parameters, NgxProgressCallback callback) {
        dcs_transport_worker_drain(); // DCS Control (A1)
        const auto& runtime = d3d11_runtimes[Slot];
        if (Slot != 0 || !calibration_evaluation_depth)''')
replace(hooks, '''        const NgxParameters* parameters, NgxProgressCallbackC callback) {
        const auto& runtime = d3d11_runtimes[Slot];
        if (Slot != 0 || !calibration_evaluation_depth)''', '''        const NgxParameters* parameters, NgxProgressCallbackC callback) {
        dcs_transport_worker_drain(); // DCS Control (A1)
        const auto& runtime = d3d11_runtimes[Slot];
        if (Slot != 0 || !calibration_evaluation_depth)''')
replace(hooks, '''        return runtime_release_d3d11(d3d11_runtimes[Slot], handle);''',
    '''        dcs_transport_worker_drain(); // DCS Control (A1)
        return runtime_release_d3d11(d3d11_runtimes[Slot], handle);''')
replace(hooks, '''    const std::uint32_t sdk_version
) {
    const auto original = real_core_init_d3d11.load(std::memory_order_acquire);''', '''    const std::uint32_t sdk_version
) {
    dcs_transport_worker_drain(); // DCS Control (A1)
    const auto original = real_core_init_d3d11.load(std::memory_order_acquire);''')
replace(hooks, '''    NgxHandle** const handle
) {
    const auto original = real_core_create_d3d11.load(std::memory_order_acquire);''', '''    NgxHandle** const handle
) {
    dcs_transport_worker_drain(); // DCS Control (A1)
    const auto original = real_core_create_d3d11.load(std::memory_order_acquire);''')
replace(hooks, '''NgxResult hook_core_release_d3d11(NgxHandle* const handle) {
''', '''NgxResult hook_core_release_d3d11(NgxHandle* const handle) {
    dcs_transport_worker_drain(); // DCS Control (A1)
''')
# Settings: DcsTransportWorker 0/1, read per evaluation (a live key).
replace('src/settings.hpp', '''    // DCS VR Control (transient, never persisted): the D3D11 transport runs SR only and skips the NR pass.
''', '''    // DCS Control (A1): the transport's private D3D12 work on a worker thread instead of the game's render thread.
    bool dcs_transport_worker{};
    // DCS VR Control (transient, never persisted): the D3D11 transport runs SR only and skips the NR pass.
''')
replace('src/settings.cpp', '''std::atomic<std::uint32_t> nr_brightness_match{};  // DCS Control
''', '''std::atomic<std::uint32_t> nr_brightness_match{};  // DCS Control
std::atomic<bool> dcs_transport_worker{};  // DCS Control (A1)
''')
replace('src/settings.cpp', '''    settings.nr_brightness_match = nr_brightness_match.load(std::memory_order_acquire);
''', '''    settings.nr_brightness_match = nr_brightness_match.load(std::memory_order_acquire);
    settings.dcs_transport_worker = dcs_transport_worker.load(std::memory_order_acquire);
''')
replace('src/settings.cpp', '''    nr_brightness_match.store((std::min)(settings.nr_brightness_match, 2U), std::memory_order_release);
''', '''    nr_brightness_match.store((std::min)(settings.nr_brightness_match, 2U), std::memory_order_release);
    dcs_transport_worker.store(settings.dcs_transport_worker, std::memory_order_release);
''')
replace('uevr/settings_fields.inc', '''CHEEKY_SETTING("NrBrightnessMatch", nr_brightness_match)
''', '''CHEEKY_SETTING("NrBrightnessMatch", nr_brightness_match)
CHEEKY_SETTING("DcsTransportWorker", dcs_transport_worker)
''')
replace('src/addon.cpp', '''    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    ));
''', '''    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    ));
    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "DcsTransportWorker",
        settings.dcs_transport_worker
    ));
''')
replace('src/addon.cpp', '''    reshade::set_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    );
''', '''    reshade::set_config_value(
        nullptr, config_section, "NrBrightnessMatch",
        settings.nr_brightness_match
    );
    // DCS Control (A1 review L6): at its default (off) the key is written only when the ini already has it (to store
    // the switch back to off), so saving with the key off never changes the ini.
    if (bool stored{}; settings.dcs_transport_worker || reshade::get_config_value(
            nullptr, config_section, "DcsTransportWorker", stored))
        reshade::set_config_value(
            nullptr, config_section, "DcsTransportWorker",
            settings.dcs_transport_worker
        );
''')
replace('src/support_report.cpp', '''    out << "nr_brightness_match=" << s.nr_brightness_match << '\\n';
''', '''    out << "nr_brightness_match=" << s.nr_brightness_match << '\\n';
    out << "dcs_transport_worker=" << s.dcs_transport_worker << '\\n';
''')

# A1 tests. Fixture SR that copies its input into its output (tiled), so DCS's output follows each frame's render.
replace('tests/fake_ngx.cpp', 'bool copy_nr_color{};\n', 'bool copy_nr_color{};\nbool copy_sr_color{}, remove_device_next{}; // DCS Control (A1)\n')
replace('tests/fake_ngx.cpp', 'EXPORT void CheekyFakeCopyNrColor(bool enabled) { copy_nr_color = enabled; }\n',
    'EXPORT void CheekyFakeCopyNrColor(bool enabled) { copy_nr_color = enabled; }\n'
    'EXPORT void CheekyFakeCopySrColor(bool enabled) { copy_sr_color = enabled; }\n'
    '// DCS Control (A1): the next D3D12 evaluation removes its device (ID3D12Device5::RemoveDevice) and fails.\n'
    'EXPORT void CheekyFakeRemoveDeviceOnNextEvaluation(bool enabled) { remove_device_next = enabled; }\n')
replace('tests/fake_ngx.cpp', '''    if (ngx_succeeded(result) && copy_nr_color) {
        ID3D12Resource* color{}; ID3D12Resource* output{};
        params->Get("DLSSNR.Color", &color);''', '''    if (remove_device_next) { // DCS Control (A1): the device is removed during this evaluation
        remove_device_next = false;
        Microsoft::WRL::ComPtr<ID3D12Device5> device;
        if (SUCCEEDED(list->GetDevice(IID_PPV_ARGS(&device)))) device->RemoveDevice();
        return 0xBAD00007U;
    }
    if (ngx_succeeded(result) && copy_sr_color) { // DCS Control (A1): SR output = its input, tiled
        ID3D12Resource* color{}; ID3D12Resource* output{};
        params->Get("Color", &color); params->Get("Output", &output);
        if (color && output) {
            const auto in = color->GetDesc(); const auto out = output->GetDesc();
            D3D12_RESOURCE_BARRIER barriers[2]{};
            barriers[0].Type = barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barriers[0].Transition = {color, 0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE};
            barriers[1].Transition = {output, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST};
            list->ResourceBarrier(2, barriers);
            D3D12_TEXTURE_COPY_LOCATION destination{}, source{};
            destination.pResource = output; destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.pResource = color; source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            for (UINT y = 0; y < out.Height; y += in.Height)
                for (UINT x = 0; x < static_cast<UINT>(out.Width); x += static_cast<UINT>(in.Width)) {
                    const D3D12_BOX box{0U, 0U, 0U, static_cast<UINT>((std::min)(in.Width, out.Width - x)),
                        (std::min)(in.Height, out.Height - y), 1U};
                    list->CopyTextureRegion(&destination, x, y, 0U, &source, &box);
                }
            for (auto& barrier : barriers) std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
            list->ResourceBarrier(2, barriers);
        }
    }
    if (ngx_succeeded(result) && copy_nr_color) {
        ID3D12Resource* color{}; ID3D12Resource* output{};
        params->Get("DLSSNR.Color", &color);''')
replace('tests/fake_ngx.cpp', '#include <atomic>\n', '#include <atomic>\n#include <algorithm>\n#include <d3d12.h>\n#include <wrl/client.h>\n')
# A1 review fixes (2026-12-07, M1): a slow D3D12 evaluation that says when it runs, and the core's D3D11 Shutdown and
# Shutdown1 (Cheeky hooks them in DCS mode) with an observer, so a fixture sees whether a shutdown met an evaluation.
replace('tests/fake_ngx.cpp', 'bool copy_sr_color{}, remove_device_next{}; // DCS Control (A1)\n',
    'bool copy_sr_color{}, remove_device_next{}; // DCS Control (A1)\n'
    'std::atomic<bool> in_d3d12_evaluation{}; std::atomic<unsigned> slow_evaluation_ms{}, shutdowns{}; // DCS Control (A1)\n'
    'void (*observe_shutdown)(){};\n')
replace('tests/fake_ngx.cpp', 'EXPORT void CheekyFakeCopySrColor(bool enabled) { copy_sr_color = enabled; }\n',
    'EXPORT void CheekyFakeCopySrColor(bool enabled) { copy_sr_color = enabled; }\n'
    '// DCS Control (A1 review, M1): D3D12 evaluations take this long; whether one runs now; the D3D11 shutdowns.\n'
    'EXPORT void CheekyFakeSlowEvaluations(unsigned ms) { slow_evaluation_ms = ms; }\n'
    'EXPORT bool CheekyFakeInEvaluation() { return in_d3d12_evaluation.load(); }\n'
    'EXPORT void CheekyFakeObserveShutdown(void (*callback)()) { observe_shutdown = callback; }\n'
    'EXPORT unsigned CheekyFakeShutdowns() { return shutdowns.load(); }\n'
    'EXPORT NgxResult NVSDK_NGX_D3D11_Shutdown() { ++shutdowns; if (observe_shutdown) observe_shutdown(); return 1U; }\n'
    '// DCS exit (2026-12-08): the core\'s Shutdown1 has the status pointer the SDK\'s static library passes second. The\n'
    '// driver writes it unconditionally; here only when it is the pointer the test passed (CheekyFakeExpectShutdownStatus),\n'
    '// so a lost argument fails the check instead of writing through a stray pointer.\n'
    'std::atomic<std::uint32_t*> shutdown_status{}, expected_shutdown_status{};\n'
    'std::atomic<void*> shutdown_r8{}, shutdown_r9{}; // the third and fourth register arguments the core got\n'
    'EXPORT void CheekyFakeExpectShutdownStatus(std::uint32_t* status) { expected_shutdown_status = status; shutdown_status = nullptr; }\n'
    'EXPORT std::uint32_t* CheekyFakeShutdownStatus() { return shutdown_status.load(); }\n'
    'EXPORT void* CheekyFakeShutdownArgument(unsigned index) { return index == 3U ? shutdown_r8.load() : shutdown_r9.load(); }\n'
    'EXPORT NgxResult NVSDK_NGX_D3D11_Shutdown1(ID3D11Device*, std::uint32_t* status, void* a3, void* a4) {\n'
    '    ++shutdowns; if (observe_shutdown) observe_shutdown();\n'
    '    shutdown_status = status; shutdown_r8 = a3; shutdown_r9 = a4;\n'
    '    if (status != nullptr && status == expected_shutdown_status.load()) *status = 0U;\n'
    '    return 1U;\n'
    '}\n')
replace('tests/fake_ngx.cpp', '''EXPORT NgxResult NVSDK_NGX_D3D12_EvaluateFeature(ID3D12GraphicsCommandList* list, const NgxHandle* handle, const NgxParameters* params, NgxProgressCallback callback) {
    const auto result = evaluate(handle, params);''', '''EXPORT NgxResult NVSDK_NGX_D3D12_EvaluateFeature(ID3D12GraphicsCommandList* list, const NgxHandle* handle, const NgxParameters* params, NgxProgressCallback callback) {
    struct Running { Running() { in_d3d12_evaluation = true; if (const auto ms = slow_evaluation_ms.load()) Sleep(ms); }
        ~Running() { in_d3d12_evaluation = false; } } running; // DCS Control (A1 review, M1)
    const auto result = evaluate(handle, params);''')
# DCS exit crash (2026-12-08): the core's D3D12 Shutdown1 also takes the SDK's hidden status pointer second (driver
# 32.0.16.2147: rdx kept in rsi, passed on as r9 to the shared shutdown, written unconditionally), like the D3D11 one
# (dcs_deferred_feature.inc). Upstream's forwarding hook only worked because it compiles to a tail jump that leaves rdx
# alone; it now hands the pointer on explicitly. The snippet's (nvngx_dlss.dll) D3D12 Shutdown1, which the private
# transport calls, takes the device only (it sets dl itself), so NgxD3D12Shutdown1Fn stays as it is for that one.
# Review of the fix: an export's arity is known only from one driver's code, so this hook, like the D3D11 shutdowns,
# takes and forwards all four register arguments (rcx, rdx, r8, r9) exactly as received.
replace('src/hooks.cpp', 'std::atomic<NgxD3D12Shutdown1Fn> real_core_shutdown_d3d12_1{};\n',
    '// DCS Control: the core\'s, with the status pointer second and the other two register arguments passed through.\n'
    'using NgxCoreD3D12Shutdown1Fn = NgxResult (*)(ID3D12Device*, std::uint32_t*, void*, void*);\n'
    'std::atomic<NgxCoreD3D12Shutdown1Fn> real_core_shutdown_d3d12_1{};\n')
replace('src/hooks.cpp', '''NgxResult hook_core_shutdown_d3d12_1(ID3D12Device* const device) {
    const auto original = real_core_shutdown_d3d12_1.load(std::memory_order_acquire);
    return original == nullptr ? 0xBAD00007U : original(device);
}''', '''NgxResult hook_core_shutdown_d3d12_1(ID3D12Device* const device, std::uint32_t* const status, void* const a3,
    void* const a4) {
    const auto original = real_core_shutdown_d3d12_1.load(std::memory_order_acquire);
    return original == nullptr ? 0xBAD00007U : original(device, status, a3, a4);
}''')
# The same for the core ReleaseFeature hooks: they do work before a non-tail call to the core (the D3D11 one drains the
# worker and releases the transport view; the D3D12 one runs Cheeky's bookkeeping), so the argument registers after
# the handle would not survive. Driver 32.0.16.2147 reads only rcx there; they are passed through all the same. The
# storage keeps the one-argument type: Cheeky's own calls (dcs_release_deferred_d3d11, the registered release) pass
# the handle only, as before.
replace('src/hooks.cpp', '''NgxResult hook_core_release_d3d11(NgxHandle* const handle) {
    dcs_transport_worker_drain(); // DCS Control (A1)
''', '''NgxResult hook_core_release_d3d11(NgxHandle* const handle, void* const a2, void* const a3, void* const a4) {
    dcs_transport_worker_drain(); // DCS Control (A1)
''')
replace('src/hooks.cpp', '''    return dcs_traced_feature_release(1U, handle, [&]() -> NgxResult {
        return original == nullptr ? 0xBAD00007U : original(handle);''', '''    return dcs_traced_feature_release(1U, handle, [&]() -> NgxResult {
        return original == nullptr ? 0xBAD00007U : reinterpret_cast<NgxCoreReleaseD3D11Fn>(original)(handle, a2, a3, a4);''')
replace('src/hooks.cpp', '''NgxResult hook_core_release_d3d12(NgxHandle* const handle) {
    const auto original = real_core_release_d3d12.load(
        std::memory_order_acquire
    );
    if (original == nullptr) return 0xBAD00007U;
    detect_afw_runtime();
    if (protected_ngx_core_enabled()) {
        if (afw_reject_core_reentry()) return 0xBAD00007U;
        return original(handle);
    }
    D3D12NgxInterceptionScope scope;
    if (!scope.outermost()) return original(handle);
    if (has_d3d12_game_view(handle)) forget_d3d12_game_view(handle);
    return original(handle);
}''', '''NgxResult hook_core_release_d3d12(NgxHandle* const handle, void* const a2, void* const a3, void* const a4) {
    const auto loaded = real_core_release_d3d12.load(
        std::memory_order_acquire
    );
    if (loaded == nullptr) return 0xBAD00007U;
    // DCS Control: every register argument passed through (see hook_core_shutdown_d3d12_1).
    const auto original = [&](NgxHandle* const h) {
        return reinterpret_cast<NgxResult (*)(NgxHandle*, void*, void*, void*)>(loaded)(h, a2, a3, a4);
    };
    detect_afw_runtime();
    if (protected_ngx_core_enabled()) {
        if (afw_reject_core_reentry()) return 0xBAD00007U;
        return original(handle);
    }
    D3D12NgxInterceptionScope scope;
    if (!scope.outermost()) return original(handle);
    if (has_d3d12_game_view(handle)) forget_d3d12_game_view(handle);
    return original(handle);
}''')
# Audit 2026-12-08 (M10): the fixture core records the register arguments after the first that its D3D12 Shutdown1
# and both ReleaseFeature exports got, so the exit tests see that Cheeky's hooks pass rdx, r8 and r9 on unchanged
# (rcx: the device or handle the call works on). Cheeky's own one-argument calls into them leave whatever the
# registers hold; nothing here reads through those values. CheekyFakeNewFeature makes a handle only the release frees.
replace('tests/fake_ngx.cpp', 'EXPORT NgxResult NVSDK_NGX_D3D12_Shutdown1(ID3D12Device*) { return 1U; }\n',
    '// Audit 2026-12-08 (M10): 0 D3D12 Shutdown1, 1 D3D11 ReleaseFeature, 2 D3D12 ReleaseFeature; arguments 2-4.\n'
    'std::atomic<void*> core_arguments[3][3]{};\n'
    'void record_core_arguments(unsigned which, void* a2, void* a3, void* a4) {\n'
    '    core_arguments[which][0] = a2; core_arguments[which][1] = a3; core_arguments[which][2] = a4;\n'
    '}\n'
    'EXPORT void* CheekyFakeCoreArgument(unsigned which, unsigned index) {\n'
    '    return which < 3U && index >= 2U && index <= 4U ? core_arguments[which][index - 2U].load() : nullptr;\n'
    '}\n'
    'EXPORT NgxResult NVSDK_NGX_D3D12_Shutdown1(ID3D12Device*, void* a2, void* a3, void* a4) {\n'
    '    record_core_arguments(0U, a2, a3, a4); return 1U;\n'
    '}\n')
replace('tests/fake_ngx.cpp', '''EXPORT NgxResult NVSDK_NGX_D3D11_ReleaseFeature(NgxHandle* handle) {
    auto* feature = reinterpret_cast<Feature*>(handle);''', '''EXPORT NgxHandle* CheekyFakeNewFeature() { return reinterpret_cast<NgxHandle*>(new Feature{}); }
EXPORT NgxResult NVSDK_NGX_D3D11_ReleaseFeature(NgxHandle* handle, void* a2, void* a3, void* a4) {
    record_core_arguments(1U, a2, a3, a4);
    auto* feature = reinterpret_cast<Feature*>(handle);''')
replace('tests/fake_ngx.cpp', '''EXPORT NgxResult NVSDK_NGX_D3D12_ReleaseFeature(NgxHandle* handle) {
    auto* feature = reinterpret_cast<Feature*>(handle);''', '''EXPORT NgxResult NVSDK_NGX_D3D12_ReleaseFeature(NgxHandle* handle, void* a2, void* a3, void* a4) {
    record_core_arguments(2U, a2, a3, a4);
    auto* feature = reinterpret_cast<Feature*>(handle);''')
# Audit 2026-12-08 (gaps): Cheeky's own direct calls into an NGX Shutdown1 pass four arguments: the device, a status
# pointer of its own (the drivers' Shutdown1 writes one, unconditionally: _nvngx 32.0.16.2147, rdx -> rsi -> r9) and
# null for r8 and r9, never whatever the call before left there. DCS's nvngx_dlss.dll (the transport's public runtime)
# takes the device only (`mov dl,1; jmp`, its shared shutdown reads rcx and dl), so this changes nothing for it; a
# runtime whose Shutdown1 is the core's (or a later snippet that takes the status) now gets a valid pointer. Four
# arguments are safe on x64 whatever the callee's arity. The public D3D12 Shutdown1 hook forwards all four registers
# as received, as the core hooks do (5ded3d24).
replace('tests/fake_ngx.cpp', '#include <atomic>\n', '#include <atomic>\n#include <cstdio>\n')
replace('src/d3d11_d3d12_transport.hpp', 'using NgxD3D12Shutdown1Fn = NgxResult (*)(ID3D12Device*);\n',
    '// DCS Control (audit 2026-12-08): four register arguments, the status pointer second (see hooks.cpp).\n'
    'using NgxD3D12Shutdown1Fn = NgxResult (*)(ID3D12Device*, std::uint32_t*, void*, void*);\n')
replace('src/d3d11_d3d12_transport.cpp', '''        static_cast<void>(device.shutdown(device.device12));''', '''        // DCS Control (audit 2026-12-08): a status of its own second, null r8 and r9 (NgxD3D12Shutdown1Fn). Round 7
        // review (M4): the low 32 bits of a 16-byte aligned, zeroed buffer, so a wider write cannot clobber the stack.
        alignas(16) std::uint64_t status[2]{0xFFFFFFFFU, 0U};
        static_cast<void>(device.shutdown(device.device12, reinterpret_cast<std::uint32_t*>(status), nullptr, nullptr));''')
replace('src/hooks.cpp', '''NgxResult hook_shutdown_d3d12_1(ID3D12Device* const device) {
    const auto original = real_shutdown_d3d12_1.load(std::memory_order_acquire);
    return original == nullptr ? 0xBAD00007U : original(device);
}''', '''NgxResult hook_shutdown_d3d12_1(ID3D12Device* const device, std::uint32_t* const status, void* const a3,
    void* const a4) {
    // DCS Control (audit 2026-12-08): every register argument passed through, as hook_core_shutdown_d3d12_1.
    const auto original = real_shutdown_d3d12_1.load(std::memory_order_acquire);
    return original == nullptr ? 0xBAD00007U : original(device, status, a3, a4);
}''')
# The fixture's callees check what Cheeky's own calls pass: a status pointer on the calling thread's stack that holds
# 0xFFFFFFFF (Cheeky's unset status), and null r8 and r9; since the round 7 review (M4) the pointer is 16-byte aligned
# and the 12 bytes after the status are zero (Cheeky's 16-byte buffer). A good call gets 8 zero bytes written through
# rdx, wider than the drivers' 32-bit status, as a driver that wrote too much would;
# any other call is counted (CheekyFakeStatusCalls / CheekyFakeBadStatusCalls) and never written through. The
# D3D12 Shutdown1 ends the process on a bad call (before this change the transport passed rdx as the call before left
# it), unless a test turns that off for its own calls (CheekyFakeStrictStatus: the host tests load copies of this one
# fixture as both nvngx_dlss.dll and _nvngx.dll, so the module cannot tell by itself who calls it).
replace('tests/fake_ngx.cpp', 'std::atomic<void*> core_arguments[3][3]{};\n', '''std::atomic<void*> core_arguments[3][3]{};
std::atomic<unsigned> status_calls{}, bad_status_calls{};
std::atomic<bool> strict_status{true};
EXPORT void CheekyFakeStrictStatus(bool on) { strict_status = on; }
bool status_call(void* a2, void* a3, void* a4) {
    ULONG_PTR low{}, high{};
    GetCurrentThreadStackLimits(&low, &high);
    const auto at = reinterpret_cast<ULONG_PTR>(a2);
    const bool good = a3 == nullptr && a4 == nullptr && at >= low && at + 16U <= high && (at & 15U) == 0U &&
        static_cast<std::uint64_t*>(a2)[0] == 0xFFFFFFFFULL && static_cast<std::uint64_t*>(a2)[1] == 0U;
    if (good) { *static_cast<std::uint64_t*>(a2) = 0U; ++status_calls; } else ++bad_status_calls;
    return good;
}
EXPORT unsigned CheekyFakeStatusCalls() { return status_calls.load(); }
EXPORT unsigned CheekyFakeBadStatusCalls() { return bad_status_calls.load(); }
''')
replace('tests/fake_ngx.cpp', '    record_core_arguments(0U, a2, a3, a4); return 1U;\n', '''    record_core_arguments(0U, a2, a3, a4);
    if (!status_call(a2, a3, a4) && strict_status.load()) {
        std::fputs("FAIL: the transport's NGX D3D12 Shutdown1 got no status pointer of its own\\n", stderr);
        std::fflush(stderr);
        TerminateProcess(GetCurrentProcess(), 0xBAD5U);
    }
    return 1U;
''')
replace('tests/fake_ngx.cpp', '    record_core_arguments(1U, a2, a3, a4);\n', '    record_core_arguments(1U, a2, a3, a4);\n    static_cast<void>(status_call(a2, a3, a4));\n')
# The transport's own D3D12 Shutdown1 runs when its private device goes after NGX was initialized on it. In the
# fixtures that happens when the core's AllocateParameters fails right after a good Init_Ext:
# --transport-allocate-failure is --transport-init-failure with that failure instead, and checks that the public
# copy's Shutdown1 got one good status call from it (a bad one ends the process, see above).
replace('tests/fake_ngx.cpp', 'bool fail_initialization{};\n', 'bool fail_initialization{}, fail_allocation{};\n')
replace('tests/fake_ngx.cpp', 'EXPORT void CheekyFakeFailInitialization(bool fail) { fail_initialization = fail; }\n',
    'EXPORT void CheekyFakeFailInitialization(bool fail) { fail_initialization = fail; }\n'
    'EXPORT void CheekyFakeFailAllocation(bool fail) { fail_allocation = fail; }\n')
replace('tests/fake_ngx.cpp',
    'EXPORT NgxResult NVSDK_NGX_D3D12_AllocateParameters(NgxParameters** out) { *out = new MockNgxParameters; return 1U; }',
    'EXPORT NgxResult NVSDK_NGX_D3D12_AllocateParameters(NgxParameters** out) {\n'
    '    if (fail_allocation) { *out = nullptr; return 0xBAD00003U; }\n'
    '    *out = new MockNgxParameters; return 1U;\n'
    '}')
replace('tests/runtime_host_tests.cpp',
    'bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }\n',
    'bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }\n'
    'bool transport_allocate_failure{}; // DCS Control: --transport-allocate-failure\n')
replace('tests/runtime_host_tests.cpp',
    '    if (init_failure) proc<void(*)(bool)>(core_runtime, "CheekyFakeFailInitialization")(true);\n',
    '    if (init_failure) proc<void(*)(bool)>(core_runtime,\n'
    '        transport_allocate_failure ? "CheekyFakeFailAllocation" : "CheekyFakeFailInitialization")(true);\n')
replace('tests/runtime_host_tests.cpp',
    '        proc<void(*)(bool)>(core_runtime, "CheekyFakeFailInitialization")(false);\n',
    '        proc<void(*)(bool)>(core_runtime, "CheekyFakeFailInitialization")(false);\n'
    '        proc<void(*)(bool)>(core_runtime, "CheekyFakeFailAllocation")(false);\n')
replace('tests/runtime_host_tests.cpp',
    '    require(active, "Actual private DX12 transport executes from generic DX11 host");\n',
    '    require(active, "Actual private DX12 transport executes from generic DX11 host");\n'
    '    if (transport_allocate_failure)\n'
    '        require(proc<unsigned(*)()>(ngx, "CheekyFakeStatusCalls")() == 1U &&\n'
    '            proc<unsigned(*)()>(ngx, "CheekyFakeBadStatusCalls")() == 0U,\n'
    '            "The transport\'s NGX D3D12 Shutdown1 got its own status pointer and null r8 and r9");\n')
replace('tests/runtime_host_tests.cpp',
    '            else if (arg == "--transport-init-failure") { transport = dx11 = init_failure = true; }\n',
    '            else if (arg == "--transport-init-failure") { transport = dx11 = init_failure = true; }\n'
    '            else if (arg == "--transport-allocate-failure") { transport = dx11 = init_failure = transport_allocate_failure = true; }\n')
replace('cmake/Standalone.cmake',
    '    add_test(NAME CheekyRuntimeStandalone-TransportInitFailure COMMAND CheekyRuntimeHostTests --transport-init-failure)\n',
    '    add_test(NAME CheekyRuntimeStandalone-TransportInitFailure COMMAND CheekyRuntimeHostTests --transport-init-failure)\n'
    '    add_test(NAME CheekyRuntimeStandalone-TransportAllocateFailure COMMAND CheekyRuntimeHostTests --transport-allocate-failure)\n')
shutil.copyfile(root / 'patches/cheeky/dcs_transport_worker_tests.inc', source / 'tests/dcs_transport_worker_tests.inc')
shutil.copyfile(root / 'patches/cheeky/dcs_transport_worker_unit_tests.inc', source / 'tests/dcs_transport_worker_unit_tests.inc')
replace('tests/runtime_host_tests.cpp', '#include "dcs_transport_exposure_tests.inc"\n',
    '#include "dcs_transport_exposure_tests.inc"\n#include "dcs_transport_worker_tests.inc"\n')
replace('tests/runtime_host_tests.cpp', '#include <array>\n', '#include <algorithm>\n#include <array>\n')
replace('tests/runtime_host_tests.cpp', '''            else if (arg == "--transport-dcs-exposure") {
''', '''            else if (arg.starts_with("--transport-dcs-worker")) { // DCS Control (A1): dcs_transport_worker_tests.inc
                transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 6;
                const auto mode = arg.substr(22);
                dcs_worker_scenario = mode.empty() ? 0 : mode == "-sr-fail" ? 1 : mode == "-nr-fail" ? 2 : mode == "-timing" ? 3
                    : mode == "-device-removed" ? 4 : mode == "-device-removed-key-off" ? 5 : mode == "-inline" ? 6 : mode == "-device-removed-nr" ? 7
                    : mode == "-no-flush" ? 8 : mode == "-inline-no-flush" ? 9 : mode == "-sr-fail-new" ? 10 : mode == "-shutdown" ? 11
                    : mode == "-shutdown1" ? 12 : mode == "-nr-fail-subrect" ? 13
                    : mode == "-inline-late-ready" ? 14 : mode == "-warm-gate" ? 15 : -1;
                // Start-up stall: the warm-start gate (dcs_transport_worker.hpp). Every fixture but its own runs the
                // first-frame rule (0 frames, 0 ms); the gate's fixture runs 12 frames and no time bound, no gap.
                SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_WARM_FRAMES", dcs_worker_scenario == 15 ? L"12" : L"0");
                SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_WARM_MS", L"0");
                SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_WARM_GAP_MS", L"600000");
                if (dcs_worker_scenario == 6 || dcs_worker_scenario == 9 || dcs_worker_scenario == 14) SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_INLINE", L"1");
                // Review H1: the ninth job (after eight checked frames) finds its private queue unusable.
                if (dcs_worker_scenario == 8 || dcs_worker_scenario == 9 || dcs_worker_scenario == 14) SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_TEST_QUEUE_FAIL_AT", L"8");
                // Review 3: the deferred done is held 300 ms after DCS's late ready (DCS's queue must wait for it).
                if (dcs_worker_scenario == 14) SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_TEST_DEFERRED_DELAY_MS", L"300");
                require(dcs_worker_scenario >= 0, "Known transport worker fixture");
            }
            else if (arg == "--transport-dcs-exposure") {
''')
replace('tests/runtime_host_tests.cpp', '''        if (dcs_exposure_mode) { // DCS Control: the game's exposure on the transport (dcs_transport_exposure.inc)
''', '''        if (dcs_worker_scenario >= 0) { // DCS Control (A1): dcs_transport_worker_tests.inc
            verify_dcs_transport_worker(command, get, attachment, device11.Get(), context11.Get(), fake_ngx,
                directory / "CheekyFoveatedDLSS-Standalone.log", bin, dcs_worker_scenario);
            detach(attachment);
            puts(dcs_worker_scenario == 0 ? "PASS: DCS transport worker: byte-identical output with DLSS 5 and the key toggled live, feature recreated, 600-frame stress"
                : dcs_worker_scenario == 1 ? "PASS: DCS transport worker: a failing SR evaluation completes the frame, stops the worker, render thread identical again"
                : dcs_worker_scenario == 2 ? "PASS: DCS transport worker: a failing DLSS 5 evaluation gives the key-off image, the worker and DLSS 5 go on"
                : dcs_worker_scenario == 8 ? "PASS: DCS transport worker: queue unusable, no Flush between evaluates: no stall, done after ready, frames complete"
                : dcs_worker_scenario == 9 ? "PASS: DCS transport worker inline: queue unusable, no Flush between evaluates: no stall, done after ready"
                : dcs_worker_scenario == 10 ? "PASS: DCS transport worker: SR failing on the first frame of a new feature gives the key-off image"
                : dcs_worker_scenario == 11 || dcs_worker_scenario == 12 ? "PASS: DCS transport worker: NGX D3D11 shutdown waits for the worker's evaluation"
                : dcs_worker_scenario == 13 ? "PASS: DCS transport worker: DLSS 5 failing with a colour subrect offset gives the key-off image"
                : dcs_worker_scenario == 14 ? "PASS: DCS transport worker inline: queue unusable, ready 2.5 s late, no Flush: DCS waits for the deferred done, fence never moves back"
                : dcs_worker_scenario == 15 ? "PASS: DCS transport worker warm-start gate: twelve inline frames before the worker, again after DLSS 5 or the view changes, byte-identical"
                : dcs_worker_scenario == 4 ? "PASS: DCS transport worker: private device removed on the worker, DCS's frames never wait forever"
                : dcs_worker_scenario == 7 ? "PASS: DCS transport worker: private device removed inside DLSS 5 on the worker, DCS's frames never wait forever"
                : dcs_worker_scenario == 5 ? "PASS: DCS transport, key off: private device removed, DCS's frames never wait forever (baseline)"
                : dcs_worker_scenario == 6 ? "PASS: DCS transport worker without its thread: the same work inline, byte-identical output"
                : "PASS: DCS transport worker timing");
            return 0;
        }
        if (dcs_exposure_mode) { // DCS Control: the game's exposure on the transport (dcs_transport_exposure.inc)
''')
# DCSC_TEST_HARDWARE=1: the DX11 fixtures on the real GPU instead of WARP (timing only; never set by ctest).
replace('tests/runtime_host_tests.cpp', '''            require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                D3D11_SDK_VERSION, &device11, nullptr, &context11)), "Create WARP D3D11 device");''', '''            require(SUCCEEDED(D3D11CreateDevice(nullptr,
                GetEnvironmentVariableW(L"DCSC_TEST_HARDWARE", nullptr, 0) ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP,
                nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device11, nullptr, &context11)), "Create WARP D3D11 device");''')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredPrewarm COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-prewarm)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsDeferredPrewarm COMMAND CheekyRuntimeHostTests --transport-dcs-deferred-prewarm)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorker COMMAND CheekyRuntimeHostTests --transport-dcs-worker)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerSrFail COMMAND CheekyRuntimeHostTests --transport-dcs-worker-sr-fail)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerNrFail COMMAND CheekyRuntimeHostTests --transport-dcs-worker-nr-fail)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerDeviceRemoved COMMAND CheekyRuntimeHostTests --transport-dcs-worker-device-removed)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerDeviceRemovedKeyOff COMMAND CheekyRuntimeHostTests --transport-dcs-worker-device-removed-key-off)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerDeviceRemovedNr COMMAND CheekyRuntimeHostTests --transport-dcs-worker-device-removed-nr)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerInline COMMAND CheekyRuntimeHostTests --transport-dcs-worker-inline)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerNoFlush COMMAND CheekyRuntimeHostTests --transport-dcs-worker-no-flush)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerInlineNoFlush COMMAND CheekyRuntimeHostTests --transport-dcs-worker-inline-no-flush)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerSrFailNew COMMAND CheekyRuntimeHostTests --transport-dcs-worker-sr-fail-new)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerShutdown COMMAND CheekyRuntimeHostTests --transport-dcs-worker-shutdown)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerShutdown1 COMMAND CheekyRuntimeHostTests --transport-dcs-worker-shutdown1)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerNrFailSubrect COMMAND CheekyRuntimeHostTests --transport-dcs-worker-nr-fail-subrect)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerInlineLateReady COMMAND CheekyRuntimeHostTests --transport-dcs-worker-inline-late-ready)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerWarmGate COMMAND CheekyRuntimeHostTests --transport-dcs-worker-warm-gate)
''')
replace('tests/openxr_calibration_tests.cpp', '#include "dcs_efficiency_tests.inc"\n',
    '#include "dcs_efficiency_tests.inc"\n#include "../src/dcs_transport_worker.hpp"\n#include "dcs_transport_worker_unit_tests.inc"\n')
replace('tests/openxr_calibration_tests.cpp', '''    try { dcs_status_block_test(); dcs_hook_scan_policy_test(); return 0; }''',
    '''    try { dcs_status_block_test(); dcs_hook_scan_policy_test(); dcs_transport_worker_unit_test(); return 0; }''')

# F (Fable audit 2026-12-07, VRAM-AUDIT item F): DcsReuseFeatures=1 keeps the private D3D12 SR and DLSS-NR features of
# the views DCS leaves behind at a mission load (dcs_release_idle_views) and gives them to the next load's views with
# the same creation key on the same device, instead of releasing them and creating new ones (dcs_feature_reuse.hpp).
# A reused feature's first evaluation is a history reset, exactly as a new feature's. Off by default; read at each idle
# release and adoption. Log: "FEATURE_REUSE parked/adopted/released kind=SR|NR ...". Tests: --transport-dcs-reuse*
# (dcs_feature_reuse_tests.inc) and dcs_feature_reuse_unit_test (--dcs-status).
shutil.copyfile(root / 'patches/cheeky/dcs_feature_reuse.hpp', source / 'src/dcs_feature_reuse.hpp')
replace(hooks, '#include "dcs_hold_upscale.hpp"\n', '#include "dcs_hold_upscale.hpp"\n#include "dcs_feature_reuse.hpp"\n')
backend_cpp = 'src/d3d12_backend.cpp'
replace(backend_cpp, '#include "eye_calibration_d3d12.hpp"\n', '#include "eye_calibration_d3d12.hpp"\n#include "dcs_feature_reuse.hpp"\n')
replace(backend_cpp, '''    std::array<std::uint32_t, 3U> rr_modes{};
};''', '''    std::array<std::uint32_t, 3U> rr_modes{};
    bool operator==(const CanonicalFeatureKey&) const = default; // DCS Control (F): the same test as same_key
};''')
replace(backend_cpp, '''    bool has_key{};
    bool has_crop{};
};''', '''    bool has_key{};
    bool has_crop{};
    const void* dcs_device{}; // DCS Control (F): the private feature's device (identity only)
};''')
replace(backend_cpp, '''// DCS Control (A1 review H2): true when evaluate_d3d12_backend would reuse this view's private feature (no create).
bool dcs_d3d12_feature_ready(''', '''// DCS Control (F): private SR features parked across DCS mission loads (dcs_feature_reuse.hpp). The pool is guarded
// by canonical_views_mutex; releases happen under it, as the key-change release in evaluate_d3d12_backend does.
struct DcsSrParked { NgxHandle* handle{}; D3D12ReleaseFeatureFn release{}; };
static cheeky::dcsvr::DcsFeaturePool<CanonicalFeatureKey, DcsSrParked> dcs_sr_pool;

static void dcs_sr_release_parked(const DcsSrParked& parked, const char* const reason) noexcept {
    const double before = dcs_process_vram_mb();
    if (parked.handle != nullptr && parked.release != nullptr) static_cast<void>(parked.release(parked.handle));
    const double after = dcs_process_vram_mb();
    trace_event("FEATURE_REUSE released kind=SR handle=%p reason=%s parked_left=%u vram_before_mb=%.1f vram_after_mb=%.1f "
        "delta_mb=%+.1f", static_cast<void*>(parked.handle), reason, static_cast<unsigned>(dcs_sr_pool.size()), before,
        after, after - before);
}

static void dcs_sr_release_parked(const std::vector<DcsSrParked>& list, const char* const reason) noexcept {
    for (const auto& parked : list) dcs_sr_release_parked(parked, reason);
}

// Under canonical_views_mutex, from release_d3d12_view: true when the view's feature was parked (not to be released).
static bool dcs_sr_park(const CanonicalViewState& view) noexcept {
    if (!cheeky::dcsvr::dcs_reuse_parking_scope || view.private_handle == nullptr || view.release_feature == nullptr ||
        !view.has_key || view.dcs_device == nullptr) return false;
    std::vector<DcsSrParked> evicted;
    if (!dcs_sr_pool.park(view.key, view.dcs_device, {view.private_handle, view.release_feature}, GetTickCount64(), evicted))
        return false;
    trace_event("FEATURE_REUSE parked kind=SR view=%llu handle=%p feature=%u input=%ux%u output=%ux%u quality=%u "
        "flags=0x%08X parked=%u", static_cast<unsigned long long>(view.view_id), static_cast<void*>(view.private_handle),
        view.key.feature, view.key.input_width, view.key.input_height, view.key.output_width, view.key.output_height,
        view.key.perf_quality, view.key.create_flags, static_cast<unsigned>(dcs_sr_pool.size()));
    dcs_sr_release_parked(evicted, "capacity");
    return true;
}

// Under canonical_views_mutex, for a view about to create its private feature: takes a parked one with this key
// (true), or releases one parked feature of this device that matches nothing before the create (false).
static bool dcs_sr_adopt(CanonicalViewState& view, const CanonicalFeatureKey& key,
    ID3D12GraphicsCommandList* const command_list) noexcept {
    ID3D12Device* device{};
    if (FAILED(command_list->GetDevice(IID_PPV_ARGS(&device))) || device == nullptr) return false;
    view.dcs_device = device;
    device->Release();
    cheeky::dcsvr::dcs_reuse_arm(GetTickCount64());
    if (dcs_sr_pool.size() == 0U) return false;
    if (!current_settings().dcs_reuse_features) {
        std::vector<DcsSrParked> all;
        dcs_sr_pool.take_all(nullptr, all);
        dcs_sr_release_parked(all, "key-off");
        return false;
    }
    DcsSrParked parked{};
    std::uint64_t parked_ms{};
    if (dcs_sr_pool.adopt(key, view.dcs_device, parked, parked_ms)) {
        view.private_handle = parked.handle;
        view.release_feature = parked.release;
        view.key = key;
        view.has_key = true;
        trace_event("FEATURE_REUSE adopted kind=SR view=%llu handle=%p feature=%u input=%ux%u output=%ux%u parked_s=%.1f "
            "parked_left=%u (no create; this first evaluation resets the history)",
            static_cast<unsigned long long>(view.view_id), static_cast<void*>(parked.handle), key.feature,
            key.input_width, key.input_height, key.output_width, key.output_height,
            static_cast<double>(GetTickCount64() - parked_ms) / 1000.0, static_cast<unsigned>(dcs_sr_pool.size()));
        return true;
    }
    if (dcs_sr_pool.take_oldest(view.dcs_device, parked)) dcs_sr_release_parked(parked, "mismatch");
    return false;
}

// After an evaluation, outside canonical_views_mutex: parked features nobody claimed (both kinds).
static void dcs_reuse_expire() noexcept {
    if (dcs_sr_pool.size() != 0U) {
        std::vector<DcsSrParked> expired;
        {
            std::lock_guard lock(canonical_views_mutex);
            dcs_sr_pool.expire(GetTickCount64(), expired);
        }
        dcs_sr_release_parked(expired, "unclaimed");
    }
    dcs_expire_parked_nr();
}

void dcs_release_parked_d3d12(const void* const device) noexcept {
    std::vector<DcsSrParked> all;
    std::lock_guard lock(canonical_views_mutex);
    dcs_sr_pool.take_all(device, all);
    dcs_sr_release_parked(all, "teardown");
}

// DCS Control (A1 review H2): true when evaluate_d3d12_backend would reuse this view's private feature (no create).
bool dcs_d3d12_feature_ready(''')
replace(backend_cpp, '''        if (view->private_handle == nullptr) {
            NgxHandle* created{};''', '''        // DCS Control (F): a parked feature with this key instead of a create (dcs_feature_reuse.hpp).
        if (view->private_handle == nullptr) static_cast<void>(dcs_sr_adopt(*view, key, command_list));
        if (view->private_handle == nullptr) {
            NgxHandle* created{};''')
replace(backend_cpp, '''    restore_parameters(parameters, saved);
    return result;
}

void release_d3d12_view(const DlssViewId view_id) noexcept {''', '''    restore_parameters(parameters, saved);
    dcs_reuse_expire(); // DCS Control (F)
    return result;
}

void release_d3d12_view(const DlssViewId view_id) noexcept {''')
replace(backend_cpp, '''            handle = iterator->private_handle;
            release = iterator->release_feature;
            canonical_views.erase(iterator);''', '''            handle = iterator->private_handle;
            release = iterator->release_feature;
            if (dcs_sr_park(*iterator)) handle = nullptr; // DCS Control (F): kept for the next load's view
            canonical_views.erase(iterator);''')
replace(backend_cpp, '''void release_d3d12_resources() noexcept {
    release_crop_motion12();''', '''void release_d3d12_resources() noexcept {
    dcs_release_parked_d3d12(nullptr); // DCS Control (F)
    release_crop_motion12();''')
replace('src/backend.hpp', '''void skip_d3d12_history(DlssViewId view_id) noexcept;
''', '''void skip_d3d12_history(DlssViewId view_id) noexcept;
// DCS Control (F): releases the parked private SR features of a device (nullptr: all), before its NGX shutdown.
void dcs_release_parked_d3d12(const void* device) noexcept;
''')
# Under DcsReuseFeatures the creation key also carries the private feature's device (a view's first create records it).
replace(backend_cpp, '''            if (ngx_succeeded(result) && created != nullptr) {
                view->private_handle = created;''', '''            if (ngx_succeeded(result) && created != nullptr) {
                if (view->dcs_device == nullptr) {  // DCS Control (F): set by dcs_sr_adopt; here if it bailed early
                    ID3D12Device* dcs_device{};
                    if (SUCCEEDED(command_list->GetDevice(IID_PPV_ARGS(&dcs_device))) && dcs_device) {
                        view->dcs_device = dcs_device;
                        dcs_device->Release();
                    }
                }
                view->private_handle = created;''')
# DLSS-NR features.
nr_cpp = 'src/dlss_nr.cpp'
replace(nr_cpp, '#include "dlss_nr.hpp"\n', '#include "dlss_nr.hpp"\n#include "dcs_feature_reuse.hpp"\n')
replace(nr_cpp, '''    std::uint32_t dcs_failed_run{}; // DCS Control: consecutive failed evaluations (dcs_nr_failure_latch.hpp)
};''', '''    std::uint32_t dcs_failed_run{}; // DCS Control: consecutive failed evaluations (dcs_nr_failure_latch.hpp)
    bool dcs_park{}; // DCS Control (F): released in a DcsReuseFeatures=1 idle release: its feature is parked
};''')
replace(nr_cpp, '''std::mutex nr_mutex;
RuntimeState runtime;
std::deque<ViewState> views;
''', '''std::mutex nr_mutex;
RuntimeState runtime;
std::deque<ViewState> views;

// DCS Control (F): DLSS-NR features parked across DCS mission loads (dcs_feature_reuse.hpp); guarded by nr_mutex.
struct DcsNrParked { NgxParameters* parameters{}; NgxHandle* handle{}; };
cheeky::dcsvr::DcsFeaturePool<FeatureKey, DcsNrParked> dcs_nr_pool;

void dcs_nr_release_parked(const DcsNrParked& parked, const char* const reason) noexcept {
    const double before = dcs_process_vram_mb();
    if (parked.handle != nullptr && runtime.release_feature != nullptr) static_cast<void>(runtime.release_feature(parked.handle));
    if (parked.parameters != nullptr && runtime.destroy_parameters != nullptr)
        static_cast<void>(runtime.destroy_parameters(parked.parameters));
    const double after = dcs_process_vram_mb();
    trace_event("FEATURE_REUSE released kind=NR handle=%p reason=%s parked_left=%u vram_before_mb=%.1f vram_after_mb=%.1f "
        "delta_mb=%+.1f", static_cast<void*>(parked.handle), reason, static_cast<unsigned>(dcs_nr_pool.size()), before,
        after, after - before);
}

void dcs_nr_release_parked(const std::vector<DcsNrParked>& list, const char* const reason) noexcept {
    for (const auto& parked : list) dcs_nr_release_parked(parked, reason);
}

// A retired view whose recordings are complete: its active feature goes to the pool (the caller releases the rest).
void dcs_nr_park(ViewState& view) noexcept {
    if (!view.dcs_park || view.handle == nullptr || view.parameters == nullptr || !view.has_key || view.feature_failed ||
        runtime.device == nullptr) return;
    std::vector<DcsNrParked> evicted;
    if (!dcs_nr_pool.park(view.key, runtime.device, {view.parameters, view.handle}, GetTickCount64(), evicted)) return;
    trace_event("FEATURE_REUSE parked kind=NR view=%llu handle=%p input=%ux%u order=%u preset=%u parked=%u",
        static_cast<unsigned long long>(view.view_id), static_cast<void*>(view.handle), view.key.input_width,
        view.key.input_height, static_cast<unsigned>(view.key.order), view.key.preset,
        static_cast<unsigned>(dcs_nr_pool.size()));
    view.handle = nullptr;
    view.parameters = nullptr;
    view.has_key = false;
    dcs_nr_release_parked(evicted, "capacity");
}

// A view with no feature yet: takes a parked one with this key (true), or releases one parked feature that matches
// nothing before the create (false).
bool dcs_nr_adopt(ViewState& view, const FeatureKey& key, const Settings& settings) noexcept {
    cheeky::dcsvr::dcs_reuse_arm(GetTickCount64());
    if (dcs_nr_pool.size() == 0U) return false;
    if (!settings.dcs_reuse_features) {
        std::vector<DcsNrParked> all;
        dcs_nr_pool.take_all(nullptr, all);
        dcs_nr_release_parked(all, "key-off");
        return false;
    }
    DcsNrParked parked{};
    std::uint64_t parked_ms{};
    if (dcs_nr_pool.adopt(key, runtime.device, parked, parked_ms)) {
        view.parameters = parked.parameters;
        view.handle = parked.handle;
        view.key = key;
        view.has_key = true;
        view.feature_failed = false;
        view.was_enabled = false; // no history: this first evaluation resets it, as a new feature's
        view.settings_signature = 0U;
        trace_event("FEATURE_REUSE adopted kind=NR view=%llu handle=%p input=%ux%u parked_s=%.1f parked_left=%u "
            "(no create; this first evaluation resets the history)", static_cast<unsigned long long>(view.view_id),
            static_cast<void*>(parked.handle), key.input_width, key.input_height,
            static_cast<double>(GetTickCount64() - parked_ms) / 1000.0, static_cast<unsigned>(dcs_nr_pool.size()));
        return true;
    }
    if (dcs_nr_pool.take_oldest(runtime.device, parked)) dcs_nr_release_parked(parked, "mismatch");
    return false;
}
''')
replace(nr_cpp, '''        if (it->retired && complete) {
            release_feature(*it);''', '''        if (it->retired && complete) {
            dcs_nr_park(*it); // DCS Control (F)
            release_feature(*it);''')
replace(nr_cpp, '''    for (auto& view : views) if (view.view_id == view_id) view.retired = true;
    collect_retired_views();
}''', '''    for (auto& view : views) if (view.view_id == view_id) {
        view.retired = true;
        view.dcs_park = cheeky::dcsvr::dcs_reuse_parking_scope; // DCS Control (F)
    }
    collect_retired_views();
}''')
replace(nr_cpp, '''    if (view.handle != nullptr || view.parameters != nullptr) {
        // Retain a bounded set of replaced features.''', '''    // DCS Control (F): a view with no feature yet takes a parked one with this key (dcs_feature_reuse.hpp).
    if (view.handle == nullptr && view.parameters == nullptr && dcs_nr_adopt(view, key, settings)) return true;
    if (view.handle != nullptr || view.parameters != nullptr) {
        // Retain a bounded set of replaced features.''')
replace(nr_cpp, '''    release_dlss_nr_inputs();
    std::lock_guard lock(nr_mutex);
    for (auto& view : views) view.retired = true;
    collect_retired_views();''', '''    release_dlss_nr_inputs();
    std::lock_guard lock(nr_mutex);
    for (auto& view : views) { view.retired = true; view.dcs_park = false; } // DCS Control (F): nothing parks here
    collect_retired_views();
    {   // DCS Control (F): parked features go with the runtime.
        std::vector<DcsNrParked> all;
        dcs_nr_pool.take_all(nullptr, all);
        dcs_nr_release_parked(all, "teardown");
    }''')
replace(nr_cpp, '''// DCS Control (Q_LOAD3D_BURST #1): the DLSS-NR runtime on the transport's private device''', '''// DCS Control (F): parked DLSS-NR features released before the transport's device goes, and when unclaimed.
void dcs_release_parked_nr() noexcept {
    std::lock_guard execution_lock(calibration12_execution_mutex());
    std::lock_guard lock(nr_mutex);
    std::vector<DcsNrParked> all;
    dcs_nr_pool.take_all(nullptr, all);
    dcs_nr_release_parked(all, "teardown");
}
void dcs_expire_parked_nr() noexcept {
    if (dcs_nr_pool.size() == 0U) return;
    std::lock_guard execution_lock(calibration12_execution_mutex());
    std::lock_guard lock(nr_mutex);
    std::vector<DcsNrParked> expired;
    dcs_nr_pool.expire(GetTickCount64(), expired);
    dcs_nr_release_parked(expired, "unclaimed");
}

// DCS Control (Q_LOAD3D_BURST #1): the DLSS-NR runtime on the transport's private device''')
replace('src/dlss_nr.hpp', '''void release_dlss_nr_view(DlssViewId view_id) noexcept;
''', '''void release_dlss_nr_view(DlssViewId view_id) noexcept;
// DCS Control (F): parked DLSS-NR features (dcs_feature_reuse.hpp): all released / the unclaimed ones released.
void dcs_release_parked_nr() noexcept;
void dcs_expire_parked_nr() noexcept;
''')
replace(transport, '''    if (device.ngx_initialized && device.shutdown != nullptr &&
        device.device12 != nullptr) {''', '''    // DCS Control (F): parked private features of this device go before its NGX shutdown.
    if (device.device12 != nullptr) { dcs_release_parked_d3d12(device.device12); dcs_release_parked_nr(); }
    if (device.ngx_initialized && device.shutdown != nullptr &&
        device.device12 != nullptr) {''')
# Settings: DcsReuseFeatures 0/1 (off by default), written to the ini only when it is on or already there (as A1's key).
replace('src/settings.hpp', '''    bool dcs_transport_worker{};
''', '''    bool dcs_transport_worker{};
    // DCS Control (F): private DLSS features of a finished mission's views are reused by the next load's views.
    bool dcs_reuse_features{};
''')
replace('src/settings.cpp', '''std::atomic<bool> dcs_transport_worker{};  // DCS Control (A1)
''', '''std::atomic<bool> dcs_transport_worker{};  // DCS Control (A1)
std::atomic<bool> dcs_reuse_features{};  // DCS Control (F)
''')
replace('src/settings.cpp', '''    settings.dcs_transport_worker = dcs_transport_worker.load(std::memory_order_acquire);
''', '''    settings.dcs_transport_worker = dcs_transport_worker.load(std::memory_order_acquire);
    settings.dcs_reuse_features = dcs_reuse_features.load(std::memory_order_acquire);
''')
replace('src/settings.cpp', '''    dcs_transport_worker.store(settings.dcs_transport_worker, std::memory_order_release);
''', '''    dcs_transport_worker.store(settings.dcs_transport_worker, std::memory_order_release);
    dcs_reuse_features.store(settings.dcs_reuse_features, std::memory_order_release);
''')
replace('uevr/settings_fields.inc', '''CHEEKY_SETTING("DcsTransportWorker", dcs_transport_worker)
''', '''CHEEKY_SETTING("DcsTransportWorker", dcs_transport_worker)
CHEEKY_SETTING("DcsReuseFeatures", dcs_reuse_features)
''')
replace('src/addon.cpp', '''    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "DcsTransportWorker",
        settings.dcs_transport_worker
    ));
''', '''    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "DcsTransportWorker",
        settings.dcs_transport_worker
    ));
    static_cast<void>(reshade::get_config_value(
        nullptr, config_section, "DcsReuseFeatures",
        settings.dcs_reuse_features
    ));
''')
replace('src/addon.cpp', '''        reshade::set_config_value(
            nullptr, config_section, "DcsTransportWorker",
            settings.dcs_transport_worker
        );
''', '''        reshade::set_config_value(
            nullptr, config_section, "DcsTransportWorker",
            settings.dcs_transport_worker
        );
    // DCS Control (F): as DcsTransportWorker, written at its default only when the ini already has it.
    if (bool stored{}; settings.dcs_reuse_features || reshade::get_config_value(
            nullptr, config_section, "DcsReuseFeatures", stored))
        reshade::set_config_value(
            nullptr, config_section, "DcsReuseFeatures",
            settings.dcs_reuse_features
        );
''')
replace('src/support_report.cpp', '''    out << "dcs_transport_worker=" << s.dcs_transport_worker << '\\n';
''', '''    out << "dcs_transport_worker=" << s.dcs_transport_worker << '\\n';
    out << "dcs_reuse_features=" << s.dcs_reuse_features << '\\n';
''')
# The SR history fixture links the production SR backend without DLSS-NR (its stubs).
replace('tests/d3d12_history_tests.cpp', '''void release_dlss_nr_view(DlssViewId) noexcept {}
''', '''void release_dlss_nr_view(DlssViewId) noexcept {}
void dcs_expire_parked_nr() noexcept {} // DCS Control (F)
''')
# F tests: the pool's policy (unit, --dcs-status) and the transport fixtures (two loads, same and different keys,
# unclaimed, key off, teardown; A1 worker on).
shutil.copyfile(root / 'patches/cheeky/dcs_feature_reuse_tests.inc', source / 'tests/dcs_feature_reuse_tests.inc')
shutil.copyfile(root / 'patches/cheeky/dcs_feature_reuse_unit_tests.inc', source / 'tests/dcs_feature_reuse_unit_tests.inc')
replace('tests/openxr_calibration_tests.cpp', '#include "dcs_transport_worker_unit_tests.inc"\n',
    '#include "dcs_transport_worker_unit_tests.inc"\n#include "../src/dcs_feature_reuse.hpp"\n#include "dcs_feature_reuse_unit_tests.inc"\n')
replace('tests/openxr_calibration_tests.cpp', '''dcs_transport_worker_unit_test(); return 0; }''',
    '''dcs_transport_worker_unit_test(); dcs_feature_reuse_unit_test(); return 0; }''')
replace('tests/runtime_host_tests.cpp', '#include "dcs_transport_worker_tests.inc"\n',
    '#include "dcs_transport_worker_tests.inc"\n#include "dcs_feature_reuse_tests.inc"\n')
replace('tests/runtime_host_tests.cpp', '''            else if (arg.starts_with("--transport-dcs-worker")) { // DCS Control (A1): dcs_transport_worker_tests.inc
''', '''            else if (arg.starts_with("--transport-dcs-reuse")) { // DCS Control (F): dcs_feature_reuse_tests.inc
                transport = dx11 = dcs_deferred_mode = true; dcs_deferred_scenario = 7;
                const auto mode = arg.substr(21);
                dcs_reuse_scenario = mode.empty() ? 0 : mode == "-mismatch" ? 1 : mode == "-unclaimed" ? 2 : mode == "-key-off" ? 3
                    : mode == "-worker" ? 4 : mode == "-off" ? 5 : mode == "-exit" ? 6 : mode == "-exit-worker" ? 7
                    : mode == "-exit-off" ? 8 : mode == "-exit-off-worker" ? 9 : mode == "-superseded" ? 10
                    : mode == "-superseded-worker" ? 11 : -1;
                SetEnvironmentVariableW(L"DCSVR_REUSE_UNCLAIMED_MS", L"1500");
                // Start-up stall: the worker scenarios keep the transport worker's first-frame rule (no warm-up).
                SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_WARM_FRAMES", L"0");
                SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_WARM_MS", L"0");
                require(dcs_reuse_scenario >= 0, "Known feature reuse fixture");
            }
            else if (arg.starts_with("--transport-dcs-worker")) { // DCS Control (A1): dcs_transport_worker_tests.inc
''')
replace('tests/runtime_host_tests.cpp', '''        if (dcs_worker_scenario >= 0) { // DCS Control (A1): dcs_transport_worker_tests.inc
''', '''        if (dcs_reuse_scenario >= 0) { // DCS Control (F): dcs_feature_reuse_tests.inc
            verify_dcs_feature_reuse(command, get, attachment, device11.Get(), context11.Get(), fake_ngx,
                directory / "CheekyFoveatedDLSS-Standalone.log", bin, dcs_reuse_scenario);
            detach(attachment);
            puts(dcs_reuse_scenario == 0 ? "PASS: DCS feature reuse: the next load's views take the parked SR and DLSS-NR features, no create, history reset, same output"
                : dcs_reuse_scenario == 1 ? "PASS: DCS feature reuse: a different key releases the parked features before the new creates"
                : dcs_reuse_scenario == 2 ? "PASS: DCS feature reuse: features nobody claims are released after the window"
                : dcs_reuse_scenario == 3 ? "PASS: DCS feature reuse: key off releases the parked features at the next view"
                : dcs_reuse_scenario == 4 ? "PASS: DCS feature reuse with the transport worker: parked after the drain, adopted, same output"
                : dcs_reuse_scenario >= 10 ? "PASS: DCS restart: the new view's first evaluation gives back the finished mission's private features"
                : dcs_reuse_scenario >= 6 ? "PASS: DCS exit: the core's NGX D3D11 Shutdown1 gets DCS's status pointer, last frame completes, clean detach"
                : "PASS: DCS feature reuse off: features released and created as before");
            return 0;
        }
        if (dcs_worker_scenario >= 0) { // DCS Control (A1): dcs_transport_worker_tests.inc
''')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorker COMMAND CheekyRuntimeHostTests --transport-dcs-worker)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorker COMMAND CheekyRuntimeHostTests --transport-dcs-worker)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuse COMMAND CheekyRuntimeHostTests --transport-dcs-reuse)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuseMismatch COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-mismatch)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuseUnclaimed COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-unclaimed)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuseKeyOff COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-key-off)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuseWorker COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-worker)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuseOff COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-off)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsSuperseded COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-superseded)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsSupersededWorker COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-superseded-worker)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsExit COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-exit)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsExitWorker COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-exit-worker)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsExitReuseOff COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-exit-off)
    add_test(NAME CheekyRuntimeStandalone-TransportDcsExitReuseOffWorker COMMAND CheekyRuntimeHostTests --transport-dcs-reuse-exit-off-worker)
''')

# Production overhead audit 2026-12-08, item 3: DCSVR_QUAD_FOCUS is read once per process (dcs_quad_focus_env.hpp,
# copied above) instead of by GetEnvironmentVariableW about 15 times a frame: the OpenXR layer's helper, the gate, the
# deferred feature and the runtime's hotkey read all use it. The tests that change the variable inside one process set
# DCSVR_QUAD_FOCUS_UNCACHED_FOR_TESTS=1 first (CheekyTests, CheekyRuntimeHostTests) and read it on every call as before;
# CheekyTests --dcs-quad-focus-env runs without it and checks that the value is read once.
replace('src/hooks.cpp', '#include "dcs_log_roll.hpp"\n', '#include "dcs_log_roll.hpp"\n#include "dcs_quad_focus_env.hpp"\n')
replace('uevr/runtime.cpp', '#include "dcs_session_settings.hpp"\n', '#include "dcs_session_settings.hpp"\n#include "dcs_quad_focus_env.hpp"\n')
replace('tests/gaze_tests.cpp', 'int main(int argc, char** argv) {\n', """int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--dcs-quad-focus-env") == 0) { int run_dcs_quad_focus_env_tests(); return run_dcs_quad_focus_env_tests(); }
    // The tests below change DCSVR_QUAD_FOCUS inside this process: read it on every call (dcs_quad_focus_env.hpp).
    SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS_UNCACHED_FOR_TESTS", L"1");
""")
replace('tests/runtime_host_tests.cpp', 'int main(int argc, char** argv) {\n', """int main(int argc, char** argv) {
    // The scenarios change DCSVR_QUAD_FOCUS inside this process: read it on every call (dcs_quad_focus_env.hpp).
    SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS_UNCACHED_FOR_TESTS", L"1");
""")
replace('tests/openxr_calibration_tests.cpp', 'int run_dcs_quad_focus_layer_tests() {', """int run_dcs_quad_focus_env_tests() {
    // Production mode (the uncached switch is not set in this mode): the first call reads the variable, a later change of
    // it is not seen, and the helper the OpenXR layer uses agrees.
    try {
        require(GetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS_UNCACHED_FOR_TESTS", nullptr, 0) == 0, "the uncached switch is not set");
        SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", L"1");
        require(cheeky::dcsvr::dcs_quad_focus_env(), "DCSVR_QUAD_FOCUS=1 is read");
        SetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", nullptr);
        require(cheeky::dcsvr::dcs_quad_focus_env_read() == false, "the variable is now gone");
        require(cheeky::dcsvr::dcs_quad_focus_env(), "the value is read once: a later change is not seen");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "DCS quad focus env: " << e.what() << '\\n';
        return 1;
    }
}
int run_dcs_quad_focus_layer_tests() {""")
replace('CMakeLists.txt', 'add_test(NAME DcsNrFocusTests COMMAND CheekyTests --dcs-nr-focus)', 'add_test(NAME DcsNrFocusTests COMMAND CheekyTests --dcs-nr-focus)\nadd_test(NAME DcsQuadFocusEnvTests COMMAND CheekyTests --dcs-quad-focus-env)')

# Production overhead audit 2026-12-08, item 4: the runtime's trace_event (the lines of CheekyFoveatedDLSS-Standalone.log,
# -Host.log, ...) took the log mutex, formatted and called WriteFile on the calling (render) thread, about one line a
# second in a flight. It now formats the line there (the time stamp and thread id are the call's), appends it to a
# memory ring under the same mutex and returns; the persistence worker (one wake a second at least) writes the ring with
# one WriteFile. The same lines in the same order, the same file. A ring that has no room for a line is written out by
# the caller (a burst loses nothing); an error line (log_error), the snapshot, command and CheekyRuntime_FlushLog exports,
# a detach, the end of a start, the crash handler and process exit write it at once, so a reader of the log sees what it
# asked about. The ring itself is dcs_trace_ring.hpp (CheekyTests --dcs-trace-ring: no line lost, none reordered, under
# concurrent appends and flushes). The callers that must never block on the lock (crash handler, a detach that a host's
# DllMain makes at process exit, the runtime's own process-exit flush) only try it.
shutil.copyfile(root / 'patches/cheeky/dcs_trace_ring.hpp', source / 'src/dcs_trace_ring.hpp')
replace('uevr/runtime.cpp', '#include "dcs_quad_focus_env.hpp"\n', '#include "dcs_quad_focus_env.hpp"\n#include "dcs_trace_ring.hpp"\n')
replace('uevr/runtime.cpp', '''    std::mutex mutex, log_mutex;
''', '''    std::mutex mutex, log_mutex;
    // DCS Control (audit 2026-12-08, item 4): lines waiting for the persistence worker (under log_mutex).
    cheeky::dcsvr::DcsTraceRing<128U * 1024U> log_ring;
''')
replace('uevr/runtime.cpp', '''State& state() { static auto* instance = new State; return *instance; }
''', '''State& state() { static auto* instance = new State; return *instance; }
// DCS Control (audit 2026-12-08, item 4): set once the log file is open, so the crash and process-exit flushes never
// construct the state.
std::atomic<bool> log_ring_live{};
void write_log_file(State& s, const char* data, std::size_t size) noexcept {
    if (s.log == INVALID_HANDLE_VALUE) return;
    DWORD written{};
    WriteFile(s.log, data, static_cast<DWORD>(size), &written, nullptr);
}
// The ring's lines to the log file, in order, in one write (under log_mutex).
void flush_log_ring_locked(State& s) noexcept {
    s.log_ring.flush([&](const char* data, std::size_t size) noexcept { write_log_file(s, data, size); });
}
void flush_log_ring() noexcept {
    if (!log_ring_live.load(std::memory_order_acquire)) return;
    try {
        auto& s = state(); std::lock_guard lock(s.log_mutex);
        flush_log_ring_locked(s);
    } catch (...) {
    }
}
// Waits at most wait_ms for the lock (0: one try); the lines stay in the ring when it is not taken.
void flush_log_ring_no_wait(unsigned wait_ms) noexcept {
    if (!log_ring_live.load(std::memory_order_acquire)) return;
    auto& s = state();
    static_cast<void>(cheeky::dcsvr::dcs_trace_ring_try_flush(s.log_mutex, wait_ms, [&] { flush_log_ring_locked(s); }));
}
// The crash handler's write (hooks.cpp, the vectored exception handler): the faulting thread may hold the lock.
void flush_log_ring_for_crash() noexcept { flush_log_ring_no_wait(0U); }
// Flushes the ring when the scope ends (every way out of a start).
struct LogRingFlushAtExit { ~LogRingFlushAtExit() { flush_log_ring(); } };
// The runtime DLL is pinned, so its static objects end only at process exit, after the persistence worker is gone: the
// last second's lines are written then (one try: a thread that held the lock may have been ended mid-write).
struct LogRingFlushAtProcessExit { ~LogRingFlushAtProcessExit() { flush_log_ring_no_wait(0U); } } log_ring_flush_at_process_exit;
''')
replace('uevr/runtime.cpp', '''            s.log = CreateFileW((s.directory / runtime_log_filename(s.host)).c_str(), FILE_APPEND_DATA,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
''', '''            s.log = CreateFileW((s.directory / runtime_log_filename(s.host)).c_str(), FILE_APPEND_DATA,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            log_ring_live.store(true, std::memory_order_release); // DCS Control (audit 2026-12-08, item 4)
''')
replace('uevr/runtime.cpp', '''        // DCS Control: wakes at least once a second for the live INI reload (dcs_live_reload_runtime.inc).
        WaitForSingleObject(s.save_event, 1000);
''', '''        // DCS Control: wakes at least once a second for the live INI reload (dcs_live_reload_runtime.inc).
        WaitForSingleObject(s.save_event, 1000);
        flush_log_ring(); // DCS Control (audit 2026-12-08, item 4): the trace lines of the last second
''')
replace('uevr/runtime.cpp', '''    auto& s = state(); std::lock_guard lock(s.log_mutex);
    if (s.log == INVALID_HANDLE_VALUE) return;
    char message[3072]{};
    va_list args; va_start(args, format); vsnprintf_s(message, sizeof(message), _TRUNCATE, format, args); va_end(args);
    SYSTEMTIME now; GetLocalTime(&now); char line[3328]{};
    const auto n = snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u [T%lu] %s\\r\\n", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, GetCurrentThreadId(), message);
    if (n > 0) { DWORD written; WriteFile(s.log, line, static_cast<DWORD>((std::min)(static_cast<std::size_t>(n), sizeof(line)-1)), &written, nullptr); }
}''', '''    auto& s = state();
    char message[3072]{};
    va_list args; va_start(args, format); vsnprintf_s(message, sizeof(message), _TRUNCATE, format, args); va_end(args);
    SYSTEMTIME now; GetLocalTime(&now); char line[3328]{};
    const auto n = snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u [T%lu] %s\\r\\n", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, GetCurrentThreadId(), message);
    if (n <= 0) return;
    // DCS Control (audit 2026-12-08, item 4): into the ring, not the file; the persistence worker writes it.
    const auto length = (std::min)(static_cast<std::size_t>(n), sizeof(line) - 1);
    std::lock_guard lock(s.log_mutex);
    if (s.log == INVALID_HANDLE_VALUE) return;
    s.log_ring.append(line, length, [&](const char* data, std::size_t size) noexcept { write_log_file(s, data, size); });
}''')
replace('uevr/runtime.cpp', '''void log_error(const char* message) noexcept { log_message(1, message); }''', '''void log_error(const char* message) noexcept { log_message(1, message); flush_log_ring(); } // DCS Control: an error line is written at once''')
replace('uevr/runtime.cpp', '''extern "C" __declspec(dllexport) bool CheekyRuntime_Start(const CheekyRuntimeStart* input) {
    try {''', '''extern "C" __declspec(dllexport) bool CheekyRuntime_Start(const CheekyRuntimeStart* input) {
    LogRingFlushAtExit flush_log_at_exit; // DCS Control (audit 2026-12-08, item 4)
    trace_crash_flush.store(&flush_log_ring_for_crash, std::memory_order_release); // the crash handler writes the ring too
    try {''')
replace('uevr/runtime.cpp', '''extern "C" __declspec(dllexport) void CheekyRuntime_Detach(std::uint64_t attachment) {
    if (!attachment || active_attachment.load(std::memory_order_acquire) != attachment) return;
    adapter_attached.store(false, std::memory_order_release);''', '''// DCS Control (audit 2026-12-08, item 4): writes the trace lines waiting in the ring now, for an in-process reader of
// the log file (the test host reads it after frames; the snapshot and command exports flush the same way).
extern "C" __declspec(dllexport) void CheekyRuntime_FlushLog() { flush_log_ring(); }
extern "C" __declspec(dllexport) void CheekyRuntime_Detach(std::uint64_t attachment) {
    if (!attachment || active_attachment.load(std::memory_order_acquire) != attachment) return;
    // DCS Control (audit 2026-12-08, item 4): a host may detach from its DllMain at process exit (uevr/plugin.cpp),
    // where a thread that held the log lock may be gone: wait for it 100 ms at most.
    flush_log_ring_no_wait(100U);
    adapter_attached.store(false, std::memory_order_release);''')
replace('uevr/runtime.cpp', '''        if (!command || strnlen_s(command, 8193) > 8192 || !adapter_attached.load() || attachment != active_attachment.load()) return false;
        auto& s = state(); std::lock_guard lock(s.mutex);''', '''        if (!command || strnlen_s(command, 8193) > 8192 || !adapter_attached.load() || attachment != active_attachment.load()) return false;
        flush_log_ring(); // DCS Control (audit 2026-12-08, item 4): a command's reader finds the log current
        auto& s = state(); std::lock_guard lock(s.mutex);''')
replace('uevr/runtime.cpp', '''        if (!output || !capacity) return false;
        output[0] = 0; auto& s = state(); std::lock_guard lock(s.mutex);''', '''        if (!output || !capacity) return false;
        flush_log_ring(); // DCS Control (audit 2026-12-08, item 4): a snapshot's reader finds the log current
        output[0] = 0; auto& s = state(); std::lock_guard lock(s.mutex);''')
# The host tests read the real log file; before each read they ask the runtime to write its ring (CheekyRuntime_FlushLog),
# as a reader of the log would. Without it a read right after frames missed that frames' lines (the Transport family's
# allocation counts, 2026-12-09). The .inc tests (patches/cheeky/dcs_*_tests.inc) call dcs_flush_trace_log() the same way.
replace('tests/runtime_host_tests.cpp', '''void verify_transport(CheekyRuntimeCommandFn command, CheekyRuntimeSnapshotFn get,
''', '''// DCS Control (audit 2026-12-08, item 4): the runtime's trace lines wait in a ring; a read of the log writes it first.
void (*dcs_runtime_flush_log)() = nullptr;
void dcs_flush_trace_log() { if (dcs_runtime_flush_log) dcs_runtime_flush_log(); }
void verify_transport(CheekyRuntimeCommandFn command, CheekyRuntimeSnapshotFn get,
''')
replace('tests/runtime_host_tests.cpp', '''        std::ifstream log(log_path);
        require(log.good(), "Read allocation diagnostics");''', '''        dcs_flush_trace_log();
        std::ifstream log(log_path);
        require(log.good(), "Read allocation diagnostics");''')
replace('tests/runtime_host_tests.cpp', '''    const auto log_count = [&](const char* text) {
        std::ifstream log(log_path);''', '''    const auto log_count = [&](const char* text) {
        dcs_flush_trace_log();
        std::ifstream log(log_path);''')
replace('tests/runtime_host_tests.cpp', '''                std::ifstream log(directory / "CheekyFoveatedDLSS-Standalone.log");
                const std::string value(''', '''                dcs_flush_trace_log();
                std::ifstream log(directory / "CheekyFoveatedDLSS-Standalone.log");
                const std::string value(''')
replace('tests/runtime_host_tests.cpp', '''        const auto get = proc<CheekyRuntimeSnapshotFn>(runtime, "CheekyRuntime_Snapshot");
''', '''        const auto get = proc<CheekyRuntimeSnapshotFn>(runtime, "CheekyRuntime_Snapshot");
        if (!dcs_stereo_record || GetProcAddress(runtime, "CheekyRuntime_FlushLog"))
            dcs_runtime_flush_log = proc<void (*)()>(runtime, "CheekyRuntime_FlushLog");
''')
# CheekyTests --dcs-trace-ring: the ring keeps every line, in append order, through overflows, lines longer than the ring,
# concurrent appends from several threads with flushes and no-wait flushes in between, and a no-wait flush refused while
# another thread holds the lock (its lines are written by the next flush).
replace('tests/openxr_calibration_tests.cpp', '#include "../src/dcs_status_block.hpp"\n', '#include "../src/dcs_status_block.hpp"\n#include "../src/dcs_trace_ring.hpp"\n#include <atomic>\n#include <cstdio>\n#include <mutex>\n#include <sstream>\n#include <string>\n')
replace('tests/openxr_calibration_tests.cpp', 'int run_dcs_quad_focus_env_tests() {', """int run_dcs_trace_ring_tests() {
    using cheeky::dcsvr::DcsTraceRing;
    using cheeky::dcsvr::dcs_trace_ring_try_flush;
    try {
        std::string out;
        std::vector<std::size_t> writes;
        const auto sink = [&](const char* data, std::size_t size) noexcept { out.append(data, size); writes.push_back(size); };
        {
            DcsTraceRing<16> ring;
            ring.append("aaaa\\n", 5, sink); ring.append("bbbb\\n", 5, sink); ring.append("cccc\\n", 5, sink);
            require(out.empty() && ring.pending() == 15U, "lines wait in the ring");
            ring.append("dddd\\n", 5, sink);
            require(out == "aaaa\\nbbbb\\ncccc\\n" && writes.size() == 1U && ring.pending() == 5U,
                "a line that does not fit writes the waiting ones first, in one write");
            ring.append("0123456789abcdefXYZ\\n", 20, sink);
            require(out == "aaaa\\nbbbb\\ncccc\\ndddd\\n0123456789abcdefXYZ\\n" && ring.pending() == 0U,
                "a line longer than the ring follows the waiting ones");
            const auto before = writes.size();
            ring.flush(sink);
            require(writes.size() == before, "an empty ring writes nothing");
        }
        {
            std::mutex mutex;
            DcsTraceRing<64> ring;
            out.clear();
            { std::lock_guard lock(mutex); ring.append("x\\n", 2, sink); }
            bool refused_once{}, refused_waiting{};
            mutex.lock();
            std::thread([&] {
                refused_once = !dcs_trace_ring_try_flush(mutex, 0U, [&] { ring.flush(sink); });
                refused_waiting = !dcs_trace_ring_try_flush(mutex, 20U, [&] { ring.flush(sink); });
            }).join();
            mutex.unlock();
            require(refused_once && refused_waiting && out.empty() && ring.pending() == 2U,
                "a no-wait flush is refused while another thread holds the lock, and keeps the line");
            require(dcs_trace_ring_try_flush(mutex, 0U, [&] { ring.flush(sink); }) && out == "x\\n",
                "the next flush writes it");
        }
        {
            // Four writers, a flusher and a no-wait flusher; the sequence number is taken under the lock, so the file must
            // hold 0..N-1 in order, and each writer's lines in its own order.
            constexpr unsigned writers = 4U, lines = 5000U;
            std::mutex mutex;
            DcsTraceRing<512> ring;
            std::string file;
            unsigned sequence{};
            const auto file_sink = [&](const char* data, std::size_t size) noexcept { file.append(data, size); };
            std::atomic<bool> stop{};
            std::vector<std::thread> threads;
            for (unsigned writer = 0; writer < writers; ++writer) threads.emplace_back([&, writer] {
                for (unsigned i = 0; i < lines; ++i) {
                    char line[64];
                    std::lock_guard lock(mutex);
                    const int n = std::snprintf(line, sizeof(line), "%u %u %u\\r\\n", sequence++, writer, i);
                    ring.append(line, static_cast<std::size_t>(n), file_sink);
                }
            });
            std::thread flusher([&] {
                while (!stop.load()) {
                    { std::lock_guard lock(mutex); ring.flush(file_sink); }
                    static_cast<void>(dcs_trace_ring_try_flush(mutex, 0U, [&] { ring.flush(file_sink); }));
                    std::this_thread::yield();
                }
            });
            for (auto& thread : threads) thread.join();
            stop.store(true);
            flusher.join();
            { std::lock_guard lock(mutex); ring.flush(file_sink); }
            std::istringstream in(file);
            unsigned expected{}, seq{}, writer{}, index{};
            std::vector<unsigned> next(writers, 0U);
            while (in >> seq >> writer >> index) {
                require(seq == expected, "the lines keep the order they were appended in");
                require(writer < writers && index == next[writer], "each writer's lines keep their order");
                ++next[writer]; ++expected;
            }
            require(expected == writers * lines, "no line is lost");
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "DCS trace ring: " << e.what() << '\\n';
        return 1;
    }
}
int run_dcs_quad_focus_env_tests() {""")
replace('tests/gaze_tests.cpp', '''    if (argc == 2 && std::strcmp(argv[1], "--dcs-quad-focus-env") == 0) {''', '''    if (argc == 2 && std::strcmp(argv[1], "--dcs-trace-ring") == 0) { int run_dcs_trace_ring_tests(); return run_dcs_trace_ring_tests(); }
    if (argc == 2 && std::strcmp(argv[1], "--dcs-quad-focus-env") == 0) {''')
replace('CMakeLists.txt', 'add_test(NAME DcsQuadFocusEnvTests COMMAND CheekyTests --dcs-quad-focus-env)', 'add_test(NAME DcsQuadFocusEnvTests COMMAND CheekyTests --dcs-quad-focus-env)\nadd_test(NAME DcsTraceRingTests COMMAND CheekyTests --dcs-trace-ring)')

# Production overhead audit 2026-12-08, item 6: the GPU timestamp sampling (every 125 ms, queries around the SR/NR passes)
# and the 10 Hz status publish run only while a reader is attached. The readers: whoever holds the status block's
# mapping (the OFXR panel, the engine module's DLSS repair, a tool: DcsStatusPublisher::reader_attached, found by the
# publisher's 100 ms check) and whoever asks for a snapshot (diagnostic_snapshot: the runtime's snapshot and report, the
# support report). diagnostic_note_reader keeps the sampling on for 3 s; the publisher's own snapshot does not count. The
# block is still made and filled once at the first check, so a reader that opens it at once finds a valid first read.
replace('tests/openxr_calibration_tests.cpp', '#include "../src/dcs_status_block.hpp"\n', '#include "../src/dcs_status_block.hpp"\n#include "../src/diagnostics.hpp"\n')
replace('src/diagnostics.hpp', '''[[nodiscard]] bool diagnostic_should_sample_gpu_time(
    DiagnosticGpuTiming timing
) noexcept;''', '''[[nodiscard]] bool diagnostic_should_sample_gpu_time(
    DiagnosticGpuTiming timing
) noexcept;
// DCS Control (audit 2026-12-08, item 6): the GPU timestamps are sampled only while a reader is attached. Called by
// whoever reads the diagnostics (diagnostic_snapshot does, unless told it is not a reader) and by the status
// publisher while the status block's mapping is held by a reader; sampling goes on for 3 s after the last call.
void diagnostic_note_reader() noexcept;
[[nodiscard]] bool diagnostic_reader_active() noexcept;''')
replace('src/diagnostics.hpp', '''[[nodiscard]] DiagnosticSnapshot diagnostic_snapshot(
    DiagnosticApi api
) noexcept;''', '''[[nodiscard]] DiagnosticSnapshot diagnostic_snapshot(
    DiagnosticApi api,
    bool counts_as_reader = true
) noexcept;''')
replace('src/diagnostics.cpp', '''bool diagnostic_should_sample_gpu_time(
    const DiagnosticGpuTiming timing
) noexcept {
    const auto now = steady_now_ns();''', '''namespace {
std::atomic<std::int64_t> last_reader_ns{};
constexpr std::int64_t reader_hold_ns = 3'000'000'000LL;
}

void diagnostic_note_reader() noexcept {
    last_reader_ns.store(steady_now_ns(), std::memory_order_release);
}

bool diagnostic_reader_active() noexcept {
    const auto last = last_reader_ns.load(std::memory_order_acquire);
    return last != 0 && steady_now_ns() - last <= reader_hold_ns;
}

bool diagnostic_should_sample_gpu_time(
    const DiagnosticGpuTiming timing
) noexcept {
    if (!diagnostic_reader_active()) return false; // DCS Control (audit 2026-12-08, item 6)
    const auto now = steady_now_ns();''')
replace('src/diagnostics.cpp', '''DiagnosticSnapshot diagnostic_snapshot(const DiagnosticApi api) noexcept {
    const auto& data = for_api(api);''', '''DiagnosticSnapshot diagnostic_snapshot(const DiagnosticApi api, const bool counts_as_reader) noexcept {
    if (counts_as_reader) diagnostic_note_reader();
    const auto& data = for_api(api);''')

# Item 4, crash path: the vectored exception handler of the hook diagnostics (hooks.cpp, HOOKDBG) writes the trace ring
# before it logs a fault, through a hook the runtime sets (the other modules that define trace_event have no ring).
replace('src/runtime.hpp', '#include <cstdint>\n', '#include <atomic>\n#include <cstdint>\n')
replace('src/runtime.hpp', 'void close_trace_log() noexcept;\n', 'void close_trace_log() noexcept;\n// DCS Control (audit 2026-12-08, item 4): set by the runtime, whose trace lines wait in a ring; the crash handler calls it.\ninline std::atomic<void (*)() noexcept> trace_crash_flush{nullptr};\n')
replace('src/hooks.cpp', '''    struct ReportingReset { bool& flag; ~ReportingReset() { flag = false; } } reset{reporting};
''', '''    struct ReportingReset { bool& flag; ~ReportingReset() { flag = false; } } reset{reporting};
    if (const auto flush_trace = trace_crash_flush.load(std::memory_order_acquire)) flush_trace(); // DCS Control: the trace lines before the fault
''')

# D3D12Core.dll mapped low (2026-12-16): no room for MinHook's trampolines, so no DLSS 5 and no transport worker for a whole
# session (src/dcs_near_block.hpp has the story). Two 64 KB blocks of address space are kept near the DLL when Windows maps
# it among the heaps, in the loader notification the hook diagnostics already have, and given back when MinHook needs
# them. The observer logs which method failed, where and why, once per change, and without room tries again every 30 s.
# The same for _nvngx.dll and nvngx_dlss*.dll (the DLSS hooks, install_direct_hook). When D3D12Core.dll is low, the
# interception worker logs once what lies in the 4 MB below our runtime, where Windows would have put it.
# Tests: CheekyNrObserverTests --near-block, --near-block-low, --near-block-none; CheekyCoreDiscoveryTests low-ngx.
shutil.copyfile(root / 'patches/cheeky/dcs_near_block.hpp', source / 'src/dcs_near_block.hpp')
shutil.copyfile(root / 'patches/cheeky/dcs_near_block_tests.cpp', source / 'tests/dcs_near_block_tests.cpp')
replace(hooks, '#include "dcs_log_roll.hpp"\n', '#include "dcs_log_roll.hpp"\n#include "dcs_near_block.hpp"\n')
replace(hooks, '#include <mutex>\n#include <vector>\n', '#include <mutex>\n#include <vector>\nextern "C" IMAGE_DOS_HEADER __ImageBase; // DCS Control: this DLL (log_memory_below_runtime)\n')
replace(hooks, '''    const auto& entry = reason == 1U ? data->loaded : data->unloaded;
''', '''    const auto& entry = reason == 1U ? data->loaded : data->unloaded;
    // DCS Control: under the loader lock, VirtualQuery / VirtualAlloc / VirtualFree only; logged by the worker's drain.
    if (entry.base_dll_name != nullptr)
        cheeky::dcsvr::dcs_near_blocks.on_loader(reason, entry.base_dll_name->buffer,
            entry.base_dll_name->length / sizeof(wchar_t), entry.dll_base, entry.size_of_image);
''')
replace(hooks, '''            static_cast<unsigned long>(event.size_of_image)
        );
    }
}

void install_hook_debug_diagnostics() noexcept {''', '''            static_cast<unsigned long>(event.size_of_image)
        );
    }
    const char* low_name{};
    void* low_image{};
    unsigned kept_blocks{};
    while (cheeky::dcsvr::dcs_near_blocks.take_log(low_name, low_image, kept_blocks)) // DCS Control
        trace_event("%s is loaded at %p, outside the usual DLL range: %u of 2 address blocks of 64 KB kept near it for the %s",
            low_name, low_image, kept_blocks, low_name == cheeky::dcsvr::dcs_d3d12core ? "D3D12 observer" : "DLSS hooks");
}

// DCS Control: D3D12Core.dll is low, so something held a part of its place just below this DLL: what lies there now.
void log_memory_below_runtime() noexcept {
    const auto runtime = reinterpret_cast<std::uintptr_t>(&__ImageBase);
    trace_event("Memory map of the 4 MB below Cheeky's runtime at %p, lowest first (D3D12Core.dll is loaded low)",
        static_cast<void*>(&__ImageBase));
    cheeky::dcsvr::dcs_memory_map(runtime - 0x400000U, runtime, [](const cheeky::dcsvr::DcsMemoryPiece& piece) noexcept {
        trace_event("Memory map: %p to %p %s, %llu KB, committed %llu KB, allocation %p, protection 0x%lX %ls",
            reinterpret_cast<void*>(piece.from), reinterpret_cast<void*>(piece.to), piece.kind(),
            static_cast<unsigned long long>((piece.to - piece.from) / 1024U),
            static_cast<unsigned long long>(piece.committed / 1024U), piece.allocation, piece.protect, piece.file);
    });
}

void install_hook_debug_diagnostics() noexcept {''')
replace(hooks, '''    if (status >= 0) {
        hook_debug_loader_cookie.store(cookie, std::memory_order_release);
    }
''', '''    if (status >= 0) {
        hook_debug_loader_cookie.store(cookie, std::memory_order_release);
        cheeky::dcsvr::dcs_near_blocks.check_loaded(); // DCS Control: the DLLs may be there already
    }
''')
replace(hooks, '''    drain_hook_debug_loader_events();
    const auto veh = hook_debug_veh.exchange(nullptr, std::memory_order_acq_rel);''', '''    drain_hook_debug_loader_events();
    cheeky::dcsvr::dcs_near_blocks.forget(); // DCS Control: no notification, no news of an unload
    const auto veh = hook_debug_veh.exchange(nullptr, std::memory_order_acq_rel);''')
replace(hooks, '''WaitForSingleObject(event, 250U) == WAIT_TIMEOUT) {
        drain_hook_debug_loader_events();
''', '''WaitForSingleObject(event, 250U) == WAIT_TIMEOUT) {
        drain_hook_debug_loader_events();
        if (cheeky::dcsvr::dcs_near_blocks.take_map()) log_memory_below_runtime(); // DCS Control: once per session
''')
replace(hooks, '''    const auto create_result = MH_CreateHook(target, detour, &trampoline);
    trace_event(
        "HOOKDBG MinHook create export=%s target=%p result=%d(%s) trampoline=%p",
        export_name, target, static_cast<int>(create_result),
        hook_debug_minhook_status_name(create_result), trampoline
    );
''', '''    // DCS Control: without room near a low DLL, a block kept since it was loaded is given back for the hook.
    unsigned released_blocks{};
    const auto create_result = cheeky::dcsvr::dcs_near_blocks.create_hook(target, released_blocks, [&]() noexcept {
        return MH_CreateHook(target, detour, &trampoline);
    });
    trace_event(
        "HOOKDBG MinHook create export=%s target=%p result=%d(%s) trampoline=%p",
        export_name, target, static_cast<int>(create_result),
        hook_debug_minhook_status_name(create_result), trampoline
    );
    if (released_blocks)
        trace_event("DLSS hooks: %u kept address block(s) given back for the hook at %p", released_blocks, target);
''')
observer = 'src/graphics_observer.cpp'
replace(observer, '#include "d3d12_native.hpp"\n', '#include "d3d12_native.hpp"\n#include "dcs_near_block.hpp"\n')
replace(observer, '''std::size_t method_count{}; // Protected by install_mutex; callbacks use atomics.
''', '''std::size_t method_count{}; // Protected by install_mutex; callbacks use atomics.
// DCS Control: why the last installation failed, for one log line per change. Protected by install_mutex.
struct InstallFailure {
    void* target{};
    const char* step{};
    const char* reason{};
    unsigned released{}; // kept blocks given back for it (dcs_near_block.hpp)
    bool operator==(const InstallFailure& other) const noexcept {
        return target == other.target && step == other.step && std::strcmp(reason ? reason : "", other.reason ? other.reason : "") == 0;
    }
};
InstallFailure install_failure{}, logged_failure{};
unsigned failed_tries{};
std::atomic<bool> install_no_room{}; // the last installation failed for want of address space near the target
bool install_failed(void* target, const char* step, const char* reason, unsigned released = 0U) noexcept {
    install_failure = {target, step, reason, released};
    return false;
}
''')
replace(observer, '#include <atomic>\n', '#include <atomic>\n#include <cstring>\n')
replace(observer, 'if (method_hooks[index].handler != handler) return false;', 'if (method_hooks[index].handler != handler) return install_failed(target, "lookup", "already hooked as another method");')
replace(observer, 'if (method_count == max_method_hooks) return false;', 'if (method_count == max_method_hooks) return install_failed(target, "lookup", "no hook slot left");')
replace(observer, '''        if (MH_CreateHook(target, reinterpret_cast<void*>(entries[index]), &trampoline) != MH_OK) return false;
''', '''        // DCS Control: without room near the target, a block kept since D3D12Core.dll was loaded is given back for it.
        unsigned released{};
        const auto created = cheeky::dcsvr::dcs_near_blocks.create_hook(target, released, [&]() noexcept {
            return MH_CreateHook(target, reinterpret_cast<void*>(entries[index]), &trampoline);
        });
        if (released && created == MH_OK)
            trace_event("D3D12 observer: %u kept address block(s) given back for the hook at %p", released, target);
        if (created != MH_OK) {
            if (created == MH_ERROR_MEMORY_ALLOC) install_no_room = true;
            return install_failed(target, "create", MH_StatusToString(created), released);
        }
''')
replace(observer, 'if (result != MH_OK && result != MH_ERROR_ENABLED) return false;\n', 'if (result != MH_OK && result != MH_ERROR_ENABLED) return install_failed(target, "enable", MH_StatusToString(result));\n')
replace(observer, '''    const auto before = method_count;
''', '''    const auto before = method_count;
    install_no_room = false;
''')
replace(observer, '''        log_error("Could not install all D3D12 observer methods for this object family");
        return false;
    }
    ready = true;
''', '''        // DCS Control: once per change (it was the same line at every try, without the reason).
        ++failed_tries;
        if (!(install_failure == logged_failure)) {
            logged_failure = install_failure;
            constexpr std::array<const char*, 5> names{"ExecuteCommandLists", "Reset", "CopyResource", "CopyTextureRegion", "ResolveSubresource"};
            std::size_t failed{};
            while (failed + 1U < targets.size() && targets[failed] != install_failure.target) ++failed;
            log_error("Could not install all D3D12 observer methods for this object family");
            trace_event("D3D12 observer: method %zu of 5 (%s) at %p not hooked: %s: %s; kept address blocks given back: %u; next try in %llu s",
                failed + 1U, names[failed], install_failure.target, install_failure.step, install_failure.reason, install_failure.released,
                static_cast<unsigned long long>(cheeky::dcsvr::dcs_observer_retry_ms(install_no_room.load()) / 1000U));
        }
        return false;
    }
    ready = true;
    cheeky::dcsvr::dcs_near_blocks.release_rest(targets[0]);
    if (failed_tries) trace_event("D3D12 observer: installed after %u failed tries", failed_tries);
    failed_tries = 0U;
    logged_failure = {};
''')
replace(observer, '''        bool attempted{}, succeeded{}, hooks_ready{};
''', '''        bool attempted{}, succeeded{}, hooks_ready{};
        std::uint64_t retry_ms{1000U}; // DCS Control: dcs_observer_retry_ms
''')
replace(observer, 'if (cached->attempted && cached->hooks_ready == ready.load() && now - cached->attempted_at < 1000U)',
    'if (cached->attempted && cached->hooks_ready == ready.load() && now - cached->attempted_at < cached->retry_ms)')
replace(observer, '''    cached->attempted_at = now;
''', '''    cached->attempted_at = now;
    install_no_room = false;
''')
replace(observer, '''    cached->hooks_ready = ready.load();
''', '''    cached->hooks_ready = ready.load();
    cached->retry_ms = cheeky::dcsvr::dcs_observer_retry_ms(!cached->succeeded && install_no_room.load());
''')
observer_tests = 'tests/nr_observer_tests.cpp'
replace(observer_tests, '''namespace cheeky::foveated_dlss {
void log_info''', '''#include <cstdarg>
#include <string>
#include <vector>
std::vector<std::string> dcs_test_log; // DCS Control: the trace lines, for tests/dcs_near_block_tests.cpp
int run_dcs_near_block_tests(const char* mode);
namespace cheeky::foveated_dlss {
void log_info''')
replace(observer_tests, 'void trace_event(const char*, ...) noexcept {}\n', '''void trace_event(const char* format, ...) noexcept {
    char line[1024]{};
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    if (dcs_test_log.size() < 1000U) dcs_test_log.emplace_back(line);
}
''')
replace(observer_tests, '#include <chrono>\n', '#include <chrono>\n#include <mutex>\n')
replace(observer_tests, '''int main(int argc, char** argv) {
''', '''int main(int argc, char** argv) {
    if (argc==2 && std::strncmp(argv[1],"--near-block",12)==0) return run_dcs_near_block_tests(argv[1]);
''')
replace('CMakeLists.txt', '    tests/nr_observer_tests.cpp tests/nr_lifetime_tests.cpp', '    tests/nr_observer_tests.cpp tests/dcs_near_block_tests.cpp tests/nr_lifetime_tests.cpp')
replace('CMakeLists.txt', '''add_test(NAME CheekyNrObserverOpaqueVR COMMAND CheekyNrObserverTests --opaque-vr)
''', '''add_test(NAME CheekyNrObserverOpaqueVR COMMAND CheekyNrObserverTests --opaque-vr)
# DCS Control: hooks near a D3D12Core.dll that Windows mapped among the heaps (77: Windows mapped it as usual).
foreach(mode near-block near-block-low near-block-none)
    add_test(NAME DcsObserver-${mode} COMMAND CheekyNrObserverTests --${mode})
endforeach()
set_tests_properties(DcsObserver-near-block-low DcsObserver-near-block-none PROPERTIES SKIP_RETURN_CODE 77)
''')

# The DLSS hooks on a low nvngx_dlss.dll, end to end: the real runtime, its loader notification and its worker.
shutil.copyfile(root / 'patches/cheeky/dcs_low_ngx_test.inc', source / 'tests/dcs_low_ngx_test.inc')
discovery_tests = 'tests/core_discovery_tests.cpp'
replace(discovery_tests, '''void test_dx12_ota(const wchar_t* runtime_path, const wchar_t* fixture_path) {
''', '''#include "dcs_low_ngx_test.inc"
void test_dx12_ota(const wchar_t* runtime_path, const wchar_t* fixture_path) {
''')
replace(discovery_tests, '''        if (std::wstring(argv[1]) == L"dx12-ota") {
''', '''        if (std::wstring(argv[1]) == L"low-ngx") return test_low_ngx(argv[2], argv[3]);
        if (std::wstring(argv[1]) == L"dx12-ota") {
''')
replace('cmake/Standalone.cmake', '''            $<TARGET_FILE:CheekyFoveatedDLSSRuntime> $<TARGET_FILE:CheekyFakeNGX> unused)
    endforeach()
''', '''            $<TARGET_FILE:CheekyFoveatedDLSSRuntime> $<TARGET_FILE:CheekyFakeNGX> unused)
    endforeach()
    add_test(NAME DcsLowNgx COMMAND CheekyCoreDiscoveryTests low-ngx
        $<TARGET_FILE:CheekyFoveatedDLSSRuntime> $<TARGET_FILE:CheekyFakeNGX> unused)
    set_tests_properties(DcsLowNgx PROPERTIES SKIP_RETURN_CODE 77) # Windows mapped the DLL as usual
''')

# Review 2026-12-22 (tests/dcs_layer_fix_tests.inc, one scenario a process).
shutil.copyfile(root / 'patches/cheeky/dcs_layer_fix_tests.inc', source / 'tests/dcs_layer_fix_tests.inc')
replace('tests/runtime_host_tests.cpp', '#include "dcs_feature_reuse_tests.inc"\n',
    '#include "dcs_feature_reuse_tests.inc"\n#include "dcs_layer_fix_tests.inc"\n')
replace('tests/runtime_host_tests.cpp', '''            else if (arg.starts_with("--transport-dcs-reuse")) {''',
'''            else if (arg.starts_with("--transport-dcs-layer-")) { // DCS Control: dcs_layer_fix_tests.inc
                transport = dx11 = dcs_deferred_mode = true;
                dcs_layer_fix_scenario = argv[i] + 22;
                SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_WARM_FRAMES", L"0");
                SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_WARM_MS", L"0");
                if (arg.ends_with("held-reset-worker")) SetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_TEST_QUEUE_FAIL_AT", L"8");
            }
            else if (arg.starts_with("--transport-dcs-reuse")) {''')
replace('tests/runtime_host_tests.cpp', '''        if (dcs_reuse_scenario >= 0) { // DCS Control (F): dcs_feature_reuse_tests.inc
''', '''        if (dcs_layer_fix_scenario) { // DCS Control: dcs_layer_fix_tests.inc
            verify_dcs_layer_fix(command, attachment, device11.Get(), context11.Get(), fake_ngx,
                directory / "CheekyFoveatedDLSS-Standalone.log", bin);
            detach(attachment);
            printf("PASS: DCS layer fix: %s\\n", dcs_layer_fix_scenario);
            return 0;
        }
        if (dcs_reuse_scenario >= 0) { // DCS Control (F): dcs_feature_reuse_tests.inc
''')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuse COMMAND CheekyRuntimeHostTests --transport-dcs-reuse)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuse COMMAND CheekyRuntimeHostTests --transport-dcs-reuse)
    foreach(name idle-motion held-reset held-reset-worker create-retry create-retry-transport nr-init-failed nr-create-failed)
        add_test(NAME DcsLayerFix-${name} COMMAND CheekyRuntimeHostTests --transport-dcs-layer-${name})
    endforeach()
''')
# The profiles without Quad Views: DCS Control's runtime against the release's (tests/dcs_stereo_tests.inc). The record's
# child process loads the runtime DCSC_TEST_RUNTIME names; the release's has no CheekyRuntime_FlushLog.
shutil.copyfile(root / 'patches/cheeky/dcs_stereo_tests.inc', source / 'tests/dcs_stereo_tests.inc')
replace('tests/runtime_host_tests.cpp', '#include "dcs_layer_fix_tests.inc"\n',
    '#include "dcs_layer_fix_tests.inc"\n#include "dcs_stereo_tests.inc"\n')
replace('tests/runtime_host_tests.cpp', '#include <stdexcept>\n', '#include <sstream>\n#include <stdexcept>\n')
replace('cmake/Standalone.cmake', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuse COMMAND CheekyRuntimeHostTests --transport-dcs-reuse)
''', '''    add_test(NAME CheekyRuntimeStandalone-TransportDcsReuse COMMAND CheekyRuntimeHostTests --transport-dcs-reuse)
    add_test(NAME DcsStereoParity COMMAND CheekyRuntimeHostTests --dcs-stereo-parity)
    set_tests_properties(DcsStereoParity PROPERTIES TIMEOUT 1300)
''')
replace('tests/runtime_host_tests.cpp', '''            else if (arg.starts_with("--transport-dcs-layer-")) {''',
'''            else if (arg == "--dcs-stereo-parity") dcs_stereo_parity = true; // DCS Control: dcs_stereo_tests.inc
            else if (arg == "--transport-dcs-stereo-record") transport = dx11 = dcs_stereo_record = true;
            else if (arg.starts_with("--transport-dcs-layer-")) {''')
replace('tests/runtime_host_tests.cpp', '''        const auto directory = bin / "runtime-host-test-data" /
''', '''        if (dcs_stereo_parity) return run_dcs_stereo_parity(bin);
        const auto directory = bin / "runtime-host-test-data" /
''')
replace('tests/runtime_host_tests.cpp', '''        auto runtime_path = bin / "CheekyFoveatedDLSS" / "CheekyFoveatedDLSSRuntime.dll";
''', '''        auto runtime_path = bin / "CheekyFoveatedDLSS" / "CheekyFoveatedDLSSRuntime.dll";
        if (dcs_stereo_record) runtime_path = dcs_stereo_environment(L"DCSC_TEST_RUNTIME");
''')
replace('tests/runtime_host_tests.cpp', '''        if (dcs_layer_fix_scenario) { // DCS Control: dcs_layer_fix_tests.inc
''', '''        if (dcs_stereo_record) { // DCS Control: dcs_stereo_tests.inc
            record_dcs_stereo(command, get, attachment, device11.Get(), context11.Get(), fake_ngx, bin,
                dcs_stereo_environment(L"DCSC_TEST_RECORD"));
            detach(attachment);
            return 0;
        }
        if (dcs_layer_fix_scenario) { // DCS Control: dcs_layer_fix_tests.inc
''')
# The calibration tests wait 3 to 10 s of wall clock for readbacks to finish, and end the wait as soon as they have. Beside
# other work on the PC that was too short (CheekyGazeTests, "All submitted D3D12 captures must finish verification",
# 2026-12-25): up to a minute now, the checks after the waits unchanged.
for name, count in (('eye_calibration_tests.cpp', 9), ('openxr_calibration_tests.cpp', 10)):
    path = source / 'tests' / name
    value, found = re.subn(r'GetTickCount64\(\) \+ (?:3000|5000|10000);', 'GetTickCount64() + 60000;', path.read_text(encoding='utf-8'))
    if found != count:
        raise RuntimeError(f'tests/{name}: expected {count} waits, found {found}')
    path.write_text(value, encoding='utf-8', newline='\n')
# The same for the pipelined captures, which counted frames (100 of 2 ms, "Alternating single-eye renders must calibrate
# across XR intervals", 2026-12-25): at least as many frames as before, and more, for up to a minute, until the result is there.
replace('tests/openxr_calibration_tests.cpp', '''    auto support = support_images ? request_calibration_images(true) : CalibrationImageRequestPtr{};
    // Matches the BG3 trace: A, XR release on another thread, B, XR end.
    for (unsigned i = 0; i < 100; ++i) render(false, false, false);
''', '''    auto support = support_images ? request_calibration_images(true) : CalibrationImageRequestPtr{};
    const auto render_until = [](unsigned frames, auto draw, auto done) { // DCS Control
        const auto end = GetTickCount64() + 60000;
        for (unsigned i = 0; i < frames || (!done() && GetTickCount64() < end); ++i) draw(i);
    };
    // Matches the BG3 trace: A, XR release on another thread, B, XR end.
    render_until(100, [&](unsigned) { render(false, false, false); }, [] {
        return eye_calibration_stats().applied > 0 && stereo_eye_assignment(9101).calibrated && stereo_eye_assignment(9101).eye_index == 0; });
''')
replace('tests/openxr_calibration_tests.cpp', '''    for (unsigned i = 0; i < 100; ++i) render(true, false, false, 1 + i % 2);
''', '''    render_until(100, [&](unsigned i) { render(true, false, false, 1 + i % 2); }, [&] {
        return eye_calibration_stats().valid > warm.valid && stereo_eye_assignment(9101).eye_index == 1; });
''')
replace('tests/openxr_calibration_tests.cpp', '''    for (unsigned i = 0; i < 100; ++i) render(false, false, true);
''', '''    render_until(100, [&](unsigned) { render(false, false, true); }, [] {
        return eye_calibration_stats().valid && stereo_eye_assignment(9101).shared_source && !stereo_eye_assignment(9102).calibrated; });
''')
replace('tests/openxr_calibration_tests.cpp', '''    for (unsigned i = 0; i < 40; ++i) render(false, false, false);
    require(stereo_eye_assignment(9101).calibrated, ''', '''    render_until(40, [&](unsigned) { render(false, false, false); }, [] { return stereo_eye_assignment(9101).calibrated; });
    require(stereo_eye_assignment(9101).calibrated, ''')
replace('tests/openxr_calibration_tests.cpp', '''    for (unsigned i = 0; i < 16; ++i) {
        layer.projection_mode = i % 3;
        render(false);
    }
''', '''    const auto end = GetTickCount64() + 60000; // DCS Control
    for (unsigned i = 0; i < 16 || (!stereo_eye_assignment(9101).calibrated && GetTickCount64() < end); ++i) {
        layer.projection_mode = i % 3;
        render(false);
    }
''')
replace('tests/openxr_calibration_tests.cpp', '''    for (unsigned i = 0; i < 16; ++i)
        render(true);
''', '''    for (unsigned i = 0; i < 16 || (stereo_eye_assignment(9101).eye_index != 1 && GetTickCount64() < end); ++i)
        render(true);
''')
# The DLSS 5 key without Quad Views and without foveated DLSS: the view goes from the private DX12 DLSS to the game's own
# and back, and either starts its history again (dcs_key_handover.hpp). Fixture: --transport-dcs-exposure.
shutil.copyfile(root / 'patches/cheeky/dcs_key_handover.hpp', source / 'src/dcs_key_handover.hpp')
replace('src/hooks.cpp', '#include "dcs_quad_focus_env.hpp"\n', '#include "dcs_quad_focus_env.hpp"\n#include "dcs_key_handover.hpp"\n')
replace('src/hooks.cpp', '''NgxResult evaluate_d3d11_impl(const D3D11RuntimeCallbacks& runtime,
''', '''cheeky::dcsvr::DcsKeyHandover dcs_key_handover; // DCS Control

// DCS Control: the game's own DLSS draws this frame; see dcs_key_handover.hpp.
struct DcsKeyHandoverScope {
    NgxParameters* bag{};
    unsigned saved{};
    DcsKeyHandoverScope(const NgxHandle* const handle, const NgxParameters* const parameters) noexcept {
        const auto taken = dcs_key_handover.game_frame(handle);
        if (!taken.from_transport) return;
        const auto view = static_cast<DlssViewId>(reinterpret_cast<std::uintptr_t>(handle));
        skip_dlss_nr_history(view);
        skip_d3d12_history(view);
        skip_d3d12_history(peripheral_dlaa_view_id(view));
        if (taken.reset_game && parameters != nullptr && ngx_succeeded(parameters->Get("Reset", &saved))) {
            bag = const_cast<NgxParameters*>(parameters);
            bag->Set("Reset", 1U);
        }
    }
    ~DcsKeyHandoverScope() { if (bag != nullptr) bag->Set("Reset", saved); }
};

NgxResult evaluate_d3d11_impl(const D3D11RuntimeCallbacks& runtime,
''')
replace('src/hooks.cpp', '''        if (NgxResult kept{}; dcs_deferred_keep_transport(runtime, context, handle, parameters, settings, kept)) return kept;
''', '''        if (NgxResult kept{}; dcs_deferred_keep_transport(runtime, context, handle, parameters, settings, kept)) return kept;
        DcsKeyHandoverScope dcs_handover{handle, parameters}; // DCS Control
''', count=2)
replace('src/hooks.cpp', '''        auto native_sr = [&]() noexcept { return original(context, handle, parameters, callback); };
''', '''        bool dcs_game_drew{};
        auto native_sr = [&]() noexcept { dcs_game_drew = true; return original(context, handle, parameters, callback); };
''', count=2)
replace('src/hooks.cpp', '''            dcs_deferred_transport_ok(handle); // DCS VR Control: ends a run of transport failures.
''', '''            dcs_deferred_transport_ok(handle); // DCS VR Control: ends a run of transport failures.
            if (!settings.enabled && !cheeky::dcsvr::dcs_quad_focus_env())
                dcs_key_handover.transport_frame(handle, dcs_game_drew); // DCS Control
''', count=2)
# A create that fails on demand (0xBAD00009), and every create asked for.
replace('tests/fake_ngx.cpp', '''bool require_feature_path{};
''', '''bool require_feature_path{};
bool fail_creates{}; std::atomic<unsigned> create_attempts{}; // DCS Control
''')
replace('tests/fake_ngx.cpp', '''EXPORT unsigned CheekyFakeInitializations()''', '''EXPORT void CheekyFakeFailCreates(bool fail) { fail_creates = fail; }
EXPORT unsigned CheekyFakeCreateAttempts() { return create_attempts.load(); }
EXPORT unsigned CheekyFakeInitializations()''')
for signature in ('NVSDK_NGX_D3D11_CreateFeature(ID3D11DeviceContext* context,', 'NVSDK_NGX_D3D12_CreateFeature(ID3D12GraphicsCommandList* list,'):
    replace('tests/fake_ngx.cpp', signature + ''' unsigned feature, NgxParameters* params, NgxHandle** out) {
''', signature + ''' unsigned feature, NgxParameters* params, NgxHandle** out) {
    ++create_attempts;
    if (fail_creates) return 0xBAD00009U;
''')
# Motion pass caches and bindings (WARP).
motion_tests = 'tests/motion_resample_tests.cpp'
replace('CMakeLists.txt', 'add_test(NAME DcsTraceRingTests COMMAND CheekyTests --dcs-trace-ring)\n',
    'add_test(NAME DcsTraceRingTests COMMAND CheekyTests --dcs-trace-ring)\n'
    'add_test(NAME DcsMotionResampleTests COMMAND CheekyTests --motion-resample)\n')
replace(motion_tests, '''} // namespace
int run_motion_resample_tests() {''', '''// DCS Control: more finished sources than the pool holds, then the one in use still gets its pass back each frame.
void run_reuse12() {
    ComPtr<IDXGIFactory4> factory; check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    ComPtr<IDXGIAdapter> adapter; check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
    ComPtr<ID3D12Device> device; check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC q{}; check(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)));
    ComPtr<ID3D12Fence> fence; check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    UINT64 value{};
    const auto frame = [&](ID3D12Resource* source) {
        ComPtr<ID3D12CommandAllocator> allocator;
        check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
        ComPtr<ID3D12GraphicsCommandList> list;
        check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
        ComPtr<ID3D12Resource> output = prepare_crop_motion12(list.Get(), source, base_x, base_y, crop_width, crop_height,
            CropMotionOffset{1, 1}, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, crop_width, crop_height);
        require(output != nullptr, "DX12 vector pass creation failed");
        check(list->Close());
        ID3D12CommandList* lists[]{list.Get()}; queue->ExecuteCommandLists(1, lists);
        crop_motion12_submitted(queue.Get(), 1, lists); collect_crop_motion12();
        check(queue->Signal(fence.Get(), ++value)); check(fence->SetEventOnCompletion(value, nullptr));
        collect_crop_motion12();
        return output;
    };
    std::vector<ComPtr<ID3D12Resource>> outputs; // held: an address never comes back for another texture
    unsigned made{};
    for (unsigned index = 0; index < 21U; ++index) {
        D3D12_RESOURCE_DESC desc{}; desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = width; desc.Height = height; desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1; desc.Format = DXGI_FORMAT_R32G32_FLOAT;
        D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        ComPtr<ID3D12Resource> source;
        check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&source)));
        for (unsigned repeat = 0; repeat < (index == 20U ? 10U : 1U); ++repeat) {
            auto output = frame(source.Get());
            bool known{};
            for (const auto& earlier : outputs) known |= earlier == output;
            if (!known) { outputs.push_back(output); if (index == 20U) ++made; }
        }
    }
    release_crop_motion12();
    std::cout << "DX12 motion pass: 10 frames of the 21st source made " << made << " pass(es)\\n";
    require(made == 1U, "The source in use rebuilds its DX12 motion pass every frame");
}
} // namespace
int run_motion_resample_tests() {''')
replace(motion_tests, 'run_depth_crop12(); run11(); run12();', 'run_depth_crop12(); run11(); run12(); run_reuse12();')
replace(motion_tests, '''ComPtr<ID3D12Resource> buffer(ID3D12Device* device, UINT64 bytes, D3D12_HEAP_TYPE type) {''', '''// DCS Control: a source the game still has bound for writing is read all the same, and its bindings come back.
void run_bound11() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &device, nullptr, &context));
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width; desc.Height = height; desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R32G32_FLOAT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS;
    const auto data = source_data();
    const D3D11_SUBRESOURCE_DATA initial{data.data(), width * sizeof(Vector), 0};
    ComPtr<ID3D11Texture2D> source;
    check(device->CreateTexture2D(&desc, &initial, &source));
    ComPtr<ID3D11RenderTargetView> target; check(device->CreateRenderTargetView(source.Get(), nullptr, &target));
    ComPtr<ID3D11UnorderedAccessView> uav; check(device->CreateUnorderedAccessView(source.Get(), nullptr, &uav));
    for (const int slot : {-1, 0, 3}) { // render target, compute UAV 0 (the pass's own slot) and 3
        if (slot < 0) context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        else context->CSSetUnorderedAccessViews(static_cast<UINT>(slot), 1, uav.GetAddressOf(), nullptr);
        auto pass = create_crop_motion11(context.Get(), source.Get(), base_x, base_y,
            crop_width, crop_height, CropMotionOffset{-4, -8}, crop_width, crop_height);
        require(bool(pass), "DX11 vector pass creation failed");
        if (slot < 0) {
            ComPtr<ID3D11RenderTargetView> bound;
            context->OMGetRenderTargets(1, &bound, nullptr);
            require(bound == target, "The game's render target is not bound any more");
            context->OMSetRenderTargets(0, nullptr, nullptr);
        } else {
            ComPtr<ID3D11UnorderedAccessView> bound;
            context->CSGetUnorderedAccessViews(static_cast<UINT>(slot), 1, &bound);
            require(bound == uav, "The game's compute UAV is not bound any more");
            ID3D11UnorderedAccessView* none{};
            context->CSSetUnorderedAccessViews(static_cast<UINT>(slot), 1, &none, nullptr);
        }
        auto staging_desc = desc;
        staging_desc.Width = crop_width; staging_desc.Height = crop_height;
        staging_desc.BindFlags = 0; staging_desc.Usage = D3D11_USAGE_STAGING; staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        check(device->CreateTexture2D(&staging_desc, nullptr, &staging));
        context->CopyResource(staging.Get(), crop_motion_resource(pass));
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
        verify(mapped.pData, mapped.RowPitch, crop_width, crop_height, CropMotionOffset{-4, -8});
        context->Unmap(staging.Get(), 0);
    }
    release_crop_motion11();
}
ComPtr<ID3D12Resource> buffer(ID3D12Device* device, UINT64 bytes, D3D12_HEAP_TYPE type) {''')
replace(motion_tests, 'run11(); run12();', 'run11(); run_bound11(); run12();')

# The crop-motion caches (layers-cheeky #1, #2): a full D3D12 pool drops its oldest finished pass, so the source in use
# keeps its pass; an idle release gives back every finished pass and the finished mission's motion textures with it.
replace('src/crop_motion.cpp', '''        if (available12.size() < 16) available12.push_back(pass);
''', '''        if (available12.size() >= 16) available12.pop_front(); // DCS Control: the newest stay, not the first 16 ever
        available12.push_back(pass);
''')
# The D3D11 crop-motion pass reads its source even when the game still has it bound for writing (layers-cheeky #4).
replace('src/crop_motion.cpp', '#include "crop_motion.hpp"\n', '#include "crop_motion.hpp"\n#include "d3d11_write_bindings.hpp"\n')
replace('src/crop_motion.cpp', '''    ComPtr<ID3D11ComputeShader> old_shader;
''', '''    // DCS Control: D3D11 binds NULL for an SRV whose resource is still bound for writing. The pass's own save and restore
    // below run inside this scope.
    D3D11WriteBindingsScope write_bindings{context};
    ComPtr<ID3D11ComputeShader> old_shader;
''')
# The private SR history restarts after a frame the transport did not evaluate (layers-cheeky #5), as DLSS 5's does.
replace(transport, '''    // DCS VR Control: SR only (the caller holds NR off and has reset its history).
''', '''    // DCS Control: whichever way this frame ends without a submitted private SR evaluation, the next one resets.
    struct SrHistoryGuard {
        DlssViewId view_id;
        bool evaluated{};
        ~SrHistoryGuard() {
            if (evaluated) return;
            skip_d3d12_history(view_id);
            skip_d3d12_history(peripheral_dlaa_view_id(view_id));
        }
    } sr_history{view_id};
    // DCS VR Control: SR only (the caller holds NR off and has reset its history).
''')
replace(transport, '''        view->unordered = true;
        release(context4);
        return reject_transport(D3D11TransportStatus::synchronization_failed);
    }
    if (!ngx_succeeded(result)) {
''', '''        view->unordered = true;
        release(context4);
        return reject_transport(D3D11TransportStatus::synchronization_failed);
    }
    sr_history.evaluated = true;
    if (!ngx_succeeded(result)) {
''')
# A private feature that cannot be created waits before the next try (layers-cheeky #6, dcs_create_retry.hpp).
shutil.copyfile(root / 'patches/cheeky/dcs_create_retry.hpp', source / 'src/dcs_create_retry.hpp')
replace('src/d3d12_backend.cpp', '#include "dcs_feature_reuse.hpp"\n', '#include "dcs_feature_reuse.hpp"\n#include "dcs_create_retry.hpp"\n')
replace('src/d3d12_backend.cpp', '''    const void* dcs_device{}; // DCS Control (F): the private feature's device (identity only)
};
''', '''    const void* dcs_device{}; // DCS Control (F): the private feature's device (identity only)
    cheeky::dcsvr::DcsCreateRetry create_retry{}; // DCS Control: of failed_key's create
    CanonicalFeatureKey failed_key{};
};
''')
replace('src/d3d12_backend.cpp', '''        if (view->private_handle == nullptr) {
            NgxHandle* created{};
''', '''        if (view->private_handle == nullptr && view->failed_key == key && view->create_retry.waits(GetTickCount64())) {
            result = view->create_retry.result; // DCS Control
        } else if (view->private_handle == nullptr) {
            NgxHandle* created{};
''')
replace('src/d3d12_backend.cpp', '''            } else if (ngx_succeeded(result)) {
                result = 0xBAD00005U;
            }
        }

        if (view->private_handle != nullptr) {
''', '''            } else if (ngx_succeeded(result)) {
                result = 0xBAD00005U;
            }
            // DCS Control: every try is logged above.
            if (view->private_handle != nullptr || !(view->failed_key == key)) view->create_retry = {};
            view->failed_key = key;
            if (view->private_handle == nullptr) static_cast<void>(view->create_retry.failed(GetTickCount64(), result));
        }

        if (view->private_handle != nullptr) {
''')
replace('src/d3d11_backend.cpp', '#include "d3d11_write_bindings.hpp"\n', '#include "d3d11_write_bindings.hpp"\n#include "dcs_create_retry.hpp"\n')
replace('src/d3d11_backend.cpp', '''    CropGeometry history_crop{};
    bool has_history_crop{};
};
''', '''    CropGeometry history_crop{};
    bool has_history_crop{};
    cheeky::dcsvr::DcsCreateRetry create_retry{}; // DCS Control: of failed_key's create
    PrivateFeatureKey failed_key{};
};
''')
replace('src/d3d11_backend.cpp', '''        // Detach the old private handle while holding the state lock, but never
''', '''        // DCS Control
        if (same_private_key(state->failed_key, key) && state->create_retry.waits(GetTickCount64())) return false;

        // Detach the old private handle while holding the state lock, but never
''')
replace('src/d3d11_backend.cpp', '''    restore_create_parameters(mutable_parameters, saved);

    if (!ngx_succeeded(result) || created == nullptr) {
        return false;
''', '''    restore_create_parameters(mutable_parameters, saved);

    if (!ngx_succeeded(result) || created == nullptr) {
        bool fresh{}; // DCS Control
        {
            std::lock_guard lock(features_mutex);
            if (auto* const state = find_feature_state_locked(game_handle)) {
                if (!same_private_key(state->failed_key, key)) state->create_retry = {};
                state->failed_key = key;
                fresh = state->create_retry.failed(GetTickCount64(), result);
            }
        }
        if (fresh) trace_event("Foveated SR: private D3D11 feature not created view=%p input=%ux%u output=%ux%u "
            "result=0x%08X; tried again after a wait", static_cast<const void*>(game_handle), crop.input_width,
            crop.input_height, crop.output_width, crop.output_height, result);
        return false;
''')
replace('src/d3d11_backend.cpp', '''            state->private_key = key;
            state->has_private_key = true;
''', '''            state->private_key = key;
            state->has_private_key = true;
            state->create_retry = {}; // DCS Control
''')
replace('src/d3d11_peripheral_dlaa.cpp', '#include "d3d11_write_bindings.hpp"\n', '#include "d3d11_write_bindings.hpp"\n#include "dcs_create_retry.hpp"\n#include "runtime.hpp"\n')
replace('src/d3d11_peripheral_dlaa.cpp', '''    NgxHandle* private_handle{};

    ID3D11Texture2D* color{};
''', '''    NgxHandle* private_handle{};
    cheeky::dcsvr::DcsCreateRetry create_retry{}; // DCS Control: another size or preset is another state

    ID3D11Texture2D* color{};
''')
replace('src/d3d11_peripheral_dlaa.cpp', '''    if (state.private_handle != nullptr) return true;
    configure_dlaa_parameters(
''', '''    if (state.private_handle != nullptr) return true;
    if (state.create_retry.waits(GetTickCount64())) return false; // DCS Control
    configure_dlaa_parameters(
''')
replace('src/d3d11_peripheral_dlaa.cpp', '''    if (!ngx_succeeded(result) || created == nullptr) return false;
    state.private_handle = created;
''', '''    if (!ngx_succeeded(result) || created == nullptr) {
        if (state.create_retry.failed(GetTickCount64(), result)) // DCS Control
            trace_event("Periphery DLAA: private D3D11 feature not created view=%p size=%ux%u result=0x%08X; tried again "
                "after a wait", static_cast<const void*>(state.game_handle), state.working_width, state.working_height, result);
        return false;
    }
    state.create_retry = {};
    state.private_handle = created;
''')
# A DLSS 5 that did not start (layers #3): every later frame counts as a failed call, so its line becomes rare, and the
# line keeps naming the first, real error.
nr_source = 'src/dlss_nr.cpp'
replace(nr_source, '''    // 0 not attempted, 1 ready, 2 missing DLL, 3 failed.
    std::uint32_t state{};
''', '''    // 0 not attempted, 1 ready, 2 missing DLL, 3 failed.
    std::uint32_t state{};
    std::uint32_t failed_result{}; // DCS Control: why, for states 2 and 3
''')
replace(nr_source, '''    if (runtime.state == 2U || runtime.state == 3U || device == nullptr) {
        return false;
    }
''', '''    if (runtime.state == 2U || runtime.state == 3U || device == nullptr) {
        if (runtime.state != 0U) { // DCS Control
            diagnostics.state = runtime.state == 2U ? DlssNrState::runtime_missing : DlssNrState::runtime_failed;
            diagnostics.last_result = runtime.failed_result;
            ++diagnostics.failed_calls;
        }
        return false;
    }
    runtime.failed_result = 0U; // DCS Control
''')
replace(nr_source, '''        diagnostics.last_result=module.error;
''', '''        diagnostics.last_result=module.error;
        runtime.failed_result=module.error; // DCS Control
''')
replace(nr_source, '''        diagnostics.state = DlssNrState::runtime_failed;
        trace_event("DLSS-NR Init_Ext failed result=0x%08X", result);
''', '''        diagnostics.state = DlssNrState::runtime_failed;
        runtime.failed_result = result; // DCS Control
        trace_event("DLSS-NR Init_Ext failed result=0x%08X", result);
''')
replace(nr_source, '''    bool feature_failed{};
''', '''    bool feature_failed{};
    std::uint32_t failed_result{}; // DCS Control: why
    const char* failed_reason{};
''')
replace(nr_source, '''    if (view.feature_failed && view.has_key && view.key == key) return false;
''', '''    if (view.feature_failed && view.has_key && view.key == key) {
        diagnostics.state = DlssNrState::feature_failed; // DCS Control
        diagnostics.last_result = view.failed_result;
        diagnostics.skip_reason = view.failed_reason;
        ++diagnostics.failed_calls;
        return false;
    }
''')
replace(nr_source, '''    if (!create_feature(view, frame, settings, working_width, working_height)) {
''', '''    if (!create_feature(view, frame, settings, working_width, working_height)) {
        if (diagnostics.state == DlssNrState::feature_failed) { // DCS Control
            view.failed_result = diagnostics.last_result;
            view.failed_reason = diagnostics.skip_reason;
        }
''')

# LibOVR's search under the scan policy (P1 above), end to end: 21 s without a DLL load, then the LibOVR fixture.
replace('tests/runtime_host_tests.cpp', '''            else if (arg == "--libovr-late") libovr_mode = 5;
''', '''            else if (arg == "--libovr-late") libovr_mode = 5;
            else if (arg == "--libovr-idle") dcs_libovr_idle = true; // DCS Control (P1)
''')
replace('tests/runtime_host_tests.cpp', '''        unsigned openvr_version{}, libovr_mode{};
''', '''        unsigned openvr_version{}, libovr_mode{};
        bool dcs_libovr_idle{};
''')
replace('tests/runtime_host_tests.cpp', '''        if (libovr_mode) {
            verify_libovr(''', '''        if (dcs_libovr_idle) {
            const auto searches = [&] { return field(snapshot(get), "module_searches"); };
            Sleep(cheeky::dcsvr::dcs_hook_scan_startup_ms + 1000U);
            const auto quiet = searches();
            require(quiet >= 15, "LibOVR is searched for every second after the start");
            Sleep(8000);
            require(searches() <= quiet + 1, "No DLL loaded: at most the safety search in 8 s, not one a second");
            require(LoadLibraryW((bin / "test-fixtures" / "LibPVRClient64.dll").c_str()) &&
                LoadLibraryW((bin / "test-fixtures" / "LibOVRRT64_1.dll").c_str()), "Load the LibOVR fixtures late");
            const auto loaded = GetTickCount64();
            while (!contains(snapshot(get), "\\"hooked\\":true") && GetTickCount64() - loaded < 5000U) Sleep(20);
            require(contains(snapshot(get), "\\"hooked\\":true"), "A LibOVR loaded in flight is found and hooked");
            detach(attachment);
            printf("PASS: LibOVR searched %.0f times in 21 s, then idle; hooked %llu ms after it loaded\\n",
                static_cast<double>(quiet), GetTickCount64() - loaded);
            return 0;
        }
        if (libovr_mode) {
            verify_libovr(''')
replace('tests/runtime_host_tests.cpp', '#include "runtime_api.hpp"\n', '#include "runtime_api.hpp"\n#include "dcs_hook_scan_policy.hpp"\n')
replace('cmake/Standalone.cmake', '''foreach(mode libovr libovr-legacy libovr-late libovr-borrowed libovr-copied-table)
''', '''add_test(NAME CheekyRuntimeStandalone-libovr-idle COMMAND CheekyRuntimeHostTests --libovr-idle)
set_tests_properties(CheekyRuntimeStandalone-libovr-idle PROPERTIES TIMEOUT 120)
foreach(mode libovr libovr-legacy libovr-late libovr-borrowed libovr-copied-table)
''')

# Upstream e3bbb3ed: the host finds DXGI's Present with software (WARP) devices. It created a hardware D3D11 and a
# hardware D3D12 device of its own at every start, only to read the swap chain's method table, while DCS's own graphics
# start. DCS's device and swap chains are seen through the factory hooks as before.
# Median of 12 host starts on the test PC: 0.65 s before, 0.40 s now; beside a game that has its device already, 0.49 and
# 0.39 s.
# Tests: patches/cheeky/dcs_software_discovery_tests.inc.
replace('standalone/host.cpp', '''    if (SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d11,nullptr,nullptr)) ||
        SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d11,nullptr,nullptr))) {
''', '''    if (SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d11,nullptr,nullptr))) {
''')
replace('standalone/host.cpp', '''    ComPtr<ID3D12Device> d12;
    if (SUCCEEDED(D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&d12)))) {
''', '''    ComPtr<ID3D12Device> d12;
    ComPtr<IDXGIFactory4> software_factory;
    ComPtr<IDXGIAdapter> software_adapter;
    if (SUCCEEDED(factory.As(&software_factory)) &&
        SUCCEEDED(software_factory->EnumWarpAdapter(IID_PPV_ARGS(&software_adapter))) &&
        SUCCEEDED(D3D12CreateDevice(software_adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&d12)))) {
''')
shutil.copyfile(root / 'patches/cheeky/dcs_software_discovery_tests.inc', source / 'tests/dcs_software_discovery_tests.inc')
replace('tests/standalone_host_tests.cpp', '#include <string>\n', '#include <string>\n#include <thread>\n')
replace('tests/standalone_host_tests.cpp', '''"Host snapshot"); return out.data();
}
''', '''"Host snapshot"); return out.data();
}
#include "dcs_software_discovery_tests.inc"
''')
replace('tests/standalone_host_tests.cpp', '''            std::filesystem::copy_file(bin/"CheekyFoveatedDLSS"/name,root/name);
''', '''            std::filesystem::copy_file(bin/"CheekyFoveatedDLSS"/name,root/name);
        if(mode.starts_with("startup-time")) { measure_host_start(root,mode.ends_with("-game")); return 0; } // DCS Control
        if(mode.starts_with("startup-")) { verify_software_discovery(root,dx11,mode.ends_with("-late")); return 0; }
''')
replace('cmake/Standalone.cmake', '''            add_test(NAME CheekyHost-${host}-${mode} COMMAND CheekyStandaloneHostTests ${mode} ${host})
        endforeach()
    endforeach()
''', '''            add_test(NAME CheekyHost-${host}-${mode} COMMAND CheekyStandaloneHostTests ${mode} ${host})
        endforeach()
    endforeach()
    foreach(mode dx11-early dx11-late dx12-early dx12-late)
        add_test(NAME CheekySoftwareDiscovery-${mode} COMMAND CheekyStandaloneHostTests startup-${mode})
    endforeach()
''')

# Upstream 303c30a5 (its first part): the layer creates its gaze and menu spaces after their action sets are attached.
# Virtual Desktop's runtime (VDXR) refuses xrCreateActionSpace before xrAttachSessionActionSets; the space stayed null and
# with it the gaze for the whole session. Both ways of attaching (DCS's own, and the one for RealVR) create them now.
# Test: openxr_input_tests.cpp with a runtime that refuses early spaces.
layer = source / 'openxr_layer/openxr_layer.cpp'
replace(layer, '''// Called under state_mutex before reading gaze, once per distinct display time.
''', '''// DCS Control (upstream 303c30a5): called under state_mutex once the action sets are attached.
void create_attached_spaces_locked(const InstanceState& instance, SessionState& state) noexcept {
    const auto create = instance.dispatch.create_action_space;
    if (create == nullptr) return;
    XrActionSpaceCreateInfo space_info{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    space_info.poseInActionSpace.orientation.w = 1.0F;
    if (state.gaze_space == XR_NULL_HANDLE && state.system_supported && instance.gaze_action != XR_NULL_HANDLE) {
        space_info.action = instance.gaze_action;
        state.input.space_result = create(state.session, &space_info, &state.gaze_space);
    }
    if (instance.menu_aim_action == XR_NULL_HANDLE) return;
    space_info.action = instance.menu_aim_action;
    for (std::size_t hand{}; hand < state.menu_aim_spaces.size(); ++hand) {
        if (state.menu_aim_spaces[hand] != XR_NULL_HANDLE) continue;
        space_info.subactionPath = instance.menu_hand_paths[hand];
        static_cast<void>(create(state.session, &space_info, &state.menu_aim_spaces[hand]));
    }
}

// Called under state_mutex before reading gaze, once per distinct display time.
''')
replace(layer, '''    const bool gaze_available = state.system_supported && instance.gaze_action != XR_NULL_HANDLE &&
        state.gaze_space != XR_NULL_HANDLE;
    const bool menu_available''', '''    const bool gaze_available = state.system_supported && instance.gaze_action != XR_NULL_HANDLE;
    const bool menu_available''')
replace(layer, '''        state.action_attached = XR_SUCCEEDED(state.input.attach_result);
        if (menu_available) report''', '''        state.action_attached = XR_SUCCEEDED(state.input.attach_result);
        if (state.action_attached) create_attached_spaces_locked(instance, state);
        if (menu_available) report''')
replace(layer, '''    if (gaze_available && instance.gaze_binding_submitted) active[count++] = {instance.action_set, XR_NULL_PATH};
    if (menu_available) active[count++] = {instance.menu_action_set, XR_NULL_PATH};
''', '''    if (gaze_available && instance.gaze_binding_submitted && state.gaze_space != XR_NULL_HANDLE)
        active[count++] = {instance.action_set, XR_NULL_PATH};
    if (menu_available) active[count++] = {instance.menu_action_set, XR_NULL_PATH};
    if (!count) return;
''')
replace(layer, '''    if (session_state.system_supported &&
        instance_state->gaze_action != XR_NULL_HANDLE &&
        instance_state->dispatch.create_action_space != nullptr) {
        XrActionSpaceCreateInfo space_info{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        space_info.action = instance_state->gaze_action;
        space_info.poseInActionSpace.orientation.w = 1.0F;
        session_state.input.space_result = instance_state->dispatch.create_action_space(
            *session, &space_info, &session_state.gaze_space
        );
    }
''', '')
replace(layer, '''    if (instance_state->menu_aim_action != XR_NULL_HANDLE &&
        instance_state->dispatch.create_action_space) {
        for (std::size_t hand{}; hand < 2; ++hand) {
            XrActionSpaceCreateInfo space_info{XR_TYPE_ACTION_SPACE_CREATE_INFO};
            space_info.action = instance_state->menu_aim_action;
            space_info.subactionPath = instance_state->menu_hand_paths[hand];
            space_info.poseInActionSpace.orientation.w = 1.F;
            static_cast<void>(instance_state->dispatch.create_action_space(
                *session, &space_info, &session_state.menu_aim_spaces[hand]));
        }
    }
''', '')
replace(layer, '''            if (XR_SUCCEEDED(result)) iterator->second.action_attached = true;
''', '''            if (XR_SUCCEEDED(result)) {
                iterator->second.action_attached = true;
                if (const auto* instance = find_instance_for_session_locked(session)) create_attached_spaces_locked(*instance, iterator->second);
            }
''')
input_tests = source / 'tests/openxr_input_tests.cpp'
replace(input_tests, '    inline static bool attached{}, synced{}, injected{};\n',
    '    inline static bool attached{}, synced{}, injected{};\n    inline static bool strict{}; // DCS Control: VDXR, no action space before the attach\n    inline static unsigned early_spaces{}, spaces{};\n')
replace(input_tests, '        attached = synced = injected = false;\n', '        attached = synced = injected = strict = false; early_spaces = spaces = 0;\n')
replace(input_tests, '''            if (XR_SUCCEEDED(space_result)) *space''', '''            early_spaces += !attached; if (strict && !attached) return XR_ERROR_CALL_ORDER_INVALID;
            ++spaces;
            if (XR_SUCCEEDED(space_result)) *space''')
replace(input_tests, '''        // Load the existing version-resource fixture under a supported proxy name.
''', '''        // DCS Control (upstream 303c30a5): a runtime that refuses a space before the attach (Virtual Desktop's).
        for (bool strict : {true, false}) {
            Runtime::reset(); Runtime::strict = strict;
            Layer layer; const auto host = layer.create_host_set();
            require(!Runtime::early_spaces && !Runtime::spaces, "No action space before the action sets are attached");
            require(layer.attach(host) == XR_SUCCESS && Runtime::spaces >= 1, "The gaze space comes with the attach");
            layer.sync(host);
            require(valid(layer.locate(1)) && layer.diagnostics().space_result == XR_SUCCESS, "Gaze after the host's attach");
            const auto made = Runtime::spaces;
            require(layer.attach(host) == XR_ERROR_ACTIONSETS_ALREADY_ATTACHED && Runtime::spaces == made, "Made once");
        }
        // Load the existing version-resource fixture under a supported proxy name.
''')
replace(input_tests, '''        Runtime::reset();
        {
            Layer layer;
            require(Runtime::injected, "Layer must enable gaze extension when app did not request it");
''', '''        Runtime::reset(); Runtime::strict = true;
        {
            Layer layer;
            require(Runtime::injected, "Layer must enable gaze extension when app did not request it");
''')

# The D3D shaders are embedded as bytecode (src/d3d_shaders.hpp, generated by Cheeky's scripts/build-d3d-shaders.py
# with the Windows SDK fxc); the build never compiles HLSL. Regenerate it whenever the patched shader sources no
# longer match it, so the shader patches above reach the GPU. (Until 2026-10-18 nothing did this: the 2026-10-07
# single-load codec patch above changed only the source, never the shipped bytecode.)
import os
import subprocess
# Quiet lock (2026-12-09): the tests whose verdict is a wall-clock time get the ctest label alone, so msvc.cmd's gate
# (and scripts/build-upstream.ps1's direct run) give them the exclusive quiet lock, and they are left out while the pilot
# uses the PC. DcsVrStatusTests: the transport worker's drain within 50 ms and flushes within 1 s
# (dcs_transport_worker_unit_tests.inc); CheekyCalibrationModesTests: more than 20 frames before the wide search, which
# the policy starts after 5 s of wall clock; TransportDcsWorker(Inline)NoFlush: longest evaluate < 1000 ms
# (dcs_transport_worker_tests.inc, scenarios 8 and 9).
replace('CMakeLists.txt', 'set_tests_properties(DcsNrCodecTests PROPERTIES TIMEOUT 300)\n',
        'set_tests_properties(DcsNrCodecTests PROPERTIES TIMEOUT 300)\n'
        '# DCS Control quiet lock: wall-clock verdicts run with the machine to themselves (label alone).\n'
        'set_tests_properties(DcsVrStatusTests CheekyCalibrationModesTests PROPERTIES LABELS alone)\n')
replace('cmake/Standalone.cmake',
        '    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerInlineNoFlush COMMAND CheekyRuntimeHostTests --transport-dcs-worker-inline-no-flush)\n',
        '    add_test(NAME CheekyRuntimeStandalone-TransportDcsWorkerInlineNoFlush COMMAND CheekyRuntimeHostTests --transport-dcs-worker-inline-no-flush)\n'
        '    # DCS Control quiet lock: longest evaluate < 1000 ms of wall clock (label alone).\n'
        '    set_tests_properties(CheekyRuntimeStandalone-TransportDcsWorkerNoFlush CheekyRuntimeStandalone-TransportDcsWorkerInlineNoFlush PROPERTIES LABELS alone)\n')

import sys
kits = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / 'Windows Kits/10/bin'
fxc_candidates = sorted(kits.glob('10.*/x64/fxc.exe'),
    key=lambda path: tuple(int(part) for part in path.parent.parent.name.split('.') if part.isdigit()))
if not fxc_candidates:
    raise RuntimeError('fxc.exe (Windows 10/11 SDK) not found: it compiles the patched Cheeky shaders')
shader_generator = [sys.executable, str(source / 'scripts/build-d3d-shaders.py'), '--fxc', str(fxc_candidates[-1])]
if subprocess.run(shader_generator + ['--check'], capture_output=True, text=True).returncode != 0:
    generated = subprocess.run(shader_generator, capture_output=True, text=True)
    if generated.returncode != 0:
        raise RuntimeError('Cheeky shader compilation failed:\n' + generated.stdout + generated.stderr)
    print('Regenerated src/d3d_shaders.hpp from the patched shader sources.')

marker.write_text(wanted + ' ' + (tree_state() or 'pristine') + '\n', encoding='ascii')
print('Applied opt-in DCS quad focus adapter to the pinned Cheeky source.')
