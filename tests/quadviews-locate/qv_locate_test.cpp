// The built Quad Views DLL between this program and a pretend runtime (no loader, no headset, a WARP device):
// xrLocateViews for four views, with a valid view pose and without one. The runtime may answer success with neither the
// position nor the orientation valid (tracking lost); the focus views must then still be filled (patch 0045).
// Usage: qv_locate_test <layer.dll> <empty folder for the layer's log>
#include "pretend_runtime.h"

namespace {
    bool FovInside(const XrFovf& f, const XrFovf& eye) {
        return std::isfinite(f.angleLeft) && std::isfinite(f.angleRight) && std::isfinite(f.angleUp) && std::isfinite(f.angleDown) &&
               f.angleLeft < f.angleRight && f.angleDown < f.angleUp && f.angleLeft >= eye.angleLeft - 1e-4f &&
               f.angleRight <= eye.angleRight + 1e-4f && f.angleUp <= eye.angleUp + 1e-4f && f.angleDown >= eye.angleDown - 1e-4f;
    }
} // namespace

int wmain(int argc, wchar_t** argv) {
    Need(argc == 3, "usage: qv_locate_test <layer.dll> <folder>");
    // The layer's log and user settings: in the test's own folder, never the user's.
    CreateDirectoryW(argv[2], nullptr);
    SetEnvironmentVariableW(L"LOCALAPPDATA", argv[2]);
    SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", nullptr);
    const Layer layer = StartLayer(argv[1]);
    const XrInstance instance = layer.instance;
    GET(xrGetSystem);
    GET(xrEnumerateViewConfigurationViews);
    GET(xrCreateSession);
    GET(xrBeginSession);
    GET(xrLocateViews);
    GET(xrDestroySession);
#undef GET
    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    XrSystemId system = 0;
    Need(xrGetSystem(instance, &systemInfo, &system) == XR_SUCCESS, "xrGetSystem succeeds");

    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.GetAddressOf(), nullptr, nullptr)), "a WARP device");
    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, device.Get()};
    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding, 0, system};
    XrSession session = XR_NULL_HANDLE;
    Need(xrCreateSession(instance, &sessionInfo, &session) == XR_SUCCESS, "the session is created");
    XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO};
    Need(xrBeginSession(session, &begin) == XR_SUCCESS, "the quad views session begins");

    XrFovf validFov[2]{};
    for (const bool valid : {true, false}) {
        g_viewState = valid ? XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT : 0;
        const std::string when = valid ? "valid view pose: " : "no valid view pose: ";
        XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO,
                                valid ? 2000 : 3000, (XrSpace)3};
        XrViewState state{XR_TYPE_VIEW_STATE};
        const float nan = std::numeric_limits<float>::quiet_NaN();
        XrView views[4];
        for (XrView& view : views) view = {XR_TYPE_VIEW, nullptr, {{nan, nan, nan, nan}, {nan, nan, nan}}, {nan, nan, nan, nan}};
        uint32_t count = 0;
        Check(xrLocateViews(session, &locate, &state, 4, &count, views) == XR_SUCCESS && count == 4, when + "four views located");
        Check(state.viewStateFlags == g_viewState, when + "the runtime's state is passed on");
        for (uint32_t eye = 0; eye < 2; eye++) {
            const std::string which = when + (eye ? "right" : "left") + " focus view, ";
            const XrView& focus = views[2 + eye];
            Check(!memcmp(&focus.pose, &RuntimePose[eye], sizeof(XrPosef)), which + "its eye's pose");
            Check(FovInside(focus.fov, RuntimeFov[eye]), which + "a field of view inside its eye's");
            if (valid) validFov[eye] = focus.fov;
            else Check(!memcmp(&focus.fov, &validFov[eye], sizeof(XrFovf)), which + "the fixed focus area");
        }
    }
    xrDestroySession(session);
    printf(g_failed ? "qv_locate_test: %d check(s) failed\n" : "qv_locate_test: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
