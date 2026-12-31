// MIT License
//
// Copyright(c) 2022-2023 Matthieu Bucchianeri
//
// Based on https://github.com/mbucchia/OpenXR-Layer-Template.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this softwareand associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
//
// The above copyright noticeand this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "pch.h"

#include "layer.h"
#include <log.h>
#include <util.h>
#include <utils/graphics.h>

#define A_CPU
#include <ffx_a.h>
#include <ffx_cas.h>

#include "views.h"
#include "dcsvr_gaze.h"
#include "dcsvr_edge_gaze.h"
#include "dcsvr_edge_rim.h"
#include "dcsvr_focus_area.h"
#include "dcsvr_perception.h"
#include "dcsvr_depthwarp.h"
#include "dcsvr_depth_import.h"
#include "dcsvr_live.h"
#include "dcsvr_keys.h"
#include "dcsvr_threeviews.h"
#include "dcsvr_framegen.h"
#include "dcsvr_bandmatch.h"
#include "dcsvr_paths.h"
#include "dcsvr_flight_press.h"

#include <ProjectionVS.h>
#include <ProjectionPS.h>
#include <SharpeningCS.h>
#include <dcsvr_temporal_cs.h>
#include <dcsvr_depthwarp_cs.h>
#include <dcsvr_coverage_cs.h>
#include <dcsvr_twolayer_ps.h>
#include <dcsvr_bandmatch_cs.h>
#include <dcsvr_edge_rim_ps.h>

namespace openxr_api_layer {

    using namespace log;
    using namespace xr::math;
    using namespace openxr_api_layer::utils;

    // Our API layer implement these extensions, and their specified version.
    const std::vector<std::pair<std::string, uint32_t>> advertisedExtensions = {
        {XR_VARJO_QUAD_VIEWS_EXTENSION_NAME, 1}, {XR_VARJO_FOVEATED_RENDERING_EXTENSION_NAME, 3}};

    // Initialize these vectors with arrays of extensions to block and implicitly request for the instance.
    const std::vector<std::string> blockedExtensions = {XR_VARJO_QUAD_VIEWS_EXTENSION_NAME,
                                                        XR_VARJO_FOVEATED_RENDERING_EXTENSION_NAME};
    const std::vector<std::string> implicitExtensions = {XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME,
                                                         XR_FB_EYE_TRACKING_SOCIAL_EXTENSION_NAME};

    struct ProjectionVSConstants {
        alignas(16) DirectX::XMFLOAT4X4 focusProjection;
    };

    struct ProjectionPSConstants {
        alignas(4) float smoothingArea;
        alignas(4) bool ignoreAlpha;
        alignas(4) bool isUnpremultipliedAlpha;
        alignas(4) bool debugFocusView;
        // DCSVR edge match (dcsvr_edge_match): before focusViewShape, so that ProjectionPS.nofardepth.hlsl keeps
        // focusViewShape last in its cbuffer, where Far depth's constants are added (tests/depthwarp anchors there).
        alignas(4) float dcsvrEdgeMatch;
        alignas(4) float focusViewShape;
        alignas(4) float padding[2];
        // DCSVR Far depth (dcsvr_depthwarp_ps.hlsli): x 1 while a field is bound, yz focus uv to periphery uv, w 1 for a
        // held field; the held field's reprojection. All 0 without Far depth.
        alignas(4) float dcsvrWarp[4];
        alignas(4) float dcsvrReuse[3][4];
    };
    static_assert(sizeof(ProjectionPSConstants) == 96, "ProjectionPSConstants must match ProjectionPS.hlsl's cbuffer");

    // DCSVR two layers: the output pass's constants (dcsvr_twolayer_ps.hlsl).
    struct DcsvrTwoLayerConstants {
        alignas(4) float smoothingArea;
        alignas(4) float focusViewShape;
        alignas(4) float focusLayer;
        alignas(4) float encodeSrgb;
        // Far depth, as ProjectionPSConstants; all 0 without it.
        alignas(4) float dcsvrWarp[4];
        alignas(4) float dcsvrReuse[3][4];
        // x 1: the periphery black (debug_focus_view), y 1: the focus colour outside the fade from the unsharpened image.
        alignas(4) float dcsvrDebug[4];
        // DCSVR edge match (0021): x the share of the fade band (0 off), y one periphery texel in focus texels.
        alignas(4) float dcsvrEdge[4];
        // DCSVR opaque focus (0024): focus uv -> periphery uv, xy scale, zw offset.
        alignas(4) float dcsvrBand[4];
        // 0036 focus fade-in: x frames to full (0 off), y z the radius it starts and is full at, w earlier areas held;
        // those areas in this focus view's NDC, xy centre, zw 1 / half size.
        alignas(4) float dcsvrFade[4];
        alignas(4) float dcsvrFadeRect[3][4];
    };
    static_assert(sizeof(DcsvrTwoLayerConstants) == 192, "DcsvrTwoLayerConstants must match dcsvr_twolayer_ps.hlsl's cbuffer");

    struct SharpeningCSConstants {
        alignas(4) uint32_t Const0[4];
        alignas(4) uint32_t Const1[4];
        alignas(4) float DcsvrSkip[4];
        alignas(4) float DcsvrTaper[4];
    };

    // This class implements our API layer.
    class OpenXrLayer : public openxr_api_layer::OpenXrApi {
      public:
        OpenXrLayer() = default;
        ~OpenXrLayer() = default;

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrGetInstanceProcAddr
        XrResult xrGetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* function) override {
            TraceLoggingWrite(g_traceProvider,
                              "xrGetInstanceProcAddr",
                              TLXArg(instance, "Instance"),
                              TLArg(name, "Name"),
                              TLArg(m_bypassApiLayer, "Bypass"));

            XrResult result = m_bypassApiLayer ? m_xrGetInstanceProcAddr(instance, name, function)
                                               : OpenXrApi::xrGetInstanceProcAddr(instance, name, function);

            TraceLoggingWrite(g_traceProvider, "xrGetInstanceProcAddr", TLPArg(*function, "Function"));

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrCreateInstance
        XrResult xrCreateInstance(const XrInstanceCreateInfo* createInfo) override {
            if (createInfo->type != XR_TYPE_INSTANCE_CREATE_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            // Needed to resolve the requested function pointers.
            OpenXrApi::xrCreateInstance(createInfo);

            // Dump the application name, OpenXR runtime information and other useful things for debugging.
            TraceLoggingWrite(g_traceProvider,
                              "xrCreateInstance",
                              TLArg(xr::ToString(createInfo->applicationInfo.apiVersion).c_str(), "ApiVersion"),
                              TLArg(createInfo->applicationInfo.applicationName, "ApplicationName"),
                              TLArg(createInfo->applicationInfo.applicationVersion, "ApplicationVersion"),
                              TLArg(createInfo->applicationInfo.engineName, "EngineName"),
                              TLArg(createInfo->applicationInfo.engineVersion, "EngineVersion"),
                              TLArg(createInfo->createFlags, "CreateFlags"));
            {
                // DCSVR paths: the executable's name read wide and kept as UTF-8 (the [exe:...] sections are UTF-8).
                const std::string path = dcsvr::paths::Utf8(dcsvr::paths::ModulePath(nullptr));
                std::string_view fullPath(path);
                size_t offset = fullPath.rfind('\\');
                if (offset != std::string::npos) {
                    m_applicationExecutableName = fullPath.substr(offset + 1);
                } else {
                    m_applicationExecutableName = fullPath;
                }
            }
            LogText(fmt::format(
                "Application: {} ({})\n", createInfo->applicationInfo.applicationName, GetApplicationExecutableName()));

            for (uint32_t i = 0; i < createInfo->enabledApiLayerCount; i++) {
                TraceLoggingWrite(
                    g_traceProvider, "xrCreateInstance", TLArg(createInfo->enabledApiLayerNames[i], "ApiLayerName"));
            }

            // Bypass the API layer unless the app might request quad views.
            bool requestedQuadViews = false;
            for (uint32_t i = 0; i < createInfo->enabledExtensionCount; i++) {
                const std::string_view ext(createInfo->enabledExtensionNames[i]);
                TraceLoggingWrite(g_traceProvider, "xrCreateInstance", TLArg(ext.data(), "ExtensionName"));
                if (ext == XR_VARJO_QUAD_VIEWS_EXTENSION_NAME) {
                    requestedQuadViews = true;
                } else if (ext == XR_VARJO_FOVEATED_RENDERING_EXTENSION_NAME) {
                    m_requestedFoveatedRendering = true;
                } else if (ext == XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME) {
                    m_requestedDepthSubmission = true;
                } else if (ext == XR_KHR_D3D11_ENABLE_EXTENSION_NAME) {
                    m_requestedD3D11 = true;
                } else if (ext == XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME) {
                    m_dcsvrEyeGazeExtEnabled = true;  // DCSVR eye tracker (0042): enabled by the application itself
                } else if (ext == XR_FB_EYE_TRACKING_SOCIAL_EXTENSION_NAME) {
                    m_dcsvrEyeTrackingFbExtEnabled = true;
                }
            }
            // DCSVR eye tracker (0042): the eye extensions this layer itself asked for and the runtime granted. Only an
            // enabled extension's properties are read and only an enabled extension's tracker is used.
            for (const std::string& granted : GetGrantedExtensions()) {
                if (granted == XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME) {
                    m_dcsvrEyeGazeExtEnabled = true;
                } else if (granted == XR_FB_EYE_TRACKING_SOCIAL_EXTENSION_NAME) {
                    m_dcsvrEyeTrackingFbExtEnabled = true;
                }
            }

            if (!requestedQuadViews) {
                m_requestedFoveatedRendering = false;
            }

            // We only support D3D11 at the moment.
            m_bypassApiLayer = !(requestedQuadViews && m_requestedD3D11);
            if (m_bypassApiLayer) {
                Log(fmt::format("{} layer will be bypassed\n", LayerName));
                return XR_SUCCESS;
            }

            XrInstanceProperties instanceProperties = {XR_TYPE_INSTANCE_PROPERTIES};
            CHECK_XRCMD(OpenXrApi::xrGetInstanceProperties(GetXrInstance(), &instanceProperties));
            m_runtimeName = instanceProperties.runtimeName;
            const auto runtimeName = fmt::format("{} {}.{}.{}",
                                                 instanceProperties.runtimeName,
                                                 XR_VERSION_MAJOR(instanceProperties.runtimeVersion),
                                                 XR_VERSION_MINOR(instanceProperties.runtimeVersion),
                                                 XR_VERSION_PATCH(instanceProperties.runtimeVersion));
            TraceLoggingWrite(g_traceProvider, "xrCreateInstance", TLArg(runtimeName.c_str(), "RuntimeName"));
            LogText(fmt::format("Using OpenXR runtime: {}\n", runtimeName));

            // Platform-specific quirks.
            m_needDeferredSwapchainReleaseQuirk = runtimeName.find("Varjo") != std::string::npos;

            // Game-specific quirks.
            // DCSVR focus area (0054): DCS calls itself "DCS".
            m_needFocusFovCorrectionQuirk = GetApplicationName() == "DCS" || GetApplicationName() == "DCS World" ||
                                            GetApplicationExecutableName() == "DCS.exe";

            // DCSVR head-turn compensation: the turns OFXR gives the views. Without the block nothing was turned.
            wchar_t suffix[64]{};
            const DWORD suffixLength = GetEnvironmentVariableW(dcsvr::PerceptionShmSuffixVariable, suffix, (DWORD)std::size(suffix));
            m_dcsvrEdgeTurns.open(suffixLength < std::size(suffix) ? suffix : L"");

            return XR_SUCCESS;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrGetSystem
        XrResult xrGetSystem(XrInstance instance, const XrSystemGetInfo* getInfo, XrSystemId* systemId) override {
            if (getInfo->type != XR_TYPE_SYSTEM_GET_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(g_traceProvider,
                              "xrGetSystem",
                              TLXArg(instance, "Instance"),
                              TLArg(xr::ToCString(getInfo->formFactor), "FormFactor"));

            const XrResult result = OpenXrApi::xrGetSystem(instance, getInfo, systemId);

            if (XR_SUCCEEDED(result) && getInfo->formFactor == XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY) {
                if (*systemId != m_systemId) {
                    // Check if the system supports eye tracking.
                    // DCSVR eye tracker (0042): a structure is chained only for an extension enabled on this instance.
                    XrSystemEyeGazeInteractionPropertiesEXT eyeGazeInteractionProperties{
                        XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT};
                    XrSystemEyeTrackingPropertiesFB eyeTrackingProperties{XR_TYPE_SYSTEM_EYE_TRACKING_PROPERTIES_FB};
                    XrSystemProperties systemProperties{XR_TYPE_SYSTEM_PROPERTIES};
                    if (m_dcsvrEyeGazeExtEnabled) {
                        eyeGazeInteractionProperties.next = systemProperties.next;
                        systemProperties.next = &eyeGazeInteractionProperties;
                    }
                    if (m_dcsvrEyeTrackingFbExtEnabled) {
                        eyeTrackingProperties.next = systemProperties.next;
                        systemProperties.next = &eyeTrackingProperties;
                    }
                    CHECK_XRCMD(OpenXrApi::xrGetSystemProperties(instance, *systemId, &systemProperties));
                    m_systemName = systemProperties.systemName;
                    TraceLoggingWrite(
                        g_traceProvider,
                        "xrGetSystem",
                        TLArg(systemProperties.systemName, "SystemName"),
                        TLArg(eyeGazeInteractionProperties.supportsEyeGazeInteraction, "SupportsEyeGazeInteraction"),
                        TLArg(eyeTrackingProperties.supportsEyeTracking, "SupportsEyeTracking"));
                    LogText(fmt::format("Using OpenXR system: {}\n", systemProperties.systemName));

                    // Parse the configuration. Load the file shipped with the layer first, followed by the file the
                    // users may edit.
                    // DCSVR live settings: the files LoadConfiguration reads below, in its order, stamped and parsed
                    // first (a write in between is read at the first poll), from Quad Views' own defaults (the
                    // members before any file).
                    if (!m_dcsvrLiveDefaultsTaken) {
                        m_dcsvrLiveDefaults = dcsvrLiveCurrent();
                        m_dcsvrLiveDefaultsTaken = true;
                    }
                    {
                        std::vector<std::wstring> liveFiles{(dllHome / "settings.cfg").wstring()};
                        const DWORD liveLength = GetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", nullptr, 0);
                        if (liveLength > 0 && liveLength < 32768) {
                            std::vector<wchar_t> livePath(liveLength);
                            if (GetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", livePath.data(), liveLength)) {
                                liveFiles.push_back(livePath.data());
                            }
                        } else if (const auto userSettings = dcsvr::paths::UserFile(localAppData, L"settings.cfg");
                                   !userSettings.empty()) {
                            // DCSVR paths (0041): none without %LOCALAPPDATA% (not a path relative to the current folder).
                            liveFiles.push_back(userSettings.wstring());
                        }
                        m_dcsvrLive = std::make_shared<dcsvr::live::Reloader>(
                            std::move(liveFiles),
                            dcsvr::live::Context{GetApplicationName(), GetApplicationExecutableName(), m_runtimeName, m_systemName},
                            m_dcsvrLiveDefaults);
                        m_dcsvrLive->Prime();
                        // DCSVR live settings (0026): what the gaze filter, Far depth's curve and its key start with.
                        m_dcsvrLiveLast = m_dcsvrLive->StartValues();
                        m_dcsvrHead = m_dcsvrLiveLast.head;
                    }
                    LoadConfiguration(dllHome / "settings.cfg");
                    const DWORD profileLength = GetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", nullptr, 0);
                    if (profileLength > 0 && profileLength < 32768) {
                        std::vector<wchar_t> profilePath(profileLength);
                        if (GetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", profilePath.data(), profileLength)) {
                            LoadConfiguration(std::filesystem::path(profilePath.data()));
                        }
                    } else if (const auto userSettings = dcsvr::paths::UserFile(localAppData, L"settings.cfg");
                               !userSettings.empty()) {
                        LoadConfiguration(userSettings);
                    } else {
                        // DCSVR paths (0041): without %LOCALAPPDATA% there is no user settings.cfg to read.
                        Log("No %%LOCALAPPDATA%%: the user settings.cfg is not read\n");
                    }

                    if (m_needDeferredSwapchainReleaseQuirk && m_useTurboMode) {
                        Log("Denying Turbo Mode due to deferred swapchain release!\n");
                        m_useTurboMode = false;
                    }

                    TraceLoggingWrite(g_traceProvider,
                                      "xrGetSystem",
                                      TLArg(m_peripheralPixelDensity, "PeripheralResolutionFactor"),
                                      TLArg(m_focusPixelDensity, "FocusResolutionFactor"),
                                      TLArg(m_horizontalFovSection[0], "FixedHorizontalSection"),
                                      TLArg(m_verticalFovSection[0], "FixedVerticalSection"),
                                      TLArg(m_horizontalFovSection[1], "FoveatedHorizontalSection"),
                                      TLArg(m_verticalFovSection[1], "FoveatedVerticalSection"),
                                      TLArg(m_horizontalFixedOffset, "FixedHorizontalOffset"),
                                      TLArg(m_verticalFixedOffset, "FixedVerticalOffset"),
                                      TLArg(m_horizontalFocusOffset, "FoveatedHorizontalOffset"),
                                      TLArg(m_verticalFocusOffset, "FoveatedVerticalOffset"),
                                      TLArg(m_horizontalFocusWideningMultiplier, "HorizontalFocusWideningMultiplier"),
                                      TLArg(m_verticalFocusWideningMultiplier, "VerticalFocusWideningMultiplier"),
                                      TLArg(m_focusWideningDeadzone, "FocusWideningDeadzone"),
                                      TLArg(m_preferFoveatedRendering, "PreferFoveatedRendering"),
                                      TLArg(m_forceNoEyeTracking, "ForceNoEyeTracking"),
                                      TLArg(m_smoothenFocusViewEdges, "SmoothenEdges"),
                                      TLArg(m_sharpenFocusView, "SharpenFocusView"),
                                      TLArg(m_useTurboMode, "TurboMode"));

                    m_trackerType = Tracker::None;
                    // DCSVR eye tracker (0042): why this tracker (or none), for the log line below.
                    std::string trackerReason;
                    if (m_forceNoEyeTracking) {
                        trackerReason = "switched off in the settings";
                    } else {
                        if (m_debugSimulateTracking) {
                            m_trackerType = Tracker::SimulatedTracking;
                            trackerReason = "simulated with the mouse";
                        } else if (m_dcsvrEyeGazeExtEnabled && eyeGazeInteractionProperties.supportsEyeGazeInteraction) {
                            // Prefer the eye gaze interaction extension over the social eye tracking extension.
                            m_trackerType = Tracker::EyeGazeInteraction;
                            trackerReason = XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME;
                        } else if (m_dcsvrEyeTrackingFbExtEnabled && eyeTrackingProperties.supportsEyeTracking) {
                            // Last resort if the "social eye tracking".
                            // DCSVR eye tracker (0042): only when the runtime gives both functions the layer calls.
                            PFN_xrVoidFunction createFn = nullptr;
                            PFN_xrVoidFunction gazesFn = nullptr;
                            if (XR_SUCCEEDED(m_xrGetInstanceProcAddr(GetXrInstance(), "xrCreateEyeTrackerFB", &createFn)) &&
                                createFn &&
                                XR_SUCCEEDED(m_xrGetInstanceProcAddr(GetXrInstance(), "xrGetEyeGazesFB", &gazesFn)) &&
                                gazesFn) {
                                m_trackerType = Tracker::EyeTrackerFB;
                                trackerReason = XR_FB_EYE_TRACKING_SOCIAL_EXTENSION_NAME;
                            } else {
                                trackerReason = "the runtime does not give the XR_FB_eye_tracking_social functions";
                            }
                        } else if (!m_dcsvrEyeGazeExtEnabled && !m_dcsvrEyeTrackingFbExtEnabled) {
                            trackerReason = "no eye tracking extension is enabled";
                        } else {
                            trackerReason = "the system reports no eye tracker";
                        }
                    }

                    // The line starts "Eye tracking is supported" or "Eye tracking is not supported" (DCS Control reads it).
                    LogText(fmt::format("Eye tracking is {} ({})\n",
                                        m_trackerType != Tracker::None ? "supported" : "not supported",
                                        trackerReason));
                }

                m_systemId = *systemId;
            }

            TraceLoggingWrite(g_traceProvider, "xrGetSystem", TLArg((int)*systemId, "SystemId"));

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrGetSystemProperties
        XrResult xrGetSystemProperties(XrInstance instance,
                                       XrSystemId systemId,
                                       XrSystemProperties* properties) override {
            TraceLoggingWrite(g_traceProvider,
                              "xrGetSystemProperties",
                              TLXArg(instance, "Instance"),
                              TLArg((int)systemId, "SystemId"));

            const XrResult result = OpenXrApi::xrGetSystemProperties(instance, systemId, properties);

            if (XR_SUCCEEDED(result)) {
                if (isSystemHandled(systemId) && m_requestedFoveatedRendering) {
                    XrSystemFoveatedRenderingPropertiesVARJO* foveatedProperties =
                        reinterpret_cast<XrSystemFoveatedRenderingPropertiesVARJO*>(properties->next);
                    while (foveatedProperties) {
                        if (foveatedProperties->type == XR_TYPE_SYSTEM_FOVEATED_RENDERING_PROPERTIES_VARJO) {
                            foveatedProperties->supportsFoveatedRendering =
                                m_trackerType != Tracker::None ? XR_TRUE : XR_FALSE;

                            TraceLoggingWrite(
                                g_traceProvider,
                                "xrGetSystemProperties",
                                TLArg(!!foveatedProperties->supportsFoveatedRendering, "SupportsFoveatedRendering"));
                            break;
                        }
                        foveatedProperties =
                            reinterpret_cast<XrSystemFoveatedRenderingPropertiesVARJO*>(foveatedProperties->next);
                    }
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrEnumerateViewConfigurations
        XrResult xrEnumerateViewConfigurations(XrInstance instance,
                                               XrSystemId systemId,
                                               uint32_t viewConfigurationTypeCapacityInput,
                                               uint32_t* viewConfigurationTypeCountOutput,
                                               XrViewConfigurationType* viewConfigurationTypes) override {
            TraceLoggingWrite(g_traceProvider,
                              "xrEnumerateViewConfigurations",
                              TLXArg(instance, "Instance"),
                              TLArg((int)systemId, "SystemId"),
                              TLArg(viewConfigurationTypeCapacityInput, "ViewConfigurationTypeCapacityInput"));

            XrResult result = XR_ERROR_RUNTIME_FAILURE;
            if (isSystemHandled(systemId) && !m_unadvertiseQuadViews) {
                if (viewConfigurationTypeCapacityInput) {
                    result = OpenXrApi::xrEnumerateViewConfigurations(instance,
                                                                      systemId,
                                                                      viewConfigurationTypeCapacityInput - 1,
                                                                      viewConfigurationTypeCountOutput,
                                                                      viewConfigurationTypes + 1);
                    if (XR_SUCCEEDED(result)) {
                        // Prepend (since we prefer quad views).
                        viewConfigurationTypes[0] = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO;
                        (*viewConfigurationTypeCountOutput)++;
                    }
                } else {
                    result = OpenXrApi::xrEnumerateViewConfigurations(
                        instance, systemId, 0, viewConfigurationTypeCountOutput, nullptr);
                    if (XR_SUCCEEDED(result)) {
                        (*viewConfigurationTypeCountOutput)++;
                    }
                }
            } else {
                result = OpenXrApi::xrEnumerateViewConfigurations(instance,
                                                                  systemId,
                                                                  viewConfigurationTypeCapacityInput,
                                                                  viewConfigurationTypeCountOutput,
                                                                  viewConfigurationTypes);
            }

            if (XR_SUCCEEDED(result)) {
                TraceLoggingWrite(g_traceProvider,
                                  "xrEnumerateViewConfigurations",
                                  TLArg(*viewConfigurationTypeCountOutput, "ViewConfigurationTypeCountOutput"));

                if (viewConfigurationTypeCapacityInput && viewConfigurationTypes) {
                    for (uint32_t i = 0; i < *viewConfigurationTypeCountOutput; i++) {
                        TraceLoggingWrite(g_traceProvider,
                                          "xrEnumerateViewConfigurations",
                                          TLArg(xr::ToCString(viewConfigurationTypes[i]), "ViewConfigurationType"));
                    }
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrEnumerateViewConfigurationViews
        XrResult xrEnumerateViewConfigurationViews(XrInstance instance,
                                                   XrSystemId systemId,
                                                   XrViewConfigurationType viewConfigurationType,
                                                   uint32_t viewCapacityInput,
                                                   uint32_t* viewCountOutput,
                                                   XrViewConfigurationView* views) override {
            TraceLoggingWrite(g_traceProvider,
                              "xrEnumerateViewConfigurationViews",
                              TLXArg(instance, "Instance"),
                              TLArg((int)systemId, "SystemId"),
                              TLArg(viewCapacityInput, "ViewCapacityInput"),
                              TLArg(xr::ToCString(viewConfigurationType), "ViewConfigurationType"));

            XrResult result = XR_ERROR_RUNTIME_FAILURE;
            if (isSystemHandled(systemId) && viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO) {
                if (viewCapacityInput) {
                    XrViewConfigurationView stereoViews[xr::StereoView::Count]{{XR_TYPE_VIEW_CONFIGURATION_VIEW},
                                                                               {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
                    if (viewCapacityInput >= xr::QuadView::Count) {
                        result = OpenXrApi::xrEnumerateViewConfigurationViews(instance,
                                                                              systemId,
                                                                              XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                                              xr::StereoView::Count,
                                                                              viewCountOutput,
                                                                              stereoViews);
                    } else {
                        result = XR_ERROR_SIZE_INSUFFICIENT;
                    }

                    if (XR_SUCCEEDED(result)) {
                        *viewCountOutput = xr::QuadView::Count;

                        for (uint32_t i = 0; i < *viewCountOutput; i++) {
                            if (views[i].type != XR_TYPE_VIEW_CONFIGURATION_VIEW) {
                                return XR_ERROR_VALIDATION_FAILURE;
                            }
                        }

                        XrExtent2Di stereoResolution = {
                            (int32_t)stereoViews[xr::StereoView::Left].recommendedImageRectWidth,
                            (int32_t)stereoViews[xr::StereoView::Left].recommendedImageRectHeight};

                        // Override default to specify whether foveated rendering is desired when the application does
                        // not specify.
                        bool foveatedRenderingActive = m_trackerType != Tracker::None && m_preferFoveatedRendering;

                        // When foveated rendering extension is active, look whether the application is requesting it
                        // for the views. The spec is a little questionable and calls for each view to have the flag
                        // specified. Here we check that at least one view has the flag on.
                        if (m_requestedFoveatedRendering) {
                            for (uint32_t i = 0; i < *viewCountOutput; i++) {
                                const XrFoveatedViewConfigurationViewVARJO* foveatedViewConfiguration =
                                    reinterpret_cast<const XrFoveatedViewConfigurationViewVARJO*>(views[i].next);
                                while (foveatedViewConfiguration) {
                                    if (foveatedViewConfiguration->type ==
                                        XR_TYPE_FOVEATED_VIEW_CONFIGURATION_VIEW_VARJO) {
                                        foveatedRenderingActive = foveatedRenderingActive ||
                                                                  foveatedViewConfiguration->foveatedRenderingActive;
                                        break;
                                    }
                                    foveatedViewConfiguration =
                                        reinterpret_cast<const XrFoveatedViewConfigurationViewVARJO*>(
                                            foveatedViewConfiguration->next);
                                }
                            }

                            TraceLoggingWrite(g_traceProvider,
                                              "xrEnumerateViewConfigurationViews",
                                              TLArg(foveatedRenderingActive, "FoveatedRenderingActive"));
                        }

                        const float basePixelDensity = stereoViews[xr::StereoView::Left].recommendedImageRectWidth /
                                                       (-m_cachedEyeFov[xr::StereoView::Left].angleLeft +
                                                        m_cachedEyeFov[xr::StereoView::Left].angleRight);

                        // When using quad views, we use 2 peripheral views with lower pixel densities, and 2 focus
                        // views with higher pixel densities.
                        for (uint32_t i = 0; i < *viewCountOutput; i++) {
                            uint32_t referenceFovIndex = i;
                            float pixelDensityMultiplier = m_peripheralPixelDensity;
                            if (i >= xr::StereoView::Count) {
                                pixelDensityMultiplier = m_focusPixelDensity;
                                if (foveatedRenderingActive) {
                                    referenceFovIndex = i + 2;
                                }
                            }

                            float newWidth, newHeight;
                            if (i < xr::StereoView::Count) {
                                newWidth = pixelDensityMultiplier *
                                           stereoViews[i % xr::StereoView::Count].recommendedImageRectWidth;
                                newHeight = pixelDensityMultiplier *
                                            stereoViews[i % xr::StereoView::Count].recommendedImageRectHeight;
                            } else {
                                // DCSVR uneven eyes (0050): the focus is one size in space for both eyes
                                // (dcsvrMeasureEyes), so its images are too: of the two views' mean size.
                                newWidth = pixelDensityMultiplier *
                                           m_horizontalFovSection[foveatedRenderingActive ? 1 : 0] *
                                           (0.5f * (stereoViews[xr::StereoView::Left].recommendedImageRectWidth +
                                                    stereoViews[xr::StereoView::Right].recommendedImageRectWidth));
                                newHeight = pixelDensityMultiplier *
                                            m_verticalFovSection[foveatedRenderingActive ? 1 : 0] *
                                            (0.5f * (stereoViews[xr::StereoView::Left].recommendedImageRectHeight +
                                                     stereoViews[xr::StereoView::Right].recommendedImageRectHeight));
                            }

                            views[i] = stereoViews[i % xr::StereoView::Count];
                            views[i].recommendedImageRectWidth =
                                std::min(AlignTo<2>((uint32_t)newWidth), views[i].maxImageRectWidth);
                            views[i].recommendedImageRectHeight =
                                std::min(AlignTo<2>((uint32_t)newHeight), views[i].maxImageRectHeight);
                        }

                        if (!m_loggedResolution) {
                            // DCSVR (0044): the right eye's size too when the headset's two eyes differ, on the same line:
                            // the engine module sorts DCS's DLSS images by these sizes (dlss_views.h, ParseQvfrLog).
                            const auto rightEye = [&](uint32_t left, uint32_t right) {
                                return views[left].recommendedImageRectWidth == views[right].recommendedImageRectWidth &&
                                               views[left].recommendedImageRectHeight == views[right].recommendedImageRectHeight
                                           ? std::string()
                                           : fmt::format(", right eye {}x{}",
                                                         views[right].recommendedImageRectWidth,
                                                         views[right].recommendedImageRectHeight);
                            };
                            Log(fmt::format("Recommended peripheral resolution: {}x{} ({:.3f}x density){}\n",
                                            views[xr::StereoView::Left].recommendedImageRectWidth,
                                            views[xr::StereoView::Left].recommendedImageRectHeight,
                                            m_peripheralPixelDensity,
                                            rightEye(xr::StereoView::Left, xr::StereoView::Right)));
                            Log(fmt::format("Recommended focus resolution: {}x{} ({:.3f}x density){}\n",
                                            views[xr::QuadView::FocusLeft].recommendedImageRectWidth,
                                            views[xr::QuadView::FocusLeft].recommendedImageRectHeight,
                                            m_focusPixelDensity,
                                            rightEye(xr::QuadView::FocusLeft, xr::QuadView::FocusRight)));

                            // DCSVR uneven eyes (0050): each eye's own pixels.
                            const auto pixels = [](const XrViewConfigurationView& view) {
                                return view.recommendedImageRectWidth * view.recommendedImageRectHeight;
                            };
                            const int32_t stereoPixelsCount =
                                pixels(stereoViews[xr::StereoView::Left]) + pixels(stereoViews[xr::StereoView::Right]);
                            Log(fmt::format("  Stereo pixel count was: {:L} ({}x{})\n",
                                            stereoPixelsCount,
                                            stereoResolution.width,
                                            stereoResolution.height));
                            const uint32_t quadViewsPixelsCount =
                                pixels(views[xr::StereoView::Left]) + pixels(views[xr::StereoView::Right]) +
                                pixels(views[xr::QuadView::FocusLeft]) + pixels(views[xr::QuadView::FocusRight]);
                            Log(fmt::format("  Quad views pixel count is: {:L}\n", quadViewsPixelsCount));
                            Log(fmt::format("  Savings: -{:.1f}%%\n",
                                            100.f * (1.f - (float)quadViewsPixelsCount / stereoPixelsCount)));

                            m_loggedResolution = true;
                        }
                    }
                } else {
                    result = OpenXrApi::xrEnumerateViewConfigurationViews(
                        instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, viewCountOutput, nullptr);
                    if (XR_SUCCEEDED(result)) {
                        *viewCountOutput = xr::QuadView::Count;
                    }
                }
            } else {
                result = OpenXrApi::xrEnumerateViewConfigurationViews(
                    instance, systemId, viewConfigurationType, viewCapacityInput, viewCountOutput, views);
            }

            if (XR_SUCCEEDED(result)) {
                if (viewCapacityInput && views) {
                    for (uint32_t i = 0; i < *viewCountOutput; i++) {
                        TraceLoggingWrite(
                            g_traceProvider,
                            "xrEnumerateViewConfigurationViews",
                            TLArg(i, "ViewIndex"),
                            TLArg(views[i].maxImageRectWidth, "MaxImageRectWidth"),
                            TLArg(views[i].maxImageRectHeight, "MaxImageRectHeight"),
                            TLArg(views[i].maxSwapchainSampleCount, "MaxSwapchainSampleCount"),
                            TLArg(views[i].recommendedImageRectWidth, "RecommendedImageRectWidth"),
                            TLArg(views[i].recommendedImageRectHeight, "RecommendedImageRectHeight"),
                            TLArg(views[i].recommendedSwapchainSampleCount, "RecommendedSwapchainSampleCount"));
                    }
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrEnumerateEnvironmentBlendModes
        XrResult xrEnumerateEnvironmentBlendModes(XrInstance instance,
                                                  XrSystemId systemId,
                                                  XrViewConfigurationType viewConfigurationType,
                                                  uint32_t environmentBlendModeCapacityInput,
                                                  uint32_t* environmentBlendModeCountOutput,
                                                  XrEnvironmentBlendMode* environmentBlendModes) override {
            TraceLoggingWrite(g_traceProvider,
                              "xrEnumerateEnvironmentBlendModes",
                              TLXArg(instance, "Instance"),
                              TLArg((int)systemId, "SystemId"),
                              TLArg(xr::ToCString(viewConfigurationType), "ViewConfigurationType"),
                              TLArg(environmentBlendModeCapacityInput, "EnvironmentBlendModeCapacityInput"));

            // We will implement quad views on top of stereo.
            if (isSystemHandled(systemId) && viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO) {
                viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            }

            const XrResult result = OpenXrApi::xrEnumerateEnvironmentBlendModes(instance,
                                                                                systemId,
                                                                                viewConfigurationType,
                                                                                environmentBlendModeCapacityInput,
                                                                                environmentBlendModeCountOutput,
                                                                                environmentBlendModes);

            if (XR_SUCCEEDED(result)) {
                TraceLoggingWrite(g_traceProvider,
                                  "xrEnumerateEnvironmentBlendModes",
                                  TLArg(*environmentBlendModeCountOutput, "EnvironmentBlendModeCountOutput"));

                if (environmentBlendModeCapacityInput && environmentBlendModes) {
                    for (uint32_t i = 0; i < *environmentBlendModeCountOutput; i++) {
                        TraceLoggingWrite(g_traceProvider,
                                          "xrEnumerateEnvironmentBlendModes",
                                          TLArg(xr::ToCString(environmentBlendModes[i]), "EnvironmentBlendMode"));
                    }
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrGetViewConfigurationProperties
        XrResult xrGetViewConfigurationProperties(XrInstance instance,
                                                  XrSystemId systemId,
                                                  XrViewConfigurationType viewConfigurationType,
                                                  XrViewConfigurationProperties* configurationProperties) override {
            TraceLoggingWrite(g_traceProvider,
                              "xrGetViewConfigurationProperties",
                              TLXArg(instance, "Instance"),
                              TLArg((int)systemId, "SystemId"),
                              TLArg(xr::ToCString(viewConfigurationType), "ViewConfigurationType"));

            // We will implement quad views on top of stereo.
            const XrViewConfigurationType originalViewConfigurationType = viewConfigurationType;
            if (isSystemHandled(systemId) && viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO) {
                viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            }

            const XrResult result = OpenXrApi::xrGetViewConfigurationProperties(
                instance, systemId, viewConfigurationType, configurationProperties);

            if (XR_SUCCEEDED(result)) {
                if (originalViewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO) {
                    configurationProperties->viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO;
                }

                TraceLoggingWrite(
                    g_traceProvider,
                    "xrGetViewConfigurationProperties",
                    TLArg(xr::ToCString(configurationProperties->viewConfigurationType), "ViewConfigurationType"),
                    TLArg(!!configurationProperties->fovMutable, "FovMutable"));
                m_dcsvrFovFixed = !configurationProperties->fovMutable;
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrCreateSession
        XrResult xrCreateSession(XrInstance instance,
                                 const XrSessionCreateInfo* createInfo,
                                 XrSession* session) override {
            if (createInfo->type != XR_TYPE_SESSION_CREATE_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(g_traceProvider,
                              "xrCreateSession",
                              TLXArg(instance, "Instance"),
                              TLArg((int)createInfo->systemId, "SystemId"),
                              TLArg(createInfo->createFlags, "CreateFlags"));

            const XrResult result = OpenXrApi::xrCreateSession(instance, createInfo, session);

            if (XR_SUCCEEDED(result)) {
                TraceLoggingWrite(g_traceProvider, "xrCreateSession", TLXArg(*session, "Session"));

                if (isSystemHandled(createInfo->systemId)) {
                    // Initialize the minimal resources for the rendering code.
                    const XrBaseInStructure* entry = reinterpret_cast<const XrBaseInStructure*>(createInfo->next);
                    while (entry) {
                        if (m_requestedD3D11 && entry->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) {
                            const XrGraphicsBindingD3D11KHR* d3dBindings =
                                reinterpret_cast<const XrGraphicsBindingD3D11KHR*>(entry);
                            initializeDeviceContext(d3dBindings->device);
                            // DCSVR Far depth: pushes must come from this device (or from the one its textures report
                            // behind a proxy such as ReShade's), and only with Far depth enabled is the engine asked to
                            // copy any depth. Off: the engine's DcsVr_QuadViewsDepthWanted() stays 0 and it copies nothing.
                            // DCSVR three views (0.7): the periphery views are always wanted; only an engine that renders
                            // three views pushes them (DcsQvCull [Views] ThreeViews), and then this layer fills the right one.
                            dcsvr::SharedDepthImport().SetDevice(d3dBindings->device);
                            dcsvr::SharedDepthImport().SetWanted(
                                (m_dcsvrFarDepth.enabled ? dcsvr::DepthImport::WantedFocus : 0u) | dcsvr::DepthImport::WantedThreeViews);
                            m_dcsvrThreeViews.Reset();
                            m_dcsvrThreeViews.SetLog([](const std::string& s) { LogText(s); });  // DCSVR log text (0042)
                            // DCSVR Far depth (0041): the Depth boost records of an earlier session never match this one.
                            m_dcsvrBoostHistory.Clear();
                            if (m_dcsvrFarDepth.enabled) {
                                Log("DCSVR Far depth: asking the engine for the depth of both focus views\n");
                            }
                            m_isSupportedGraphicsApi = true;
                            break;
                        }
                        entry = entry->next;
                    }

                    // Initialize the resources for the eye tracker.
                    // DCSVR eye tracker (0042): a tracker the runtime refuses (permission off, tracker switched off or
                    // uncalibrated) leaves the session with the fixed focus instead of failing it.
                    if (m_trackerType != Tracker::None) {
                        try {
                            switch (m_trackerType) {
                            case Tracker::EyeTrackerFB:
                                initializeEyeTrackingFB(*session);
                                break;

                            case Tracker::EyeGazeInteraction:
                                initializeEyeGazeInteraction(*session);
                                break;
                            }

                            XrReferenceSpaceCreateInfo spaceCreateInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
                            spaceCreateInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
                            spaceCreateInfo.poseInReferenceSpace = Pose::Identity();
                            CHECK_XRCMD(OpenXrApi::xrCreateReferenceSpace(*session, &spaceCreateInfo, &m_viewSpace));
                        } catch (std::exception& exc) {
                            dcsvrReleaseEyeTracker();
                            m_trackerType = Tracker::None;
                            LogText(fmt::format("Eye tracking is not supported (the eye tracker could not be started, the "
                                                "fixed focus is used): {}\n",
                                                exc.what()));
                        }
                    }

                    m_needPollEvent = m_needAttachActionSets = m_needSyncActions = true;

                    m_session = *session;
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrDestroySession
        XrResult xrDestroySession(XrSession session) override {
            TraceLoggingWrite(g_traceProvider, "xrDestroySession", TLXArg(session, "Session"));

            // Wait for deferred frames to finish before teardown.
            if (isSessionHandled(session)) {
                dcsvrTurboReset(session);
            }

            const XrResult result = OpenXrApi::xrDestroySession(session);

            if (XR_SUCCEEDED(result)) {
                if (isSessionHandled(session)) {
                    m_dcsvrHeadFocus.NewSession();
                    for (uint32_t i = 0; i < std::size(m_compositionTimer); i++) {
                        m_compositionTimer[i].reset();
                    }
                    for (uint32_t i = 0; i < std::size(m_appFrameGpuTimer); i++) {
                        m_appFrameGpuTimer[i].reset();
                    }
                    m_appFrameCpuTimer.reset();
                    m_appRenderCpuTimer.reset();
                    m_layerContextState.Reset();
                    m_linearClampSampler.Reset();
                    m_noDepthRasterizer.Reset();
                    m_projectionVSConstants.Reset();
                    m_projectionPSConstants.Reset();
                    m_projectionVS.Reset();
                    m_projectionPS.Reset();
                    m_dcsvrCompositionReady = m_dcsvrSharpenNoMemoryLogged = false;
                    m_sharpeningCSConstants.Reset();
                    m_sharpeningCS.Reset();
                    m_dcsvrSharedSharp[0] = m_dcsvrSharedSharp[1] = {};
                    // DCSVR periphery stability: the next session starts over.
                    m_dcsvrTemporalCS.Reset();
                    m_dcsvrTemporalConstants.Reset();
                    for (auto& history : m_dcsvrHistory) {
                        history = {};
                    }
                    m_dcsvrTemporalControl.Invalidate();
                    // DCSVR Far depth: the engine is told nothing is wanted, every held texture is released and the next
                    // session starts over at gain 0.
                    dcsvr::SharedDepthImport().SetWanted(0u);
                    dcsvr::SharedDepthImport().ReleaseAll();
                    m_dcsvrThreeViews.Reset();  // DCSVR three views
                    m_dcsvrBoostHistory.Clear();  // DCSVR Far depth (0041): the Depth boost records go with the session
                    m_dcsvrThreeViewsLeft.Reset();
                    // DCSVR two layers: the output pass is made again with the next session's device; kept, it held
                    // the ended session's device.
                    m_dcsvrTwoLayerConstants.Reset();
                    m_dcsvrTwoLayerPS.Reset();
                    // DCSVR band match (0037): its resources go with the session's device; the next one measures afresh.
                    m_dcsvrBandCS.Reset();
                    m_dcsvrBandConstants.Reset();
                    m_dcsvrBandState.Reset();
                    m_dcsvrBandUav.Reset();
                    m_dcsvrBandSrv.Reset();
                    for (auto& staging : m_dcsvrBandStaging) {
                        staging.Reset();
                    }
                    m_dcsvrBandFrames = 0;
                    m_dcsvrBandCopies = 0;
                    m_dcsvrBandSnap[0] = m_dcsvrBandSnap[1] = true;
                    m_dcsvrBandStatsEye[0] = m_dcsvrBandStatsEye[1] = {};
                    dcsvr::SharedDepthImport().SetDevice(nullptr);
                    dcsvr::SharedDepthImport().SetRenderThread(0);
                    m_dcsvrDepthViews.clear();
                    for (DcsvrField& field : m_dcsvrField) {
                        field = {};
                    }
                    for (auto& jitter : m_dcsvrFarJitter) {
                        jitter.Reset();
                    }
                    m_dcsvrFarControl = dcsvr::DisparityController{};
                    m_dcsvrFarDecision = {};
                    m_dcsvrFarStepWidth = 0.f;
                    m_dcsvrComposedRefused = false;
                    m_dcsvrFarTime = 0;
                    m_dcsvrFarFrameWarp = m_dcsvrFarWarp = false;
                    m_dcsvrFieldCS.Reset();
                    m_dcsvrFarConstants.Reset();
                    m_dcsvrCoverageCS.Reset();
                    m_dcsvrCoverageConstants.Reset();
                    m_dcsvrCoverageCountUav.Reset();
                    m_dcsvrCoverageCount.Reset();
                    m_dcsvrCoverageStaging.Reset();
                    m_dcsvrCoverageStagingTexels = 0;
                    m_dcsvrCoverageCopyFrame = 0;
                    m_dcsvrCoverageEncoding = 0;
                    m_dcsvrCoverageSuspectRun = 0;
                    m_dcsvrCoverageFlips = 0;
                    m_dcsvrCoverageStats = {};
                    m_dcsvrCoverageGridLogged = false;
                    m_dcsvrCoveragePercent = 255;
                    m_dcsvrCoverageLastFrame = 0;
                    m_dcsvrFarKeyOff = m_dcsvrFarKeyDown = false;
                    m_dcsvrFarWarpedCount = m_dcsvrFarHeldCount = m_dcsvrFarWarpedLast = m_dcsvrFarHeldLast = 0;
                    m_dcsvrFarSecondAt = {};
                    dcsvr::DisparityStatus2().store(0u, std::memory_order_relaxed);
                    dcsvr::DisparityStatus().store(0u, std::memory_order_relaxed);

                    m_applicationDevice.Reset();
                    m_renderContext.Reset();

                    m_gazeSpaces.clear();
                    m_swapchains.clear();
                    {
                        std::unique_lock lock(m_dcsvrSubmitMutex);
                        m_dcsvrSubmitFormats.clear();
                        m_dcsvrSubmitLast.clear();
                        m_dcsvrSubmitLines = 0;
                        m_dcsvrSubmitSig.clear();
                        m_dcsvrSubmitDone.store(false, std::memory_order_relaxed);
                    }

                    // DCSVR eye tracker (0042): the session's spaces and FB tracker went with it (the runtime destroys
                    // them), and the next session says again whether it uses quad views (xrSyncActions injects the
                    // eye action set only then).
                    m_viewSpace = XR_NULL_HANDLE;
                    m_eyeSpace = XR_NULL_HANDLE;
                    m_eyeTrackerFB = XR_NULL_HANDLE;
                    m_useQuadViews = false;
                    m_fullFovResolution = {};  // DCSVR eye views (0055): the next session's own

                    m_session = XR_NULL_HANDLE;
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrBeginSession
        XrResult xrBeginSession(XrSession session, const XrSessionBeginInfo* beginInfo) override {
            if (beginInfo->type != XR_TYPE_SESSION_BEGIN_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(
                g_traceProvider,
                "xrBeginSession",
                TLXArg(session, "Session"),
                TLArg(xr::ToCString(beginInfo->primaryViewConfigurationType), "PrimaryViewConfigurationType"));

            // DCSVR turbo (0053): a session begun again starts without the frame Turbo waited for before its end.
            if (isSessionHandled(session)) {
                dcsvrTurboReset(session);
            }

            // We will implement quad views on top of stereo.
            XrSessionBeginInfo chainBeginInfo = *beginInfo;
            if (isSessionHandled(session) &&
                beginInfo->primaryViewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO) {
                // The concept of enumerating view configuration types and graphics API are decoupled.
                // We try to fail as gracefully as possible when we cannot support the configuration.
                if (!m_isSupportedGraphicsApi) {
                    ErrorLog("Session is using an unsupported graphics API\n");
                    return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
                }

                Log("Session is using quad views\n");
                m_useQuadViews = true;
                chainBeginInfo.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            } else {
                Log("Session is not using quad views\n");
            }

            const XrResult result = OpenXrApi::xrBeginSession(session, &chainBeginInfo);

            if (XR_SUCCEEDED(result)) {
                if (isSessionHandled(session)) {
                    // Make sure we have the prerequisite data to compute the views in subsequent calls.
                    populateFovTables(m_systemId, session);

                    if (m_useQuadViews) {
                        if (m_smoothenFocusViewEdges) {
                            Log(fmt::format("Edge smoothing: {:.2f}\n", m_smoothenFocusViewEdges));
                            if (m_focusViewShape >= 1.f) {
                                Log(fmt::format("Focus view shape: rounded, exponent {:.1f}\n", m_focusViewShape));
                            }
                        } else {
                            Log("Edge smoothing: Disabled\n");
                        }
                        if (m_sharpenFocusView) {
                            Log(fmt::format("Sharpening: {:.2f}\n", m_sharpenFocusView));
                        } else {
                            Log("Sharpening: Disabled\n");
                        }
                        Log(fmt::format("Turbo: {}\n", m_useTurboMode ? "Enabled" : "Disabled"));
                        if (m_dcsvrTwoLayers) {
                            Log(fmt::format("DCSVR two layers: on ({}), focus with the fade in alpha, periphery {}{}\n",
                                            m_dcsvrTwoLayers == 2 ? "one array swapchain per layer" : "one swapchain per eye and layer",
                                            dcsvrTwoLayerPeripheryPass() ? "from its own pass" : "as the application submits it",
                                            m_dcsvrFarDepth.enabled ? ", Far depth in both passes" : ""));
                        }
                    }

                    m_lastGoodEyeTrackingData = std::chrono::steady_clock::now();
                    m_lastGoodEyeGaze.reset();
                    m_loggedEyeTrackingWarning = false;
                    m_dcsvrEyeGazeReadErrorLogged = false;  // DCSVR eye tracker (0042)
                    m_framesElapsed = 0;

                    // HACK: The Oculus runtime hangs upon the first xrWaitFrame() following a session restart. Add a
                    // call to unblock their state machine.
                    {
                        TraceLocalActivity(local);
                        TraceLoggingWriteStart(local, "xrBeginSession_StaleBeginFrame");
                        const XrResult result2 = OpenXrApi::xrBeginFrame(session, nullptr);
                        TraceLoggingWriteStop(
                            local, "xrBeginSession_StaleBeginFrame", TLArg(xr::ToCString(result2), "Result"));
                    }
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrAttachSessionActionSets
        XrResult xrAttachSessionActionSets(XrSession session, const XrSessionActionSetsAttachInfo* attachInfo) {
            if (attachInfo->type != XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(g_traceProvider, "xrAttachSessionActionSets", TLXArg(session, "Session"));
            for (uint32_t i = 0; i < attachInfo->countActionSets; i++) {
                TraceLoggingWrite(
                    g_traceProvider, "xrAttachSessionActionSets", TLXArg(attachInfo->actionSets[i], "ActionSet"));
            }

            XrSessionActionSetsAttachInfo chainAttachInfo = *attachInfo;
            std::vector<XrActionSet> actionSets;
            // DCSVR eye tracker (0042): only while the eye-gaze tracker is in use (a failed start leaves the action set).
            if (isSessionHandled(session) && m_eyeTrackerActionSet != XR_NULL_HANDLE &&
                m_trackerType == Tracker::EyeGazeInteraction) {
                // Suggest the bindings for the eye tracker. We do this last in order to override previous bindings the
                // application may have done.
                // DCSVR eye tracker (0042): once per instance. Once the action set is attached to a session its
                // bindings are fixed, and a suggestion for a later session is refused (XR_ERROR_ACTIONSETS_ALREADY_ATTACHED):
                // that is no failure. Any other refusal is logged and the application's own attach goes on.
                if (!m_dcsvrEyeGazeBindingSuggested) {
                    XrActionSuggestedBinding binding;
                    binding.action = m_eyeGazeAction;

                    XrInteractionProfileSuggestedBinding suggestedBindings{
                        XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING, nullptr};
                    CHECK_XRCMD(OpenXrApi::xrStringToPath(
                        GetXrInstance(), "/user/eyes_ext/input/gaze_ext/pose", &binding.binding));
                    CHECK_XRCMD(OpenXrApi::xrStringToPath(OpenXrApi::GetXrInstance(),
                                                          "/interaction_profiles/ext/eye_gaze_interaction",
                                                          &suggestedBindings.interactionProfile));
                    suggestedBindings.suggestedBindings = &binding;
                    suggestedBindings.countSuggestedBindings = 1;
                    const XrResult suggestResult =
                        OpenXrApi::xrSuggestInteractionProfileBindings(GetXrInstance(), &suggestedBindings);
                    if (XR_SUCCEEDED(suggestResult) || suggestResult == XR_ERROR_ACTIONSETS_ALREADY_ATTACHED) {
                        m_dcsvrEyeGazeBindingSuggested = true;
                    } else {
                        Log("Eye tracker: the eye gaze binding was refused (%s)\n", xr::ToCString(suggestResult));
                    }
                }

                // Inject our actionset.
                actionSets.assign(chainAttachInfo.actionSets,
                                  chainAttachInfo.actionSets + chainAttachInfo.countActionSets);
                actionSets.push_back(m_eyeTrackerActionSet);
                TraceLoggingWrite(
                    g_traceProvider, "xrAttachSessionActionSets", TLXArg(m_eyeTrackerActionSet, "EyeTrackerActionSet"));

                chainAttachInfo.actionSets = actionSets.data();
                chainAttachInfo.countActionSets = static_cast<uint32_t>(actionSets.size());
            }

            const XrResult result = OpenXrApi::xrAttachSessionActionSets(session, &chainAttachInfo);

            m_needAttachActionSets = false;

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrLocateViews
        XrResult xrLocateViews(XrSession session,
                               const XrViewLocateInfo* viewLocateInfo,
                               XrViewState* viewState,
                               uint32_t viewCapacityInput,
                               uint32_t* viewCountOutput,
                               XrView* views) override {
            if (viewLocateInfo->type != XR_TYPE_VIEW_LOCATE_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(g_traceProvider,
                              "xrLocateViews",
                              TLXArg(session, "Session"),
                              TLArg(xr::ToCString(viewLocateInfo->viewConfigurationType), "ViewConfigurationType"),
                              TLArg(viewLocateInfo->displayTime, "DisplayTime"),
                              TLXArg(viewLocateInfo->space, "Space"),
                              TLArg(viewCapacityInput, "ViewCapacityInput"));

            XrResult result = XR_ERROR_RUNTIME_FAILURE;
            if (isSessionHandled(session)) {
                if (viewLocateInfo->viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO) {
                    if (m_useQuadViews) {
                        dcsvrLiveGazeTake();
                        XrViewLocateInfo chainViewLocateInfo = *viewLocateInfo;
                        chainViewLocateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

                        if (viewCapacityInput) {
                            if (viewCapacityInput >= xr::QuadView::Count) {
                                result = OpenXrApi::xrLocateViews(session,
                                                                  &chainViewLocateInfo,
                                                                  viewState,
                                                                  xr::StereoView::Count,
                                                                  viewCountOutput,
                                                                  views);
                            } else {
                                result = XR_ERROR_SIZE_INSUFFICIENT;
                            }

                            if (XR_SUCCEEDED(result)) {
                                *viewCountOutput = xr::QuadView::Count;

                                for (uint32_t i = 0; i < *viewCountOutput; i++) {
                                    if (views[i].type != XR_TYPE_VIEW) {
                                        return XR_ERROR_VALIDATION_FAILURE;
                                    }
                                }

                                dcsvrFollowViews(session, viewLocateInfo->displayTime, viewState->viewStateFlags, views);

                                if (viewState->viewStateFlags &
                                    (XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
                                    // Override default to specify whether foveated rendering is desired when the
                                    // application does not specify.
                                    bool foveatedRenderingActive =
                                        m_trackerType != Tracker::None && m_preferFoveatedRendering;

                                    if (m_requestedFoveatedRendering) {
                                        const XrViewLocateFoveatedRenderingVARJO* foveatedLocate =
                                            reinterpret_cast<const XrViewLocateFoveatedRenderingVARJO*>(
                                                viewLocateInfo->next);
                                        while (foveatedLocate) {
                                            if (foveatedLocate->type == XR_TYPE_VIEW_LOCATE_FOVEATED_RENDERING_VARJO) {
                                                foveatedRenderingActive = foveatedLocate->foveatedRenderingActive;
                                                break;
                                            }
                                            foveatedLocate =
                                                reinterpret_cast<const XrViewLocateFoveatedRenderingVARJO*>(
                                                    foveatedLocate->next);
                                        }

                                        TraceLoggingWrite(g_traceProvider,
                                                          "xrLocateViews",
                                                          TLArg(foveatedRenderingActive, "FoveatedRenderingActive"));
                                    }

                                    // Query the eye tracker if needed.
                                    bool isGazeValid = false;
                                    XrVector3f gazeUnitVector{};
                                    if (foveatedRenderingActive) {
                                        isGazeValid = getEyeGaze(
                                            viewLocateInfo->displayTime, false /* getStateOnly */, gazeUnitVector);
                                    }
                                    // DCSVR head-turn compensation: whether these views were turned. The gaze is in the head the
                                    // runtime gave, and so is all that is made of it up to the focus's place.
                                    dcsvr_edge_lead::Entry dcsvrTurned;
                                    const bool dcsvrIsTurned = dcsvr_edge_lead::find(m_dcsvrEdgeTurns.get(), viewLocateInfo->displayTime, dcsvrTurned);
                                    // DCSVR saccade: gaze speed once per located frame, statistics every 30 s.
                                    if (isGazeValid)
                                        m_dcsvrFilter.UpdateSpeed(viewLocateInfo->displayTime, gazeUnitVector.x, gazeUnitVector.y, gazeUnitVector.z, m_dcsvrGaze);
                                    // DCSVR periphery stability: this display time's gaze and saccade state, one record
                                    // for both eyes, read when the frame is submitted.
                                    // DCSVR gaze export: recorded whether the periphery stability is on or not, for the
                                    // pupil shift layer (DcsVr_QuadViewsGaze).
                                    {
                                        dcsvr::GazeSample sample{viewLocateInfo->displayTime};
                                        sample.valid = isGazeValid && std::isfinite(gazeUnitVector.x) &&
                                                       std::isfinite(gazeUnitVector.y) && std::isfinite(gazeUnitVector.z);
                                        sample.inSaccade = sample.valid && m_dcsvrFilter.InSaccade();
                                        if (sample.valid) {
                                            sample.dir[0] = gazeUnitVector.x;
                                            sample.dir[1] = gazeUnitVector.y;
                                            sample.dir[2] = gazeUnitVector.z;
                                        }
                                        if (sample.valid) {
                                            const dcsvr::Quat eyeInView[xr::StereoView::Count] = {
                                                {m_cachedEyePoses[0].orientation.x, m_cachedEyePoses[0].orientation.y,
                                                 m_cachedEyePoses[0].orientation.z, m_cachedEyePoses[0].orientation.w},
                                                {m_cachedEyePoses[1].orientation.x, m_cachedEyePoses[1].orientation.y,
                                                 m_cachedEyePoses[1].orientation.z, m_cachedEyePoses[1].orientation.w}};
                                            sample.SetEyes(eyeInView);
                                            // The eyes' own axes are the exported ones. Where the gaze lies on the picture is
                                            // a place on the drawn view.
                                            if (dcsvrIsTurned) {
                                                dcsvr_edge_lead::in_head_to_drawn(dcsvrTurned, sample.dir);
                                            }
                                        }
                                        m_dcsvrGazeHistory.Record(sample);
                                    }
                                    if (m_dcsvrGaze.widening || m_dcsvrGaze.deadzoneDeg > 0.f || m_dcsvrGaze.glideMs > 0.f) {
                                        const auto statsNow = std::chrono::steady_clock::now();
                                        if (m_dcsvrStatsAt.time_since_epoch().count() == 0) m_dcsvrStatsAt = statsNow;
                                        const auto& stats = m_dcsvrFilter.Stats();
                                        if (statsNow - m_dcsvrStatsAt >= std::chrono::seconds(30) && stats.eyeFrames > 0) {
                                            Log(fmt::format("DCSVR gaze: {} eye-frames, {} saccades, widened {} ({:.1f}%%), held {} ({:.1f}%%), peak {:.0f} deg/s; "
                                                            "landings {}, missed the sharp area {} ({:.1f}%%); repeated samples {}; lost gaze eased {}; glided {} (glide {:.0f} ms)\n",
                                                            stats.eyeFrames, stats.saccades, stats.widened, 100.0 * stats.widened / stats.eyeFrames,
                                                            stats.held, 100.0 * stats.held / stats.eyeFrames, stats.peakSpeed,
                                                            stats.landings, stats.missed, stats.landings ? 100.0 * stats.missed / stats.landings : 0.0,
                                                            stats.repeated, stats.eased, stats.glided, m_dcsvrGaze.glideMs));
                                            m_dcsvrFilter.ResetStats();
                                            m_dcsvrStatsAt = statsNow;
                                        }
                                    }

                                    // Fixed focus only. A lost eye-tracking sample still follows the gaze filter.
                                    const bool headFocus = m_forceNoEyeTracking && m_dcsvrHead.enabled;
                                    if (m_forceNoEyeTracking && (viewState->viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
                                        m_dcsvrHeadFocus.Update(views, viewLocateInfo->space, viewLocateInfo->displayTime, m_dcsvrHead);
                                    }

                                    // Set up the focus view.
                                    for (uint32_t i = xr::StereoView::Count; i < *viewCountOutput; i++) {
                                        const uint32_t stereoViewIndex = i - xr::StereoView::Count;

                                        views[i].pose = views[stereoViewIndex].pose;
                                        if (headFocus) {
                                            const auto& outer = m_cachedEyeFov[stereoViewIndex];
                                            auto& focus = views[i].fov;
                                            focus = m_cachedEyeFov[i];
                                            dcsvr::HeadFocus::Move(focus.angleLeft, focus.angleRight, outer.angleLeft,
                                                                   outer.angleRight, m_dcsvrHeadFocus.shift.yaw);
                                            dcsvr::HeadFocus::Move(focus.angleDown, focus.angleUp, outer.angleDown,
                                                                   outer.angleUp, m_dcsvrHeadFocus.shift.pitch);
                                            continue;
                                        }

                                        XrView viewForGazeProjection{};
                                        viewForGazeProjection.pose = m_cachedEyePoses[stereoViewIndex];
                                        viewForGazeProjection.fov = views[stereoViewIndex].fov;
                                        XrVector2f projectedGaze;
                                        // DCSVR lost gaze: past Quad Views' cache, the focus eases to the fixed one.
                                        bool dcsvrEased = false;
                                        float dcsvrEaseProgress = 0.f;
                                        if (!isGazeValid) {
                                            const XrFovf& sf = m_cachedEyeFov[stereoViewIndex];
                                            const XrFovf& ff = m_cachedEyeFov[i];
                                            const float sl = std::tan(sf.angleLeft), sr = std::tan(sf.angleRight);
                                            const float sd = std::tan(sf.angleDown), su = std::tan(sf.angleUp);
                                            const XrVector2f offset =
                                                dcsvrOffset(stereoViewIndex, m_horizontalFocusOffset, m_verticalFocusOffset);
                                            const dcsvr::GazeVec2 fixedCentre{
                                                (std::tan(ff.angleLeft) + std::tan(ff.angleRight) - sl - sr) / (sr - sl) - offset.x,
                                                (std::tan(ff.angleDown) + std::tan(ff.angleUp) - sd - su) / (su - sd) - offset.y};
                                            const dcsvr::GazeVec2 lastGaze{m_dcsvrGivenGaze[stereoViewIndex].x - offset.x,
                                                                           m_dcsvrGivenGaze[stereoViewIndex].y - offset.y};
                                            dcsvr::GazeVec2 eased{};
                                            if (sr > sl && su > sd &&
                                                m_dcsvrFilter.Ease((int)stereoViewIndex, viewLocateInfo->displayTime, lastGaze, fixedCentre, m_dcsvrGaze, eased,
                                                                   &dcsvrEaseProgress)) {
                                                dcsvrEased = true;
                                                projectedGaze = {eased.x, eased.y};
                                            }
                                        }
                                        // DCSVR invalid gaze: a gaze that is not finite counts as no gaze.
                                        if (!dcsvrEased && (!isGazeValid ||
                                            !ProjectPoint(viewForGazeProjection, gazeUnitVector, m_dcsvrGaze.focusDistance,
                                                          dcsvrEyeShift(stereoViewIndex), projectedGaze) ||
                                            !std::isfinite(projectedGaze.x) || !std::isfinite(projectedGaze.y))) {
                                            views[i].fov = m_cachedEyeFov[i];

                                        } else {
                                            // Shift FOV according to the eye gaze.
                                            // We also widen the FOV when near the edges of the headset to make sure
                                            // there's enough overlap between the two eyes.
                                            TraceLoggingWrite(
                                                g_traceProvider,
                                                "xrLocateViews",
                                                TLArg(i, "ViewIndex"),
                                                TLArg(xr::ToString(projectedGaze).c_str(), "ProjectedGaze"));
                                            if (!dcsvrEased) {
                                                // DCSVR saccade: the eye's velocity in this view gives the lead; at
                                                // fixation, movements inside the deadzone keep the focus where it is.
                                                // (Not while the focus eases to the fixed one: there is no gaze.)
                                                const XrFovf& eyeFov = m_cachedEyeFov[stereoViewIndex];
                                                const dcsvr::GazeVec2 gazed = m_dcsvrFilter.Eye((int)stereoViewIndex, viewLocateInfo->displayTime,
                                                    {projectedGaze.x, projectedGaze.y},
                                                    dcsvr::GazeFilter::NdcPerDegree(std::tan(eyeFov.angleLeft), std::tan(eyeFov.angleRight)),
                                                    dcsvr::GazeFilter::NdcPerDegree(std::tan(eyeFov.angleDown), std::tan(eyeFov.angleUp)), m_dcsvrGaze);
                                                projectedGaze = {gazed.x, gazed.y};
                                            }
                                            const XrVector2f dcsvrFocusOffset =
                                                dcsvrOffset(stereoViewIndex, m_horizontalFocusOffset, m_verticalFocusOffset);
                                            m_dcsvrGivenGaze[stereoViewIndex] = projectedGaze + dcsvrFocusOffset;
                                            if (dcsvrIsTurned) {
                                                // DCSVR head-turn compensation: the same point of the world on the view DCS draws. A
                                                // focus on its way to the fixed one, which is fixed on the drawn view, lets
                                                // go of that point as it goes.
                                                const XrFovf& eyeFov = viewForGazeProjection.fov;
                                                const dcsvr::GazeVec2 drawn = dcsvr::EdgeToDrawn(
                                                    dcsvrTurned, stereoViewIndex,
                                                    {std::tan(eyeFov.angleLeft), std::tan(eyeFov.angleRight), std::tan(eyeFov.angleDown), std::tan(eyeFov.angleUp)},
                                                    {projectedGaze.x, projectedGaze.y}, 1.f - dcsvrEaseProgress);
                                                projectedGaze = {drawn.x, drawn.y};
                                            }
                                            m_eyeGaze[stereoViewIndex] = projectedGaze + dcsvrFocusOffset;
                                            // DCSVR uneven eyes (0050): the way from the resting gaze, the sections and
                                            // the offsets in the unit both eyes share (dcsvrMeasureEyes).
                                            // DCSVR right eye's offset (0051): across, the gaze's own way, without the
                                            // offset. An offset on each eye says where that eye's focus lies around the
                                            // gaze, not that the gaze is off centre, and could widen one eye's only.
                                            const XrVector2f& unit = m_dcsvrUnit[stereoViewIndex];
                                            const XrVector2f v{
                                                (projectedGaze.x - m_centerOfFov[stereoViewIndex].x) / unit.x,
                                                (m_eyeGaze[stereoViewIndex].y - m_centerOfFov[stereoViewIndex].y) / unit.y};
                                            // DCSVR lost gaze: while the focus eases, its size eases to the fixed focus's too.
                                            const float horizontalFovSection = unit.x * dcsvr::GazeFilter::EaseSection(
                                                m_horizontalFovSection[1] *
                                                (1.f + (std::clamp(abs(v.x) - m_focusWideningDeadzone, 0.f, 1.f) *
                                                        m_horizontalFocusWideningMultiplier)),
                                                m_horizontalFovSection[0], dcsvrEased ? dcsvrEaseProgress : 0.f);
                                            const float verticalFovSection = unit.y * dcsvr::GazeFilter::EaseSection(
                                                m_verticalFovSection[1] *
                                                (1.f + (std::clamp(abs(v.y) - m_focusWideningDeadzone, 0.f, 1.f) *
                                                        m_verticalFocusWideningMultiplier)),
                                                m_verticalFovSection[0], dcsvrEased ? dcsvrEaseProgress : 0.f);
                                            XrVector2f min{
                                                std::clamp(
                                                    m_eyeGaze[stereoViewIndex].x - horizontalFovSection, -1.f, 1.f),
                                                std::clamp(
                                                    m_eyeGaze[stereoViewIndex].y - verticalFovSection, -1.f, 1.f)};
                                            XrVector2f max{
                                                std::clamp(
                                                    m_eyeGaze[stereoViewIndex].x + horizontalFovSection, -1.f, 1.f),
                                                std::clamp(
                                                    m_eyeGaze[stereoViewIndex].y + verticalFovSection, -1.f, 1.f)};
                                            {
                                                // DCSVR saccade: reach ahead along the eye's motion (same focus pixels).
                                                dcsvr::GazeVec2 lo{min.x, min.y}, hi{max.x, max.y};
                                                if (m_dcsvrFilter.Extend((int)stereoViewIndex, viewLocateInfo->displayTime, lo, hi, m_dcsvrGaze)) {
                                                    min = {lo.x, lo.y};
                                                    max = {hi.x, hi.y};
                                                }
                                                // DCSVR landing check: the box this display time shows (statistics only).
                                                m_dcsvrFilter.Record((int)stereoViewIndex, viewLocateInfo->displayTime, {min.x, min.y}, {max.x, max.y});
                                            }
                                            TraceLoggingWrite(g_traceProvider,
                                                              "xrLocateViews",
                                                              TLArg(i, "ViewIndex"),
                                                              TLArg(xr::ToString(min).c_str(), "FocusTopLeft"),
                                                              TLArg(xr::ToString(max).c_str(), "FocusBottomRight"));
                                            try {
                                                views[i].fov =
                                                    xr::math::ComputeBoundingFov(m_cachedEyeFov[stereoViewIndex], min, max);
                                            } catch (const std::exception&) {
                                                // DCSVR invalid gaze: a degenerate focus area falls back to the fixed one.
                                                views[i].fov = m_cachedEyeFov[i];
                                            }
                                        }
                                    }
                                } else {
                                    // DCSVR (0045): success without a valid view pose (tracking lost). The focus views
                                    // are filled here too, never left as the caller's buffer held them: their eye's pose
                                    // as the runtime gave it and the fixed focus area.
                                    for (uint32_t i = xr::StereoView::Count; i < xr::QuadView::Count; i++) {
                                        views[i].pose = views[i - xr::StereoView::Count].pose;
                                        views[i].fov = m_cachedEyeFov[i];
                                    }
                                }
                                dcsvrFocusHandOut(viewLocateInfo->displayTime, views);
                            }
                        } else {
                            result = OpenXrApi::xrLocateViews(
                                session, &chainViewLocateInfo, viewState, 0, viewCountOutput, nullptr);
                            if (XR_SUCCEEDED(result)) {
                                *viewCountOutput = xr::QuadView::Count;
                            }
                        }
                    } else {
                        result = XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
                    }
                } else {
                    if (!m_useQuadViews) {
                        result = OpenXrApi::xrLocateViews(
                            session, viewLocateInfo, viewState, viewCapacityInput, viewCountOutput, views);
                    } else {
                        result = XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
                    }
                }
            } else {
                result = OpenXrApi::xrLocateViews(
                    session, viewLocateInfo, viewState, viewCapacityInput, viewCountOutput, views);
            }

            if (XR_SUCCEEDED(result)) {
                TraceLoggingWrite(g_traceProvider, "xrLocateViews", TLArg(*viewCountOutput, "ViewCountOutput"));

                if (viewCapacityInput && views) {
                    for (uint32_t i = 0; i < *viewCountOutput; i++) {
                        TraceLoggingWrite(g_traceProvider,
                                          "xrLocateViews",
                                          TLArg(i, "ViewIndex"),
                                          TLArg(xr::ToString(views[i].pose).c_str(), "Pose"),
                                          TLArg(xr::ToString(views[i].fov).c_str(), "Fov"));
                    }
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrCreateSwapchain
        XrResult xrCreateSwapchain(XrSession session,
                                   const XrSwapchainCreateInfo* createInfo,
                                   XrSwapchain* swapchain) override {
            if (createInfo->type != XR_TYPE_SWAPCHAIN_CREATE_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(g_traceProvider,
                              "xrCreateSwapchain",
                              TLXArg(session, "Session"),
                              TLArg(createInfo->arraySize, "ArraySize"),
                              TLArg(createInfo->width, "Width"),
                              TLArg(createInfo->height, "Height"),
                              TLArg(createInfo->createFlags, "CreateFlags"),
                              TLArg(createInfo->format, "Format"),
                              TLArg(createInfo->faceCount, "FaceCount"),
                              TLArg(createInfo->mipCount, "MipCount"),
                              TLArg(createInfo->sampleCount, "SampleCount"),
                              TLArg(createInfo->usageFlags, "UsageFlags"));

            const XrResult result = OpenXrApi::xrCreateSwapchain(session, createInfo, swapchain);

            if (XR_SUCCEEDED(result)) {
                TraceLoggingWrite(g_traceProvider, "xrCreateSwapchain", TLXArg(*swapchain, "Swapchain"));

                if (isSessionHandled(session)) {
                    std::unique_lock lock(m_swapchainsMutex);
                    Swapchain newEntry{};
                    newEntry.createInfo = *createInfo;
                    newEntry.createInfo.next = nullptr;  // the application's, gone after this call
                    m_swapchains.insert_or_assign(*swapchain, std::move(newEntry));
                }
                dcsvrNoteSwapchain(*swapchain, *createInfo);
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrDestroySwapchain
        XrResult xrDestroySwapchain(XrSwapchain swapchain) override {
            TraceLoggingWrite(g_traceProvider, "xrDestroySwapchain", TLXArg(swapchain, "Swapchain"));

            // In Turbo Mode, make sure there is no pending frame that may potentially hold onto the swapchain.
            {
                std::unique_lock lock(m_frameMutex);

                // DCSVR turbo (0053): not while it waits for an xrBeginFrame the application has yet to call.
                if (m_asyncWaitPromise.valid() && !m_dcsvrRealWaits) {
                    TraceLocalActivity(local);

                    TraceLoggingWriteStart(local, "xrDestroySwapchain_AsyncWaitNow");
                    dcsvrTurboSettled();
                    TraceLoggingWriteStop(local, "xrDestroySwapchain_AsyncWaitNow");
                }
            }

            const XrResult result = OpenXrApi::xrDestroySwapchain(swapchain);

            if (XR_SUCCEEDED(result)) {
                std::unique_lock lock(m_swapchainsMutex);

                auto it = m_swapchains.find(swapchain);
                if (it != m_swapchains.end()) {
                    Swapchain& entry = it->second;
                    for (uint32_t i = 0; i < xr::StereoView::Count; i++) {
                        if (entry.fullFovSwapchain[i] != XR_NULL_HANDLE) {
                            OpenXrApi::xrDestroySwapchain(entry.fullFovSwapchain[i]);
                            dcsvrForgetSwapchain(entry.fullFovSwapchain[i]);
                        }
                        // DCSVR two layers: the output swapchains hung on this entry.
                        if (entry.dcsvrPeripheryOut[i].handle != XR_NULL_HANDLE) {
                            OpenXrApi::xrDestroySwapchain(entry.dcsvrPeripheryOut[i].handle);
                            dcsvrForgetSwapchain(entry.dcsvrPeripheryOut[i].handle);
                        }
                        if (entry.dcsvrFocusOut[i].handle != XR_NULL_HANDLE) {
                            OpenXrApi::xrDestroySwapchain(entry.dcsvrFocusOut[i].handle);
                            dcsvrForgetSwapchain(entry.dcsvrFocusOut[i].handle);
                        }
                    }
                    m_swapchains.erase(it);
                }
                dcsvrForgetSwapchain(swapchain);
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrAcquireSwapchainImage
        XrResult xrAcquireSwapchainImage(XrSwapchain swapchain,
                                         const XrSwapchainImageAcquireInfo* acquireInfo,
                                         uint32_t* index) override {
            TraceLoggingWrite(g_traceProvider, "xrAcquireSwapchainImage", TLXArg(swapchain, "Swapchain"));

            if (m_useQuadViews && m_needDeferredSwapchainReleaseQuirk) {
                std::unique_lock lock(m_swapchainsMutex);

                auto it = m_swapchains.find(swapchain);
                if (it != m_swapchains.end()) {
                    if (it->second.deferredRelease) {
                        // Release the previous image before acquiring a new one.
                        TraceLoggingWrite(g_traceProvider,
                                          "xrAcquireSwapchainImage_DeferredSwapchainRelease",
                                          TLXArg(swapchain, "Swapchain"));
                        CHECK_XRCMD(OpenXrApi::xrReleaseSwapchainImage(swapchain, nullptr));
                        it->second.deferredRelease = false;
                    }
                }
            }

            const XrResult result = OpenXrApi::xrAcquireSwapchainImage(swapchain, acquireInfo, index);

            if (XR_SUCCEEDED(result)) {
                TraceLoggingWrite(g_traceProvider, "xrAcquireSwapchainImage", TLArg(*index, "Index"));

                std::unique_lock lock(m_swapchainsMutex);

                auto it = m_swapchains.find(swapchain);
                if (it != m_swapchains.end()) {
                    Swapchain& entry = it->second;
                    entry.acquiredIndex.push_back(*index);
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrReleaseSwapchainImage
        XrResult xrReleaseSwapchainImage(XrSwapchain swapchain,
                                         const XrSwapchainImageReleaseInfo* releaseInfo) override {
            TraceLoggingWrite(g_traceProvider, "xrReleaseSwapchainImage", TLXArg(swapchain, "Swapchain"));

            bool deferRelease = false;
            if (m_useQuadViews && m_needDeferredSwapchainReleaseQuirk) {
                std::unique_lock lock(m_swapchainsMutex);

                auto it = m_swapchains.find(swapchain);
                if (it != m_swapchains.end()) {
                    // Defer release to ensure that xrEndFrame() can sample the image written by the application.
                    deferRelease = it->second.deferredRelease = true;
                }
            }

            XrResult result = XR_ERROR_RUNTIME_FAILURE;
            if (!deferRelease) {
                result = OpenXrApi::xrReleaseSwapchainImage(swapchain, releaseInfo);
            } else {
                TraceLoggingWrite(g_traceProvider, "xrReleaseSwapchainImage_Defer");
                result = XR_SUCCESS;
            }

            if (XR_SUCCEEDED(result)) {
                std::unique_lock lock(m_swapchainsMutex);

                auto it = m_swapchains.find(swapchain);
                if (it != m_swapchains.end()) {
                    Swapchain& entry = it->second;
                    entry.lastReleasedIndex = entry.acquiredIndex.front();
                    entry.acquiredIndex.pop_front();
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrWaitFrame
        XrResult xrWaitFrame(XrSession session,
                             const XrFrameWaitInfo* frameWaitInfo,
                             XrFrameState* frameState) override {
            TraceLoggingWrite(g_traceProvider, "xrWaitFrame", TLXArg(session, "Session"));

            XrResult result = XR_ERROR_RUNTIME_FAILURE;

            if (isSessionHandled(session)) {
                {
                    std::unique_lock lock(m_frameMutex);

                    // Roundup frame statistics.
                    if (IsTraceEnabled() && m_appFrameCpuTimer) {
                        m_appFrameCpuTimer->stop();

                        TraceLoggingWrite(g_traceProvider,
                                          "AppStatistics",
                                          TLArg(m_frameTimes.size(), "Fps"),
                                          TLArg(m_appFrameCpuTimer->query(), "AppCpuTime"),
                                          TLArg(m_lastAppRenderCpuTime, "RenderCpuTime"),
                                          TLArg(m_lastAppFrameGpuTime, "AppGpuTime"));
                    }

                    // DCSVR turbo (0053): the frame waited for here. Turbo starts with it when it could not at the end of
                    // the frame before (xrEndFrame).
                    const uint64_t frame = ++m_dcsvrAppFrame;
                    if (std::exchange(m_dcsvrTurboNext, false) && !m_asyncWaitPromise.valid()) {
                        dcsvrTurboWait(session, frame);
                    }

                    if (m_asyncWaitPromise.valid()) {
                        TraceLoggingWrite(g_traceProvider, "xrWaitFrame_AsyncWaitMode");

                        // In Turbo mode, we accept pipelining of exactly one frame.
                        if (frame > m_dcsvrRuntimeFrame) {
                            TraceLocalActivity(local);

                            // On second frame poll, we must wait. DCSVR turbo (0053): without the lock, or the frame before
                            // could not end.
                            TraceLoggingWriteStart(local, "xrWaitFrame_AsyncWaitNow");
                            const std::shared_future<void> asyncWait = m_asyncWaitPromise;
                            lock.unlock();
                            asyncWait.wait();
                            lock.lock();
                            TraceLoggingWriteStop(local, "xrWaitFrame_AsyncWaitNow");
                        }

                        // In Turbo mode, we don't actually wait, we make up a predicted time.
                        dcsvrPredict(frame, *frameState);

                        result = XR_SUCCESS;

                    } else {
                        m_dcsvrRuntimeFrame = frame;
                        m_dcsvrRealWaits++;
                        lock.unlock();
                        {
                            TraceLocalActivity(local);
                            TraceLoggingWriteStart(local, "xrWaitFrame_WaitFrame");
                            result = OpenXrApi::xrWaitFrame(session, frameWaitInfo, frameState);
                            TraceLoggingWriteStop(local, "xrWaitFrame_WaitFrame");
                        }
                        lock.lock();

                        if (XR_SUCCEEDED(result)) {
                            // We must always store those values to properly handle transitions into Turbo Mode.
                            dcsvrPredicted(frame, *frameState);
                        } else {
                            m_dcsvrRealWaits--;
                        }
                    }
                }
            } else {
                result = OpenXrApi::xrWaitFrame(session, frameWaitInfo, frameState);
            }

            if (XR_SUCCEEDED(result)) {
                // Per OpenXR spec, the predicted display must increase monotonically.
                frameState->predictedDisplayTime = std::max(frameState->predictedDisplayTime, m_waitedFrameTime + 1);

                TraceLoggingWrite(g_traceProvider,
                                  "xrWaitFrame",
                                  TLArg(!!frameState->shouldRender, "ShouldRender"),
                                  TLArg(frameState->predictedDisplayTime, "PredictedDisplayTime"),
                                  TLArg(frameState->predictedDisplayPeriod, "PredictedDisplayPeriod"));

                if (isSessionHandled(session)) {
                    // Record the predicted display time.
                    m_waitedFrameTime = frameState->predictedDisplayTime;

                    // Start app timers.
                    {
                        std::unique_lock lock(m_frameMutex);

                        if (IsTraceEnabled() && m_appFrameCpuTimer) {
                            m_appFrameCpuTimer->start();
                        }
                    }
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrBeginFrame
        XrResult xrBeginFrame(XrSession session, const XrFrameBeginInfo* frameBeginInfo) override {
            TraceLoggingWrite(g_traceProvider, "xrBeginFrame", TLXArg(session, "Session"));

            XrResult result = XR_ERROR_RUNTIME_FAILURE;
            if (isSessionHandled(session)) {
                std::unique_lock lock(m_frameMutex);

                // DCSVR turbo (0053): a frame whose xrWaitFrame reached the runtime gets its xrBeginFrame there as well.
                if (m_asyncWaitPromise.valid() && !m_dcsvrRealWaits) {
                    // In turbo mode, we do nothing here.
                    TraceLoggingWrite(g_traceProvider, "xrBeginFrame_AsyncWaitMode");
                    result = XR_SUCCESS;
                } else {
                    TraceLocalActivity(local);
                    TraceLoggingWriteStart(local, "xrBeginFrame_BeginFrame");
                    result = OpenXrApi::xrBeginFrame(session, frameBeginInfo);
                    TraceLoggingWriteStop(local, "xrBeginFrame_BeginFrame");
                    if (m_dcsvrRealWaits) {
                        m_dcsvrRealWaits--;
                        m_dcsvrBegun = XR_SUCCEEDED(result);
                    }
                }
            } else {
                result = OpenXrApi::xrBeginFrame(session, frameBeginInfo);
            }

            if (XR_SUCCEEDED(result)) {
                if (isSessionHandled(session)) {
                    if (m_useQuadViews && m_trackerType == Tracker::EyeGazeInteraction) {
                        // Give the app 100 frames to tell us what it intends to do regarding the action system.
                        if (m_framesElapsed > 100) {
                            // Some applications may not advance the instance event state machine (via
                            // xrPollEvent()), which causes actions to always return an inactive state. Force
                            // xrPollEvent() here if needed.
                            if (m_needPollEvent) {
                                TraceLocalActivity(local);
                                TraceLoggingWriteStart(local, "xrBeginFrame_PollEvent");
                                XrEventDataBuffer buf{XR_TYPE_EVENT_DATA_BUFFER};
                                OpenXrApi::xrPollEvent(GetXrInstance(), &buf);
                                TraceLoggingWriteStop(local, "xrBeginFrame_PollEvent");
                            }

                            if (m_needAttachActionSets) {
                                // This will clear the m_needAttachActionSets flag.
                                TraceLocalActivity(local);
                                TraceLoggingWriteStart(local, "xrBeginFrame_AttachSessionActionSets");
                                XrSessionActionSetsAttachInfo attachInfo{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
                                CHECK_XRCMD(xrAttachSessionActionSets(session, &attachInfo));
                                TraceLoggingWriteStop(local, "xrBeginFrame_AttachSessionActionSets");
                            }

                            // If an application does not use motion controllers, it is not calling xrSyncActions().
                            // Make a call here in order to synchronize our action set.
                            if (m_needSyncActions) {
                                XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
                                XrActiveActionSet actionSet{};
                                actionSet.actionSet = m_eyeTrackerActionSet;
                                syncInfo.activeActionSets = &actionSet;
                                syncInfo.countActiveActionSets = 1;
                                {
                                    TraceLocalActivity(local);
                                    TraceLoggingWriteStart(local, "xrBeginFrame_SyncActions");
                                    CHECK_XRCMD(OpenXrApi::xrSyncActions(session, &syncInfo));
                                    TraceLoggingWriteStop(local, "xrBeginFrame_SyncActions");
                                }
                            }
                        }
                    }

                    // Issue a warning if eye tracking was expected but does not seem functional.
                    if (m_trackerType != Tracker::None && !m_loggedEyeTrackingWarning &&
                        (std::chrono::steady_clock::now() - m_lastGoodEyeTrackingData).count() > 60'000'000'000) {
                        Log("No data received from the eye tracker in 60 seconds! Image quality may be "
                            "degraded.\n");
                        m_loggedEyeTrackingWarning = true;
                    }

                    // Start app timers.
                    {
                        std::unique_lock lock(m_frameMutex);

                        if (IsTraceEnabled() && m_appFrameCpuTimer) {
                            m_appRenderCpuTimer->start();
                            m_appFrameGpuTimer[m_appFrameGpuTimerIndex]->start();
                        }
                    }
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrEndFrame
        XrResult xrEndFrame(XrSession session, const XrFrameEndInfo* frameEndInfo) override {
            if (frameEndInfo->type != XR_TYPE_FRAME_END_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(g_traceProvider,
                              "xrEndFrame",
                              TLXArg(session, "Session"),
                              TLArg(frameEndInfo->displayTime, "DisplayTime"),
                              TLArg(xr::ToCString(frameEndInfo->environmentBlendMode), "EnvironmentBlendMode"));

            if (isSessionHandled(session)) {
                std::unique_lock lock(m_frameMutex);

                // Stop app timers.
                if (IsTraceEnabled() && m_appFrameCpuTimer) {
                    m_appRenderCpuTimer->stop();
                    m_lastAppRenderCpuTime = m_appRenderCpuTimer->query();

                    m_appFrameGpuTimer[m_appFrameGpuTimerIndex]->stop();
                    m_appFrameGpuTimerIndex = (m_appFrameGpuTimerIndex + 1) % std::size(m_appFrameGpuTimer);
                    // Latency is 3 frames.
                    m_lastAppFrameGpuTime = m_appFrameGpuTimer[m_appFrameGpuTimerIndex]->query();
                }

                const auto now = std::chrono::steady_clock::now();
                m_frameTimes.push_back(now);
                while ((now - m_frameTimes.front()).count() >= 1'000'000'000) {
                    m_frameTimes.pop_front();
                }

                handleDebugKeys();
                dcsvrLiveTick();
                m_dcsvrFadeTime = frameEndInfo->displayTime;  // 0036: the frame the focus fade-in's history is kept for
            }

            // We will allocate structures to pass to the real xrEndFrame().
            std::vector<XrCompositionLayerProjection> projectionAllocator;
            std::vector<std::array<XrCompositionLayerProjectionView, xr::StereoView::Count>> projectionViewAllocator;
            std::vector<const XrCompositionLayerBaseHeader*> layers;

            // Ensure pointers within the collections remain stable.
            // DCSVR two layers: two output layers per projection layer.
            projectionAllocator.reserve((size_t)frameEndInfo->layerCount * (m_dcsvrTwoLayers ? 2 : 1));
            projectionViewAllocator.reserve((size_t)frameEndInfo->layerCount * (m_dcsvrTwoLayers ? 2 : 1));

            XrFrameEndInfo chainFrameEndInfo = *frameEndInfo;

            XrResult result = XR_ERROR_RUNTIME_FAILURE;
            if (isSessionHandled(session)) {
                if (m_useQuadViews) {
                    // Save the application context state.
                    ComPtr<ID3DDeviceContextState> applicationContextState;
                    {
                        TraceLocalActivity(local);
                        TraceLoggingWriteStart(local, "xrEndFrame_SwapDeviceContextState");
                        m_renderContext->SwapDeviceContextState(m_layerContextState.Get(),
                                                                applicationContextState.ReleaseAndGetAddressOf());
                        m_renderContext->ClearState();
                        TraceLoggingWriteStop(local, "xrEndFrame_SwapDeviceContextState");
                    }

                    // Restore the application context state upon leaving this scope.
                    auto scopeGuard = MakeScopeGuard([&] {
                        TraceLocalActivity(local);
                        TraceLoggingWriteStart(local, "xrEndFrame_SwapDeviceContextState");
                        m_renderContext->SwapDeviceContextState(applicationContextState.Get(), nullptr);
                        TraceLoggingWriteStop(local, "xrEndFrame_SwapDeviceContextState");
                    });

                    std::set<XrSwapchain> swapchainsToRelease;

                    // DCSVR eye views (0055): the eyes' views of this frame, for everything that draws or shows them.
                    m_dcsvrFrameViews = m_dcsvrEyeViews.At(frameEndInfo->displayTime);

                    for (uint32_t i = 0; i < frameEndInfo->layerCount; i++) {
                        if (!frameEndInfo->layers[i]) {
                            return XR_ERROR_LAYER_INVALID;
                        }

                        if (frameEndInfo->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                            const XrCompositionLayerProjection* proj =
                                reinterpret_cast<const XrCompositionLayerProjection*>(frameEndInfo->layers[i]);

                            TraceLoggingWrite(g_traceProvider,
                                              "xrEndFrame_Layer",
                                              TLArg(xr::ToCString(proj->type), "Type"),
                                              TLArg(proj->layerFlags, "Flags"),
                                              TLXArg(proj->space, "Space"));

                            if (proj->viewCount != xr::QuadView::Count) {
                                return XR_ERROR_VALIDATION_FAILURE;
                            }

                            projectionViewAllocator.push_back(
                                {proj->views[xr::StereoView::Left], proj->views[xr::StereoView::Right]});
                            dcsvrFocusDrawn(proj, frameEndInfo->displayTime);

                            // DCSVR periphery stability: one decision per frame for both eyes (a reset in one eye
                            // resets both), from the poses DCS rendered with and the gaze of this display time.
                            if (m_dcsvrTemporal.enabled) {
                                dcsvr::TemporalEye eyes[xr::StereoView::Count];
                                for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                                    const XrQuaternionf& pose = proj->views[eye].pose.orientation;
                                    const dcsvr::FocusTurn& inView = m_dcsvrFrameViews.turn[eye];
                                    const XrFovf fov = dcsvrFrameFov(eye);
                                    eyes[eye].pose = {pose.x, pose.y, pose.z, pose.w};
                                    eyes[eye].eyeInView = {inView.x, inView.y, inView.z, inView.w};
                                    eyes[eye].fov = {std::tan(fov.angleLeft), std::tan(fov.angleRight), std::tan(fov.angleUp), std::tan(fov.angleDown)};
                                    eyes[eye].width = (uint32_t)proj->views[eye].subImage.imageRect.extent.width;
                                    eyes[eye].height = (uint32_t)proj->views[eye].subImage.imageRect.extent.height;
                                }
                                // As the periphery contrast pass: only for an opaque layer, not with the focus debug view.
                                m_dcsvrTemporalActive = !m_debugFocusView && !(proj->layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT);
                                m_dcsvrTemporalControl.BeginFrame(frameEndInfo->displayTime, eyes, (uint64_t)proj->space,
                                                                  m_dcsvrGazeHistory.At(frameEndInfo->displayTime), m_dcsvrTemporalActive, m_dcsvrTemporal);
                                if (!m_dcsvrTemporalLogged) {
                                    Log(fmt::format("DCSVR periphery stability: on, {:.0f} ms, ramp {:.0f} deg, clip {:.2f}{}{}\n", m_dcsvrTemporal.tauMs,
                                                    m_dcsvrTemporal.rampDeg, m_dcsvrTemporal.clip, m_dcsvrTemporal.debug ? ", debug view" : "",
                                                    m_dcsvrTemporal.saccadeReset ? "" : ", kept through saccades"));
                                    m_dcsvrTemporalLogged = true;
                                }
                                const auto statsNow = std::chrono::steady_clock::now();
                                if (m_dcsvrTemporalStatsAt.time_since_epoch().count() == 0) m_dcsvrTemporalStatsAt = statsNow;
                                const auto& stats = m_dcsvrTemporalControl.Stats();
                                if (statsNow - m_dcsvrTemporalStatsAt >= std::chrono::seconds(30) && stats.frames > 0) {
                                    Log(fmt::format("DCSVR periphery stability: {} frames, {} filtered at {:.1f} FPS, {} resets (saccade {}, gap {}, turn {}, size {}, other {}), fades out {:.0f}-{:.0f} deg; saccade frames kept {}\n",
                                                    stats.frames, stats.filtered, stats.dtSum > 0.0 ? stats.filtered / stats.dtSum : 0.0, stats.resets,
                                                    stats.saccade, stats.gap, stats.turn, stats.size, stats.other, stats.falloff.startDeg, stats.falloff.endDeg,
                                                    stats.saccadeKept));
                                    m_dcsvrTemporalControl.ResetStats();
                                    m_dcsvrTemporalStatsAt = statsNow;
                                }
                            }

                            // DCSVR Far depth: the engine's depth for both eyes or neither, the gain, both eyes' fields.
                            dcsvrFarDepthFrame(proj, frameEndInfo->displayTime);
                            // DCSVR three views: this frame's periphery depth pushes, or DCS's own right periphery.
                            m_dcsvrThreeViews.BeginFrame(dcsvr::SharedDepthImport());
                            m_dcsvrThreeViewsLeft.Reset();

                            // DCSVR two layers: both eyes' output swapchains before either eye is drawn, so a runtime
                            // that refuses one leaves the whole frame on the composed path. So does paused frame generation.
                            bool dcsvrPeripheryPass = false;
                            const bool dcsvrTwoLayers = m_dcsvrTwoLayers &&
                                                        !(dcsvr::FrameGenerationPaused() && dcsvrComposedReady(session, proj)) &&
                                                        dcsvrTwoLayerPrepare(session, proj, dcsvrPeripheryPass);
                            m_dcsvrTwoLayerFrame = dcsvrTwoLayers;
                            m_dcsvrRimShown = dcsvrRimWanted(*proj);
                            std::array<XrCompositionLayerProjectionView, xr::StereoView::Count> dcsvrFocusViews{};

                            for (uint32_t viewIndex = 0; viewIndex < xr::StereoView::Count; viewIndex++) {
                                for (uint32_t i = viewIndex; i < xr::QuadView::Count; i += xr::StereoView::Count) {
                                    TraceLoggingWrite(
                                        g_traceProvider,
                                        "xrEndFrame_View",
                                        TLArg("Color", "Type"),
                                        TLArg(i, "ViewIndex"),
                                        TLXArg(proj->views[i].subImage.swapchain, "Swapchain"),
                                        TLArg(proj->views[i].subImage.imageArrayIndex, "ImageArrayIndex"),
                                        TLArg(xr::ToString(proj->views[i].subImage.imageRect).c_str(), "ImageRect"),
                                        TLArg(xr::ToString(proj->views[i].pose).c_str(), "Pose"),
                                        TLArg(xr::ToString(proj->views[i].fov).c_str(), "Fov"));
                                }

                                const uint32_t focusViewIndex = viewIndex + xr::StereoView::Count;

                                std::unique_lock lock(m_swapchainsMutex);

                                const auto it = m_swapchains.find(proj->views[viewIndex].subImage.swapchain);
                                const auto it2 = m_swapchains.find(proj->views[focusViewIndex].subImage.swapchain);
                                if (it == m_swapchains.end() || it2 == m_swapchains.end()) {
                                    return XR_ERROR_HANDLE_INVALID;
                                }

                                Swapchain& swapchainForStereoView = it->second;
                                Swapchain& swapchainForFocusView = it2->second;

                                if (swapchainForStereoView.deferredRelease) {
                                    swapchainsToRelease.insert(proj->views[viewIndex].subImage.swapchain);
                                    swapchainForStereoView.deferredRelease = false;
                                }
                                if (swapchainForFocusView.deferredRelease) {
                                    swapchainsToRelease.insert(proj->views[focusViewIndex].subImage.swapchain);
                                    swapchainForFocusView.deferredRelease = false;
                                }

                                // Allocate a destination swapchain.
                                if (!dcsvrTwoLayers && swapchainForStereoView.fullFovSwapchain[viewIndex] == XR_NULL_HANDLE) {
                                    CHECK_XRCMD(dcsvrComposedCreate(session, swapchainForStereoView, viewIndex));
                                }

                                XrCompositionLayerProjectionView focusView = proj->views[focusViewIndex];
                                focusView.fov = m_dcsvrFocusFov[viewIndex];

                                // DCSVR two layers: the outputs of this eye, its own or (dcsvr_two_layers=2) the
                                // arrays on the left eye's entries.
                                m_dcsvrEyeOut[0] = m_dcsvrEyeOut[1] = nullptr;
                                if (dcsvrTwoLayers) {
                                    const uint32_t dcsvrOwner = m_dcsvrTwoLayers == 2 ? 0 : viewIndex;
                                    const auto own = m_swapchains.find(proj->views[dcsvrOwner].subImage.swapchain);
                                    const auto own2 =
                                        m_swapchains.find(proj->views[xr::StereoView::Count + dcsvrOwner].subImage.swapchain);
                                    if (own == m_swapchains.end() || own2 == m_swapchains.end()) {
                                        return XR_ERROR_HANDLE_INVALID;
                                    }
                                    m_dcsvrEyeOut[0] = &own->second.dcsvrPeripheryOut[dcsvrOwner];
                                    m_dcsvrEyeOut[1] = &own2->second.dcsvrFocusOut[dcsvrOwner];
                                }

                                // Composite the focus view and the stereo view together into a single stereo view.
                                compositeViewContent(viewIndex,
                                                     proj->views[viewIndex],
                                                     swapchainForStereoView,
                                                     focusView,
                                                     swapchainForFocusView,
                                                     proj->layerFlags);

                                // Patch the view to reference the new swapchain at full FOV.
                                XrCompositionLayerProjectionView& patchedView =
                                    projectionViewAllocator.back()[viewIndex];
                                patchedView.fov = dcsvrFrameFov(viewIndex);
                                if (dcsvrTwoLayers) {
                                    // DCSVR two layers: the periphery at its own size, from our pass or, with no
                                    // periphery pass (now or earlier in the session), the application's own image as
                                    // it submitted it.
                                    // dcsvr_two_layers=2: both eyes' views name one swapchain, the eye is the slice.
                                    if (dcsvrPeripheryPass) {
                                        patchedView.subImage.swapchain = m_dcsvrEyeOut[0]->handle;
                                        patchedView.subImage.imageArrayIndex = m_dcsvrEyeOut[0]->arraySize > 1 ? viewIndex : 0;
                                        patchedView.subImage.imageRect.offset = {0, 0};
                                        patchedView.subImage.imageRect.extent = m_dcsvrEyeOut[0]->extent;
                                    }
                                    // The focus: the periphery's pose, the focus FOV (dcsvrFocusDrawn), the whole
                                    // image. No depth chain.
                                    XrCompositionLayerProjectionView& dcsvrFocusOutView = dcsvrFocusViews[viewIndex];
                                    dcsvrFocusOutView = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
                                    dcsvrFocusOutView.pose = proj->views[viewIndex].pose;
                                    dcsvrFocusOutView.fov = focusView.fov;
                                    dcsvrFocusOutView.subImage.swapchain = m_dcsvrEyeOut[1]->handle;
                                    dcsvrFocusOutView.subImage.imageArrayIndex = m_dcsvrEyeOut[1]->arraySize > 1 ? viewIndex : 0;
                                    dcsvrFocusOutView.subImage.imageRect.offset = {0, 0};
                                    dcsvrFocusOutView.subImage.imageRect.extent = m_dcsvrEyeOut[1]->extent;
                                } else {
                                patchedView.subImage.swapchain = swapchainForStereoView.fullFovSwapchain[viewIndex];
                                patchedView.subImage.imageArrayIndex = 0;
                                dcsvrSubmitRim(swapchainForStereoView.dcsvrRim[viewIndex], patchedView);
                                }

                                if (m_requestedDepthSubmission && m_needDeferredSwapchainReleaseQuirk) {
                                    const XrBaseInStructure* entry =
                                        reinterpret_cast<const XrBaseInStructure*>(proj->views[viewIndex].next);
                                    while (entry) {
                                        if (entry->type == XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR) {
                                            const XrCompositionLayerDepthInfoKHR* depth =
                                                reinterpret_cast<const XrCompositionLayerDepthInfoKHR*>(entry);

                                            TraceLoggingWrite(
                                                g_traceProvider,
                                                "xrEndFrame_View",
                                                TLArg("Depth", "Type"),
                                                TLArg(viewIndex, "ViewIndex"),
                                                TLXArg(depth->subImage.swapchain, "Swapchain"),
                                                TLArg(depth->subImage.imageArrayIndex, "ImageArrayIndex"),
                                                TLArg(xr::ToString(depth->subImage.imageRect).c_str(), "ImageRect"),
                                                TLArg(depth->nearZ, "Near"),
                                                TLArg(depth->farZ, "Far"),
                                                TLArg(depth->minDepth, "MinDepth"),
                                                TLArg(depth->maxDepth, "MaxDepth"));

                                            const auto it = m_swapchains.find(depth->subImage.swapchain);
                                            if (it == m_swapchains.end()) {
                                                return XR_ERROR_HANDLE_INVALID;
                                            }

                                            Swapchain& swapchainForDepthInfo = it->second;

                                            if (swapchainForDepthInfo.deferredRelease) {
                                                swapchainsToRelease.insert(depth->subImage.swapchain);
                                                swapchainForDepthInfo.deferredRelease = false;
                                            }
                                        }
                                        entry = entry->next;
                                    }
                                }
                            }

                            // Note: if a depth buffer was attached, we will use it as-is (per copy of the proj
                            // struct below, and therefore its entire chain of next structs). This is good: we will
                            // submit a depth that matches the composited view, but that is lower resolution.

                            projectionAllocator.push_back(*proj);
                            // Our shader always premultiplies the alpha channel.
                            projectionAllocator.back().layerFlags &= ~XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
                            projectionAllocator.back().views = projectionViewAllocator.back().data();
                            projectionAllocator.back().viewCount = xr::StereoView::Count;
                            if (dcsvrTwoLayers) {
                                // DCSVR two layers: the periphery is opaque (the composition wrote alpha 1 too).
                                projectionAllocator.back().layerFlags &= ~XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                            }
                            layers.push_back(
                                reinterpret_cast<XrCompositionLayerBaseHeader*>(&projectionAllocator.back()));
                            if (dcsvrTwoLayers) {
                                // The focus directly after its periphery and before the application's other layers:
                                // blended by its alpha, colour not premultiplied (dcsvr_two_layers_alpha 0) or
                                // premultiplied (1, 2: the OpenXR default, no UNPREMULTIPLIED bit).
                                projectionViewAllocator.push_back(dcsvrFocusViews);
                                projectionAllocator.push_back(*proj);
                                projectionAllocator.back().layerFlags |= XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                                if (m_dcsvrTwoLayersAlpha == 0) {
                                    projectionAllocator.back().layerFlags |= XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
                                } else {
                                    projectionAllocator.back().layerFlags &= ~XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
                                }
                                if (m_dcsvrTwoLayersAlpha == 3) {
                                    // DCSVR opaque focus (0025, 0031): blended like 0 (SOURCE_ALPHA | UNPREMULTIPLIED); the
                                    // focus pass wrote the composed image with an alpha that falls slowly to 0 over the
                                    // composition's band (at least its band at edge blend 0.2), each texel's colour chosen
                                    // for its alpha. The Pimax runtime samples each colour channel at its own place but
                                    // blends with green's alpha, so a steep alpha (no blending, or 0025's thin rim) drew a
                                    // red/blue line along the layer's edges (dcsvr_twolayer_ps.hlsl).
                                    projectionAllocator.back().layerFlags |= XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
                                    // 0034: dcsvr_two_layers_opaque_ramp 0, no blending at all (0024's submission: the
                                    // focus pass wrote alpha 1 over the whole rectangle), live like the ramp's width.
                                    if (m_dcsvrOpaqueRamp <= 0.f) {
                                        projectionAllocator.back().layerFlags &= ~(XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
                                                                                   XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT);
                                    }
                                }
                                projectionAllocator.back().views = projectionViewAllocator.back().data();
                                projectionAllocator.back().viewCount = xr::StereoView::Count;
                                layers.push_back(
                                    reinterpret_cast<XrCompositionLayerBaseHeader*>(&projectionAllocator.back()));
                            }

                        } else {
                            if (m_needDeferredSwapchainReleaseQuirk) {
                                if (frameEndInfo->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
                                    const XrCompositionLayerQuad* quad =
                                        reinterpret_cast<const XrCompositionLayerQuad*>(frameEndInfo->layers[i]);

                                    std::unique_lock lock(m_swapchainsMutex);

                                    const auto it = m_swapchains.find(quad->subImage.swapchain);
                                    if (it != m_swapchains.end() && it->second.deferredRelease) {
                                        swapchainsToRelease.insert(quad->subImage.swapchain);
                                        it->second.deferredRelease = false;
                                    }
                                }
                                // TODO: We need to handle all other types of composition layers in order to mark
                                // the swapchains for deferred release. Luckily we only need this quirk on Varjo and
                                // the runtime does not support any other type of composition layers.
                            }

                            TraceLoggingWrite(g_traceProvider,
                                              "xrEndFrame_Layer",
                                              TLArg(xr::ToCString(frameEndInfo->layers[i]->type), "Type"));
                            layers.push_back(frameEndInfo->layers[i]);
                        }
                    }

                    chainFrameEndInfo.layers = layers.data();
                    chainFrameEndInfo.layerCount = (uint32_t)layers.size();

                    // Perform deferred swapchains release now.
                    for (auto swapchain : swapchainsToRelease) {
                        TraceLoggingWrite(
                            g_traceProvider, "xrEndFrame_DeferredSwapchainRelease", TLXArg(swapchain, "Swapchain"));

                        CHECK_XRCMD(OpenXrApi::xrReleaseSwapchainImage(swapchain, nullptr));
                    }
                }

                {
                    std::unique_lock lock(m_frameMutex);

                    result = XR_SUCCESS;
                    // DCSVR turbo (0053): not for a frame that has begun; the wait is then for the next one.
                    if (!std::exchange(m_dcsvrBegun, false) && m_asyncWaitPromise.valid()) {
                        {
                            TraceLocalActivity(local);

                            // This is the latest point we must have fully waited a frame before proceeding.
                            //
                            // Note: we should not wait infinitely here. The frame before has begun, so only a runtime
                            // that stalls takes longer; the wait is then kept, and none started further down.
                            TraceLoggingWriteStart(local, "xrEndFrame_AsyncWaitNow");
                            const auto ready = m_asyncWaitPromise.wait_for(1s) == std::future_status::ready;
                            TraceLoggingWriteStop(local, "xrEndFrame_AsyncWaitNow", TLArg(ready, "Ready"));
                            if (ready) {
                                m_asyncWaitPromise = {};
                            }
                        }

                        // The time made up for this frame can be older than the runtime's own of the frame before, when the
                        // application waited ahead of a frame that then took several refreshes. SteamVR loses such a frame.
                        chainFrameEndInfo.displayTime = std::max(chainFrameEndInfo.displayTime, m_dcsvrTimeBefore);

                        {
                            TraceLocalActivity(local);
                            TraceLoggingWriteStart(local, "xrEndFrame_BeginFrame");
                            result = OpenXrApi::xrBeginFrame(session, nullptr);
                            // Passthrough errors (eg: XR_ERROR_SESSION_NOT_RUNNING) in case the session state
                            // machine advanced.
                            if (XR_FAILED(result)) {
                                ErrorLog(fmt::format("xrEndFrame: deferred xrBeginFrame failed with {}\n",
                                                     xr::ToCString(result)));
                            }
                            TraceLoggingWriteStop(
                                local, "xrEndFrame_BeginFrame", TLArg(xr::ToCString(result), "Result"));
                        }
                    }

                    if (XR_SUCCEEDED(result)) {
                        TraceLocalActivity(local);
                        TraceLoggingWriteStart(local, "xrEndFrame_EndFrame");
                        dcsvrLogSubmission(chainFrameEndInfo);
                        result = OpenXrApi::xrEndFrame(session, &chainFrameEndInfo);
                        TraceLoggingWriteStop(local, "xrEndFrame_EndFrame");
                    }

                    if (XR_SUCCEEDED(result)) {
                        if (m_useTurboMode && !m_asyncWaitPromise.valid()) {
                            // In Turbo mode, we kick off a wait thread immediately. DCSVR turbo (0053): unless the
                            // application waits for the next frame in the runtime already (on another thread), then at its
                            // wait for the one after it. The runtime never sees two xrWaitFrame at once.
                            if (m_dcsvrRealWaits) {
                                m_dcsvrTurboNext = true;
                            } else {
                                dcsvrTurboWait(session, m_dcsvrRuntimeFrame + 1);
                            }
                        }
                    }
                }

                m_framesElapsed++;
            } else {
                result = OpenXrApi::xrEndFrame(session, frameEndInfo);
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrCreateReferenceSpace
        XrResult xrCreateReferenceSpace(XrSession session,
                                        const XrReferenceSpaceCreateInfo* createInfo,
                                        XrSpace* space) override {
            if (createInfo->type != XR_TYPE_REFERENCE_SPACE_CREATE_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(g_traceProvider,
                              "xrCreateReferenceSpace",
                              TLXArg(session, "Session"),
                              TLArg(xr::ToCString(createInfo->referenceSpaceType), "ReferenceSpaceType"),
                              TLArg(xr::ToString(createInfo->poseInReferenceSpace).c_str(), "PoseInReferenceSpace"));

            XrReferenceSpaceCreateInfo chainCreateInfo = *createInfo;

            const bool isVarjoCombinedEyeSpace =
                isSessionHandled(session) && m_requestedFoveatedRendering &&
                createInfo->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_COMBINED_EYE_VARJO;
            if (isVarjoCombinedEyeSpace) {
                // Create a dummy space, we will keep track of those handles below.
                chainCreateInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
            }

            const XrResult result = OpenXrApi::xrCreateReferenceSpace(session, &chainCreateInfo, space);

            if (XR_SUCCEEDED(result)) {
                TraceLoggingWrite(g_traceProvider, "xrCreateReferenceSpace", TLXArg(*space, "Space"));

                if (isVarjoCombinedEyeSpace) {
                    std::unique_lock lock(m_spacesMutex);

                    m_gazeSpaces.insert(*space);
                }
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrDestroySpace
        XrResult xrDestroySpace(XrSpace space) override {
            TraceLoggingWrite(g_traceProvider, "xrDestroySpace", TLXArg(space, "Space"));

            const XrResult result = OpenXrApi::xrDestroySpace(space);

            if (XR_SUCCEEDED(result)) {
                std::unique_lock lock(m_spacesMutex);

                m_gazeSpaces.erase(space);
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrLocateSpace
        XrResult xrLocateSpace(XrSpace space, XrSpace baseSpace, XrTime time, XrSpaceLocation* location) override {
            TraceLoggingWrite(g_traceProvider,
                              "xrLocateSpace",
                              TLXArg(space, "Space"),
                              TLXArg(baseSpace, "BaseSpace"),
                              TLArg(time, "Time"));

            std::unique_lock lock(m_spacesMutex);

            XrResult result = XR_ERROR_RUNTIME_FAILURE;
            if (m_gazeSpaces.count(space)) {
                if (location->type != XR_TYPE_SPACE_LOCATION) {
                    return XR_ERROR_VALIDATION_FAILURE;
                }

                if (time <= 0) {
                    return XR_ERROR_TIME_INVALID;
                }

                XrVector3f dummyVector{};
                if (getEyeGaze(time, true, dummyVector)) {
                    location->locationFlags = XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
                } else {
                    location->locationFlags = 0;
                }
                location->pose = Pose::Identity();

                result = XR_SUCCESS;
            } else {
                result = OpenXrApi::xrLocateSpace(space, baseSpace, time, location);
            }

            if (XR_SUCCEEDED(result)) {
                TraceLoggingWrite(g_traceProvider,
                                  "xrLocateSpace",
                                  TLArg(location->locationFlags, "LocationFlags"),
                                  TLArg(xr::ToString(location->pose).c_str(), "Pose"));
            }

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrSyncActions
        XrResult xrSyncActions(XrSession session, const XrActionsSyncInfo* syncInfo) override {
            if (syncInfo->type != XR_TYPE_ACTIONS_SYNC_INFO) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(g_traceProvider, "xrSyncActions", TLXArg(session, "Session"));
            for (uint32_t i = 0; i < syncInfo->countActiveActionSets; i++) {
                TraceLoggingWrite(
                    g_traceProvider,
                    "xrSyncActions",
                    TLXArg(syncInfo->activeActionSets[i].actionSet, "ActionSet"),
                    TLArg(getXrPath(syncInfo->activeActionSets[i].subactionPath).c_str(), "SubactionPath"));
            }

            std::vector<XrActiveActionSet> activeActionSets;
            XrActionsSyncInfo chainSyncInfo = *syncInfo;
            // Inject our own actionset if needed.
            if (m_useQuadViews && m_trackerType == Tracker::EyeGazeInteraction) {
                activeActionSets.assign(chainSyncInfo.activeActionSets,
                                        chainSyncInfo.activeActionSets + chainSyncInfo.countActiveActionSets);
                activeActionSets.push_back({m_eyeTrackerActionSet, XR_NULL_PATH});
                TraceLoggingWrite(
                    g_traceProvider, "xrSyncActions", TLXArg(m_eyeTrackerActionSet, "EyeTrackerActionSet"));

                chainSyncInfo.activeActionSets = activeActionSets.data();
                chainSyncInfo.countActiveActionSets = (uint32_t)activeActionSets.size();
            }

            const XrResult result = OpenXrApi::xrSyncActions(session, &chainSyncInfo);

            m_needSyncActions = false;

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrPollEvent
        XrResult xrPollEvent(XrInstance instance, XrEventDataBuffer* eventData) override {
            TraceLoggingWrite(g_traceProvider, "xrPollEvent", TLXArg(instance, "Instance"));

            const XrResult result = OpenXrApi::xrPollEvent(instance, eventData);

            if (result == XR_SUCCESS) {
                TraceLoggingWrite(g_traceProvider, "xrPollEvent", TLArg(xr::ToCString(eventData->type), "EventType"));

                // Translate visibility mask events.
                if (eventData->type == XR_TYPE_EVENT_DATA_VISIBILITY_MASK_CHANGED_KHR) {
                    XrEventDataVisibilityMaskChangedKHR* event =
                        reinterpret_cast<XrEventDataVisibilityMaskChangedKHR*>(eventData);
                    // We will implement quad views on top of stereo. If the stereo mask changes, then it means the
                    // quad views mask for the peripheral views changes.
                    if (event->viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) {
                        event->viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO;
                    }
                }
            }

            m_needPollEvent = false;

            return result;
        }

        // https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html#xrGetVisibilityMaskKHR
        XrResult xrGetVisibilityMaskKHR(XrSession session,
                                        XrViewConfigurationType viewConfigurationType,
                                        uint32_t viewIndex,
                                        XrVisibilityMaskTypeKHR visibilityMaskType,
                                        XrVisibilityMaskKHR* visibilityMask) override {
            if (visibilityMask->type != XR_TYPE_VISIBILITY_MASK_KHR) {
                return XR_ERROR_VALIDATION_FAILURE;
            }

            TraceLoggingWrite(g_traceProvider,
                              "xrGetVisibilityMaskKHR",
                              TLXArg(session, "Session"),
                              TLArg(xr::ToCString(viewConfigurationType), "ViewConfigurationType"),
                              TLArg(viewIndex, "ViewIndex"),
                              TLArg(xr::ToCString(visibilityMaskType), "VisibilityMaskType"),
                              TLArg(visibilityMask->vertexCapacityInput, "VertexCapacityInput"),
                              TLArg(visibilityMask->indexCapacityInput, "IndexCapacityInput"));

            XrResult result = XR_ERROR_RUNTIME_FAILURE;
            if (isSessionHandled(session)) {
                if (viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO &&
                    viewIndex >= xr::StereoView::Count) {
                    if (m_useQuadViews) {
                        // No mask on the focus view.
                        if (viewIndex == xr::QuadView::FocusLeft || viewIndex == xr::QuadView::FocusRight) {
                            visibilityMask->vertexCountOutput = 0;
                            visibilityMask->indexCountOutput = 0;

                            result = XR_SUCCESS;
                        } else {
                            result = XR_ERROR_VALIDATION_FAILURE;
                        }
                    } else {
                        result = XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
                    }
                } else {
                    // We will implement quad views on top of stereo. Use the regular mask for the peripheral view.
                    if (viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO) {
                        if (m_useQuadViews) {
                            result = OpenXrApi::xrGetVisibilityMaskKHR(session,
                                                                       XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                                       viewIndex,
                                                                       visibilityMaskType,
                                                                       visibilityMask);
                        } else {
                            result = XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
                        }
                    } else {
                        result = OpenXrApi::xrGetVisibilityMaskKHR(
                            session, viewConfigurationType, viewIndex, visibilityMaskType, visibilityMask);
                    }
                    if (XR_SUCCEEDED(result) && visibilityMaskType == XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR) {
                        m_dcsvrHiddenEdges = visibilityMask->vertexCountOutput > 0;
                    }
                }
            } else {
                result = OpenXrApi::xrGetVisibilityMaskKHR(
                    session, viewConfigurationType, viewIndex, visibilityMaskType, visibilityMask);
            }

            return result;
        }

      private:
        // DCSVR two layers: one output swapchain (hung on the application swapchain it is made from): one eye's, or
        // with dcsvr_two_layers=2 both eyes' as an array of two (slice 0 left, slice 1 right) on the left eye's entry.
        struct DcsvrOutSwapchain {
            XrSwapchain handle{XR_NULL_HANDLE};
            XrExtent2Di extent{};
            int64_t format{0};
            uint32_t arraySize{1};
            // An array: acquired by the first pass of a frame, released after the pass of its last slice.
            bool acquired{false};
            uint32_t acquiredIndex{0};
            std::vector<ID3D11Texture2D*> images;
            std::map<std::pair<ID3D11Texture2D*, uint32_t>, ComPtr<ID3D11RenderTargetView>> rtv;
        };

        // DCSVR a sharpened picture (a focus view or a periphery) and its views.
        struct DcsvrSharpened {
            ComPtr<ID3D11Texture2D> image;
            ComPtr<ID3D11UnorderedAccessView> uav;
            ComPtr<ID3D11ShaderResourceView> srv;
        };

        struct Swapchain {
            std::deque<uint32_t> acquiredIndex;
            uint32_t lastReleasedIndex{0};
            bool deferredRelease{false};

            XrSwapchainCreateInfo createInfo{};
            XrSwapchain fullFovSwapchain[xr::StereoView::Count]{XR_NULL_HANDLE, XR_NULL_HANDLE};
            dcsvr::rim::Pixels dcsvrRim[xr::StereoView::Count];  // the soft edge's columns these images have beside the picture
            ComPtr<ID3D11Texture2D> flatImage[xr::QuadView::Count];
            // DCSVR cached views of this swapchain's images, and the sharpened textures with theirs.
            std::map<ID3D11Texture2D*, ComPtr<ID3D11ShaderResourceView>> dcsvrSourceSrv;
            std::map<ID3D11Texture2D*, ComPtr<ID3D11RenderTargetView>> dcsvrRtv;
            DcsvrSharpened dcsvrSharpened[xr::StereoView::Count];
            // DCSVR periphery contrast: the sharpened periphery of each eye.
            DcsvrSharpened dcsvrPeriphery[xr::StereoView::Count];

            std::vector<ID3D11Texture2D*> images;
            std::vector<ID3D11Texture2D*> fullFovSwapchainImages[xr::StereoView::Count];
            // DCSVR two layers: the periphery's output (on the periphery swapchain's entry, only with a periphery pass)
            // and the focus's (on the focus swapchain's entry), per eye. dcsvr_two_layers=2: only [0] of the left
            // eye's entries, an array of two.
            DcsvrOutSwapchain dcsvrPeripheryOut[xr::StereoView::Count];
            DcsvrOutSwapchain dcsvrFocusOut[xr::StereoView::Count];
        };

        // DCSVR eye tracker (0042): what a failed eye-tracker start made, destroyed (the session goes on without it).
        void dcsvrReleaseEyeTracker() {
            if (m_eyeSpace != XR_NULL_HANDLE) {
                OpenXrApi::xrDestroySpace(m_eyeSpace);
                m_eyeSpace = XR_NULL_HANDLE;
            }
            if (m_viewSpace != XR_NULL_HANDLE) {
                OpenXrApi::xrDestroySpace(m_viewSpace);
                m_viewSpace = XR_NULL_HANDLE;
            }
            if (m_eyeTrackerFB != XR_NULL_HANDLE) {
                PFN_xrDestroyEyeTrackerFB destroyEyeTracker = nullptr;
                if (XR_SUCCEEDED(m_xrGetInstanceProcAddr(GetXrInstance(),
                                                         "xrDestroyEyeTrackerFB",
                                                         reinterpret_cast<PFN_xrVoidFunction*>(&destroyEyeTracker))) &&
                    destroyEyeTracker) {
                    destroyEyeTracker(m_eyeTrackerFB);
                }
                m_eyeTrackerFB = XR_NULL_HANDLE;  // otherwise the runtime destroys it with the session
            }
        }

        void initializeEyeTrackingFB(XrSession session) {
            XrEyeTrackerCreateInfoFB createInfo{XR_TYPE_EYE_TRACKER_CREATE_INFO_FB};
            CHECK_XRCMD(OpenXrApi::xrCreateEyeTrackerFB(session, &createInfo, &m_eyeTrackerFB));
            TraceLoggingWrite(g_traceProvider, "EyeTrackerFB", TLXArg(m_eyeTrackerFB, "Handle"));
        }

        void initializeEyeGazeInteraction(XrSession session) {
            if (m_eyeTrackerActionSet == XR_NULL_HANDLE) {
                XrActionSetCreateInfo actionSetCreateInfo{XR_TYPE_ACTION_SET_CREATE_INFO, nullptr};
                strcpy_s(actionSetCreateInfo.actionSetName, "quad_views_foveated_eye_tracker");
                strcpy_s(actionSetCreateInfo.localizedActionSetName, "Eye Tracker");
                actionSetCreateInfo.priority = 0;
                CHECK_XRCMD(
                    OpenXrApi::xrCreateActionSet(GetXrInstance(), &actionSetCreateInfo, &m_eyeTrackerActionSet));

                XrActionCreateInfo actionCreateInfo{XR_TYPE_ACTION_CREATE_INFO, nullptr};
                strcpy_s(actionCreateInfo.actionName, "quad_views_foveated_eye_tracker");
                strcpy_s(actionCreateInfo.localizedActionName, "Eye Tracker");
                actionCreateInfo.actionType = XR_ACTION_TYPE_POSE_INPUT;
                actionCreateInfo.countSubactionPaths = 0;
                CHECK_XRCMD(OpenXrApi::xrCreateAction(m_eyeTrackerActionSet, &actionCreateInfo, &m_eyeGazeAction));
            }

            XrActionSpaceCreateInfo actionSpaceCreateInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO, nullptr};
            actionSpaceCreateInfo.action = m_eyeGazeAction;
            actionSpaceCreateInfo.subactionPath = XR_NULL_PATH;
            actionSpaceCreateInfo.poseInActionSpace = Pose::Identity();
            CHECK_XRCMD(OpenXrApi::xrCreateActionSpace(session, &actionSpaceCreateInfo, &m_eyeSpace));

            TraceLoggingWrite(g_traceProvider,
                              "EyeGazeInteraction",
                              TLXArg(m_eyeTrackerActionSet, "ActionSet"),
                              TLXArg(m_eyeGazeAction, "Action"),
                              TLXArg(m_eyeSpace, "ActionSpace"));
        }

        bool getSimulatedTracking(XrTime time, bool getStateOnly, XrVector3f& unitVector) {
            // Use the mouse to simulate eye tracking.
            if (!getStateOnly) {
                RECT rect;
                rect.left = 1;
                rect.right = 999;
                rect.top = 1;
                rect.bottom = 999;
                ClipCursor(&rect);

                POINT cursor{};
                GetCursorPos(&cursor);

                XrVector2f point = {(float)cursor.x / 1000.f, (float)cursor.y / 1000.f};
                unitVector = Normalize({point.x - 0.5f, 0.5f - point.y, -0.35f});
            }

            return true;
        }

        // DCSVR eye tracker (0042): the first failed gaze read of a session, logged.
        void dcsvrLogGazeReadError(const char* call, XrResult result) {
            if (!m_dcsvrEyeGazeReadErrorLogged) {
                Log("Eye tracker: %s failed (%s): frames without gaze until it reads again (logged once per session)\n",
                    call,
                    xr::ToCString(result));
                m_dcsvrEyeGazeReadErrorLogged = true;
            }
        }

        // DCSVR focus place (0049): the way the gaze pose looks (backward). Quad Views adds the pose's position to
        // it; with a dcsvr_focus_distance of 0 or more the direction alone counts.
        DirectX::XMVECTOR dcsvrGazeDirection(const DirectX::XMMATRIX& gaze) const {
            const auto forward = DirectX::XMVectorSet(0.f, 0.f, 1.f, 1.f);
            return m_dcsvrGaze.focusDistance < 0.f ? DirectX::XMVector3Transform(forward, gaze)
                                                   : DirectX::XMVector3TransformNormal(forward, gaze);
        }

        bool getEyeTrackerFB(XrTime time, bool getStateOnly, XrVector3f& unitVector) {
            XrEyeGazesInfoFB eyeGazeInfo{XR_TYPE_EYE_GAZES_INFO_FB};
            eyeGazeInfo.baseSpace = m_viewSpace;
            eyeGazeInfo.time = time;

            XrEyeGazesFB eyeGaze{XR_TYPE_EYE_GAZES_FB};
            // DCSVR eye tracker (0042): a failed read is a frame without gaze (the blink cache and the lost-gaze ease
            // apply), not a failed xrLocateViews.
            const XrResult gazeResult = OpenXrApi::xrGetEyeGazesFB(m_eyeTrackerFB, &eyeGazeInfo, &eyeGaze);
            if (XR_FAILED(gazeResult)) {
                dcsvrLogGazeReadError("xrGetEyeGazesFB", gazeResult);
                return false;
            }
            TraceLoggingWrite(g_traceProvider,
                              "EyeTrackerFB",
                              TLArg(!!eyeGaze.gaze[xr::StereoView::Left].isValid, "LeftValid"),
                              TLArg(eyeGaze.gaze[xr::StereoView::Left].gazeConfidence, "LeftConfidence"),
                              TLArg(!!eyeGaze.gaze[xr::StereoView::Right].isValid, "RightValid"),
                              TLArg(eyeGaze.gaze[xr::StereoView::Right].gazeConfidence, "RightConfidence"));

            if (!(eyeGaze.gaze[xr::StereoView::Left].isValid && eyeGaze.gaze[xr::StereoView::Right].isValid)) {
                return false;
            }

            if (!(eyeGaze.gaze[xr::StereoView::Left].gazeConfidence > 0.5f &&
                  eyeGaze.gaze[xr::StereoView::Right].gazeConfidence > 0.5f)) {
                return false;
            }

            // DCSVR eye views (0055): called valid, but no rotation.
            if (!dcsvr::Usable(dcsvrTurn(eyeGaze.gaze[xr::StereoView::Left].gazePose)) ||
                !dcsvr::Usable(dcsvrTurn(eyeGaze.gaze[xr::StereoView::Right].gazePose))) {
                return false;
            }

            if (!getStateOnly) {
                // Average the poses from both eyes.
                const auto gaze = LoadXrPose(Pose::Slerp(
                    eyeGaze.gaze[xr::StereoView::Left].gazePose, eyeGaze.gaze[xr::StereoView::Right].gazePose, 0.5f));
                const auto gazeProjectedPoint = dcsvrGazeDirection(gaze);

                unitVector = Normalize(
                    {gazeProjectedPoint.m128_f32[0], gazeProjectedPoint.m128_f32[1], gazeProjectedPoint.m128_f32[2]});
            }

            return true;
        }

        bool getEyeGazeInteraction(XrTime time, bool getStateOnly, XrVector3f& unitVector) {
            XrActionStatePose actionStatePose{XR_TYPE_ACTION_STATE_POSE, nullptr};
            XrActionStateGetInfo getInfo{XR_TYPE_ACTION_STATE_GET_INFO, nullptr};
            getInfo.action = m_eyeGazeAction;
            const XrResult result = OpenXrApi::xrGetActionStatePose(m_session, &getInfo, &actionStatePose);
            TraceLoggingWrite(g_traceProvider,
                              "EyeGazeInteraction",
                              TLArg(xr::ToCString(result), "Result"),
                              TLArg(!!actionStatePose.isActive, "Active"));

            if (XR_FAILED(result) || !actionStatePose.isActive) {
                return false;
            }

            XrSpaceLocation location{XR_TYPE_SPACE_LOCATION, nullptr};
            // DCSVR eye tracker (0042): as in getEyeTrackerFB, a failed locate is a frame without gaze.
            const XrResult locateResult = OpenXrApi::xrLocateSpace(m_eyeSpace, m_viewSpace, time, &location);
            if (XR_FAILED(locateResult)) {
                dcsvrLogGazeReadError("xrLocateSpace", locateResult);
                return false;
            }
            TraceLoggingWrite(g_traceProvider, "EyeGazeInteraction", TLArg(location.locationFlags, "LocationFlags"));

            if (!Pose::IsPoseValid(location.locationFlags) || !dcsvr::Usable(dcsvrTurn(location.pose))) {
                return false;
            }

            if (!getStateOnly) {
                const auto gaze = LoadXrPose(location.pose);
                const auto gazeProjectedPoint = dcsvrGazeDirection(gaze);

                unitVector = Normalize(
                    {gazeProjectedPoint.m128_f32[0], gazeProjectedPoint.m128_f32[1], gazeProjectedPoint.m128_f32[2]});
            }

            return true;
        }

        bool getEyeGaze(XrTime time, bool getStateOnly, XrVector3f& unitVector) {
            // Clear the cache.
            const auto now = std::chrono::steady_clock::now();
            if ((now - m_lastGoodEyeTrackingData).count() >= 600'000'000) {
                m_lastGoodEyeGaze.reset();
            }

            bool result = false;
            switch (m_trackerType) {
            case Tracker::SimulatedTracking:
                result = getSimulatedTracking(time, getStateOnly, unitVector);
                break;

            case Tracker::EyeTrackerFB:
                result = getEyeTrackerFB(time, getStateOnly, unitVector);
                break;

            case Tracker::EyeGazeInteraction:
                result = getEyeGazeInteraction(time, getStateOnly, unitVector);
                break;
            }

            // DCSVR eye views (0055): a gaze that is not finite is no gaze. Kept as the last good one it sent the focus to
            // the middle and back.
            if (result && !getStateOnly && !std::isfinite(unitVector.x + unitVector.y + unitVector.z)) {
                result = false;
            }

            if (result) {
                m_lastGoodEyeTrackingData = now;
                if (!getStateOnly) {
                    m_lastGoodEyeGaze = unitVector;
                }
                m_loggedEyeTrackingWarning = false;
            }

            // To avoid warping during blinking, we use a reasonably recent cached gaze vector.
            bool useCache = false;
            if (!result && m_lastGoodEyeGaze) {
                unitVector = m_lastGoodEyeGaze.value();
                result = useCache = true;
            }

            TraceLoggingWrite(g_traceProvider,
                              "EyeGaze",
                              TLArg(result, "Valid"),
                              TLArg(useCache, "UsingCache"),
                              TLArg(xr::ToString(unitVector).c_str(), "GazeUnitVector"));

            return result;
        }

        // DCSVR Far depth: one eye's displacement field (R16G16_FLOAT, focus uv, the depth viewport's size), kept until
        // the next one is built so that a frame without depth can reuse it, with the eye orientation and focus frustum
        // it was built for.
        struct DcsvrField {
            ComPtr<ID3D11Texture2D> image;
            ComPtr<ID3D11ShaderResourceView> srv;
            ComPtr<ID3D11UnorderedAccessView> uav;
            // CoverageMain's output on the same grid (R8_UNORM), when the coverage pass exists.
            ComPtr<ID3D11Texture2D> coverage;
            ComPtr<ID3D11ShaderResourceView> coverageSrv;
            ComPtr<ID3D11UnorderedAccessView> coverageUav;
            bool held{false};
            dcsvr::Quat eye{};
            dcsvr::TanFov focus{};
            float reuse[3][4]{};  // this frame's focus NDC to the held field's (dcsvr::ReuseHomography)
        };

        // DCSVR Far depth: the views the field pass reads of one pushed texture. The engine alternates two slots per
        // eye, so they are kept rather than created every frame; a view holds its texture, so an entry unused for a few
        // frames is dropped (dcsvrFarDepthFrame) and a released generation does not stay alive.
        struct DcsvrDepthViews {
            ID3D11Texture2D* texture{nullptr};  // identity only: the views hold the references
            ID3D11Texture2D* preOverlayTexture{nullptr};
            uint32_t preOverlayFormat{0};
            ComPtr<ID3D11ShaderResourceView> depth, stencil, preOverlay;
            // The copy in the format CoverageMain reads it with (m_dcsvrCoverageEncoding), made on first use.
            DXGI_FORMAT coverageFormat{DXGI_FORMAT_UNKNOWN};
            ComPtr<ID3D11ShaderResourceView> coverageView;
            uint64_t used{0};
        };

        // A settings word without surrounding whitespace, in lower case.
        static std::string dcsvrSettingWord(std::string value) {
            while (!value.empty() && std::isspace((unsigned char)value.back())) {
                value.pop_back();
            }
            while (!value.empty() && std::isspace((unsigned char)value.front())) {
                value.erase(value.begin());
            }
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            return value;
        }

        // DCSVR Far depth (native/quadviews/dcsvr_depthwarp.h, docs/FAR_DEPTH.md), once per submitted frame and before
        // either eye is composited; another projection layer of the same display time gets the same answer. The
        // engine's depth is taken for both eyes or not at all (dcsvr::DepthImport::Validate), the controller decides the
        // gain and whether the held fields bridge a frame without depth, and both eyes' fields are built here, so one
        // eye can never be warped alone: a field that cannot be built stops the warp for both. Sets m_dcsvrFarWarp for
        // compositeViewContent. Disabled, an alpha-blended layer or the focus debug view: nothing is bound, and the
        // composition's Far depth constants stay 0.
        void dcsvrFarDepthFrame(const XrCompositionLayerProjection* proj, XrTime displayTime) {
            m_dcsvrFarWarp = false;
            if (!m_dcsvrFarDepth.enabled || !m_applicationDevice) {
                return;
            }
            m_dcsvrCoverageThisFrame = false;
            if (displayTime != m_dcsvrFarTime) {
                dcsvrFarDepthKey();
            }
            const bool enabled = !m_debugFocusView && !(proj->layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT) && !m_dcsvrFarKeyOff;
            if (displayTime == m_dcsvrFarTime) {
                m_dcsvrFarWarp = m_dcsvrFarFrameWarp && enabled;
                return;
            }
            m_dcsvrFarTime = displayTime;
            m_dcsvrFarFrameWarp = false;
            m_dcsvrFarFrames++;
            dcsvr::DepthImport& depthImport = dcsvr::SharedDepthImport();
            // The thread that submits frames is DCS's render thread: pushes from any other thread are refused from now on.
            depthImport.SetRenderThread(GetCurrentThreadId());
            // DCSVR Far depth (0043): the engine copies the focus views only while this frame's Far depth reads them. Off
            // by the in-flight key, the focus debug view or an alpha layer, it stops copying (from its next frame); on
            // again, the first frames have no depth (skipped as any frame without it, and the switch counts as a cut).
            if (depthImport.FollowFarDepth(enabled)) {
                Log(fmt::format("DCSVR Far depth: focus views wanted {}\n", enabled ? "again" : "no longer (the engine stops its copies)"));
            }
            if (!m_dcsvrCompositionReady) {
                initializeCompositionResources(m_applicationDevice.Get());
            }
            m_dcsvrDepthViews.erase(std::remove_if(m_dcsvrDepthViews.begin(),
                                                   m_dcsvrDepthViews.end(),
                                                   [&](const DcsvrDepthViews& views) { return views.used + 8 < m_dcsvrFarFrames; }),
                                    m_dcsvrDepthViews.end());

            // This frame's eyes: the orientation DCS rendered with and the focus frustum it drew (dcsvrFocusDrawn), as the
            // composition uses.
            dcsvr::Quat eyes[xr::StereoView::Count];
            dcsvr::TanFov focus[xr::StereoView::Count];
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                const XrQuaternionf& orientation = proj->views[eye].pose.orientation;
                eyes[eye] = {orientation.x, orientation.y, orientation.z, orientation.w};
                const XrFovf& fov = m_dcsvrFocusFov[eye];
                focus[eye] = {std::tan(fov.angleLeft), std::tan(fov.angleRight), std::tan(fov.angleUp), std::tan(fov.angleDown)};
            }

            dcsvr::DepthFrame depth{};
            if (enabled) {
                // DCSVR Far depth (0052): each eye's depth against its own focus image; the two may differ in size.
                const auto aspect = [&](uint32_t view) {
                    const XrExtent2Di& extent = proj->views[view].subImage.imageRect.extent;
                    return extent.height > 0 ? (float)extent.width / (float)extent.height : 0.f;
                };
                depth = depthImport.Validate(displayTime,
                                             dcsvr::FocusAspect(aspect(xr::QuadView::FocusLeft), aspect(xr::QuadView::FocusRight)),
                                             m_dcsvrFarDepth.requireCoverage);
            }
            const bool depthValid = enabled && depth.reject == dcsvr::DepthReject::None && depth.view[0] && depth.view[1];
            if (depthValid) {
                // The unjittered centre follows every frame with depth, warped or not; Quad Views' focus frustum for
                // this frame is the reference (DCS renders exactly that frustum, plus DLSS's jitter).
                for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                    const DcsVrDepthView& view = depth.view[eye]->desc;
                    m_dcsvrFarJitter[eye].Add(depth.proj[eye],
                                              dcsvr::JitterCentreEstimator::Reference::FromTangents(
                                                  focus[eye].left, focus[eye].right, focus[eye].up, focus[eye].down),
                                              2.f / view.viewport[2],
                                              2.f / view.viewport[3]);
                }
            }
            // The held fields bridge this frame only if both eyes' changes since are small enough to reproject.
            bool reusable = true;
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                DcsvrField& field = m_dcsvrField[eye];
                reusable = reusable && field.held && field.srv &&
                           dcsvr::ReuseHomography(field.eye, field.focus, eyes[eye], focus[eye], field.reuse);
            }
            const dcsvr::GazeSample gaze = m_dcsvrGazeHistory.At(displayTime);
            dcsvr::DisparityFrameInput input;
            input.displayTime = displayTime;
            input.enabled = enabled;
            input.depthValid = depthValid;
            input.fieldReusable = reusable;
            // A switch back on counts as a scene cut: the full effect at once, as the A/B asks.
            input.sceneCuts = dcsvr::SceneCuts().load(std::memory_order_relaxed) + m_dcsvrFarToggles;
            m_dcsvrFarDecision = m_dcsvrFarControl.BeginFrame(input, m_dcsvrFarDepth);

            bool warp = m_dcsvrFarDecision.warp && m_dcsvrFieldCS && m_dcsvrFarConstants;
            if (warp && !m_dcsvrFarDecision.reuse) {
                // Both eyes' views and textures first, then both dispatches: all or nothing.
                DcsvrDepthViews views[xr::StereoView::Count];
                DcsvrCoverageInput coverage[xr::StereoView::Count];
                warp = depthValid;
                for (uint32_t eye = 0; eye < xr::StereoView::Count && warp; eye++) {
                    const DcsVrDepthView& view = depth.view[eye]->desc;
                    warp = dcsvrDepthViews(*depth.view[eye], views[eye]) &&
                           dcsvrFieldTexture(eye, dcsvr::FieldSize(view.viewport[2], m_dcsvrFarStep), dcsvr::FieldSize(view.viewport[3], m_dcsvrFarStep));
                    if (warp && views[eye].preOverlay) {
                        dcsvrCoverageInput(proj, eye, *depth.view[eye], coverage[eye]);
                    }
                }
                // Both eyes' coverage or neither; without it, Far depth only runs when allowed (allow_unmasked).
                const bool covered = warp && coverage[0].use && coverage[1].use;
                if (warp && depth.preOverlay && !covered) {
                    m_dcsvrCoverageStats.missing++;
                }
                if (!covered) {
                    coverage[0].use = coverage[1].use = false;
                    warp = warp && !m_dcsvrFarDepth.requireCoverage;
                }
                if (warp) {
                    dcsvrBuildFields(proj, displayTime, depth, views, coverage, eyes, focus, gaze);
                }
            } else if (warp) {
                // Reused: the held fields stay as built, the composition reprojects them (DcsvrField::reuse).
                warp = m_dcsvrField[xr::StereoView::Left].srv && m_dcsvrField[xr::StereoView::Right].srv;
            }
            if (!warp) {
                for (DcsvrField& field : m_dcsvrField) {
                    field.held = false;
                }
            }
            m_dcsvrFarFrameWarp = warp;
            m_dcsvrFarWarp = warp && enabled;
            dcsvrFarDepthStatus(warp, depthValid);

            if (!m_dcsvrFarLogged) {
                Log(fmt::format("DCSVR Far depth: on, {}, fade {:.0f}-{:.0f} m, at most {:.1f} arcmin per eye, {} gain, "
                                "hold {} frames, {}{}\n",
                                m_dcsvrFarDepth.worldIpdScale > 1.f
                                    ? fmt::format("near: the world at x{:.2f} the eye distance from {:.0f}-{:.0f} m, the cockpit untouched",
                                                  m_dcsvrFarDepth.worldIpdScale, m_dcsvrFarDepth.nearGuardM, 3.f * m_dcsvrFarDepth.nearGuardM)
                                    : fmt::format("gamma {:.2f}, Z0 {:.0f} m", m_dcsvrFarDepth.gamma, m_dcsvrFarDepth.z0M),
                                m_dcsvrFarDepth.fadeStartM, m_dcsvrFarDepth.fadeEndM,
                                m_dcsvrFarDepth.maxArcmin, m_dcsvrFarDepth.gated ? "gated" : "immediate", m_dcsvrFarDepth.holdFrames,
                                m_dcsvrFarDepth.requireCoverage ? "overlay coverage required" : "overlay coverage not required (A/B)",
                                m_dcsvrFarDepth.debug == 3 ? ", debug exaggeration" : ""));
                m_dcsvrFarLogged = true;
            }
            const auto statsNow = std::chrono::steady_clock::now();
            if (m_dcsvrFarStatsAt.time_since_epoch().count() == 0) m_dcsvrFarStatsAt = statsNow;
            const dcsvr::DisparityStats& stats = m_dcsvrFarControl.Stats();
            if (statsNow - m_dcsvrFarStatsAt >= std::chrono::seconds(30) && stats.frames > 0) {
                using Reject = dcsvr::DepthReject;
                Log(fmt::format("DCSVR Far depth: {} frames, {} warped ({} held), skipped {} without depth and {} at gain 0, gain {:.2f}, "
                                "{} scene cuts; engine since start: {} pushes accepted, frames rejected missing {} "
                                "frame {} generation {} flags {} projection {} aspect {} time {} swap {} coverage {}; overlay coverage {} frames, "
                                "{:.2f}%% of the focus view drawn by overlays ({} samples, {} above {:.0f}%%), {} frames without it, copy read {}\n",
                                stats.frames, stats.warped, stats.reused, stats.skipDepth, stats.skipGain, m_dcsvrFarControl.Gain(),
                                stats.cutSteps, depthImport.Accepted(),
                                depthImport.Rejects(Reject::Missing), depthImport.Rejects(Reject::Frame),
                                depthImport.Rejects(Reject::Generation), depthImport.Rejects(Reject::Flags),
                                depthImport.Rejects(Reject::Projection), depthImport.Rejects(Reject::Aspect),
                                depthImport.Rejects(Reject::DisplayTime), depthImport.Rejects(Reject::Swap),
                                depthImport.Rejects(Reject::Coverage), m_dcsvrCoverageStats.frames,
                                m_dcsvrCoverageStats.measured ? 100.0 * m_dcsvrCoverageStats.share / (double)m_dcsvrCoverageStats.measured : 0.0,
                                m_dcsvrCoverageStats.measured, m_dcsvrCoverageStats.suspect, 100.0 * m_dcsvrFarDepth.overlaySuspectShare,
                                m_dcsvrCoverageStats.missing, m_dcsvrCoverageEncoding ? "as its target" : "as the submitted image"));
                m_dcsvrCoverageStats = {};
                m_dcsvrFarControl.ResetStats();
                m_dcsvrFarStatsAt = statsNow;
            }
        }

        // DCSVR Far depth: the in-flight switch, polled once per frame while Far depth is enabled: one low beep off, two
        // high on (Beep blocks: on its own thread, as the pupil shift layer does).
        void dcsvrFarDepthKey() {
            // Or pressed by the app's reader of the joystick combinations, without the keyboard: beside the key.
            const bool handed = m_dcsvrFarPress.Take(m_dcsvrFarKeyVk != 0, dcsvr_flight_keys::kFarDepth);
            if (!m_dcsvrFarKeyVk) {
                m_dcsvrFarKeyDown = false;
                return;
            }
            const auto mods = dcsvr_keys::ReadModifiers(dcsvr_keys::KeyDown);
            // The key's own press, with the modifiers held at that moment, and at most one switch per 300 ms. Modifier
            // changes while the key is held do not count: Windows' Alt+Shift (input language) flickers the modifier
            // state, which used to read as a second press and switched straight back.
            const bool down = dcsvr_keys::KeyDown(m_dcsvrFarKeyVk);
            const auto now = std::chrono::steady_clock::now();
            const bool pressed = down && !m_dcsvrFarKeyDown && dcsvr_keys::Match(mods, m_dcsvrFarKeyMods) &&
                                 dcsvr_keys::ForDcs(m_dcsvrFarKeyMods, dcsvr_keys::DcsInFront);
            if ((pressed || handed) && now - m_dcsvrFarKeyAt >= std::chrono::milliseconds(300)) {
                m_dcsvrFarKeyAt = now;
                m_dcsvrFarKeyOff = !m_dcsvrFarKeyOff;
                if (!m_dcsvrFarKeyOff) {
                    m_dcsvrFarToggles++;
                    // The diagnostic dump, when set, fires again on the first frame with coverage 90 frames after each switch
                    // back on (about 2 s).
                    if (m_dcsvrCoverageDumpSetting) {
                        m_dcsvrCoverageDump = true;
                        m_dcsvrCoverageDumpAt = m_dcsvrFarFrames + 90;
                    }
                }
                Log(fmt::format("DCSVR Far depth: switched {} by the key\n", m_dcsvrFarKeyOff ? "off" : "on"));
                m_dcsvrFarPress.Switched(m_dcsvrFarKeyOff ? dcsvr_flight_keys::kOff : dcsvr_flight_keys::kOn);
                const uintptr_t tone = m_dcsvrFarKeyOff ? (500u | (1u << 16)) : (1100u | (2u << 16));
                // The thread holds a reference to this DLL (taken here, dropped as it ends): the loader unloading the
                // layer while it beeps can't remove its code first.
                HMODULE self{};
                if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&dcsvrBeepThread), &self)) {
                    if (HANDLE thread = CreateThread(nullptr, 0, &dcsvrBeepThread, reinterpret_cast<LPVOID>(tone), 0, nullptr)) {
                        CloseHandle(thread);
                    } else {
                        FreeLibrary(self);
                    }
                }
            }
            m_dcsvrFarKeyDown = down;
            m_dcsvrFarPress.Tell(m_dcsvrFarKeyOff ? dcsvr_flight_keys::kOff : dcsvr_flight_keys::kOn);
        }

        // DCSVR Far depth: the key's beeps, frequency in the low 16 bits, the count above. Ends by dropping the DLL
        // reference dcsvrFarDepthKey took for it.
        static DWORD WINAPI dcsvrBeepThread(LPVOID parameter) {
            const auto packed = reinterpret_cast<uintptr_t>(parameter);
            for (uintptr_t i = 0; i < (packed >> 16); i++) {
                if (i) Sleep(70);
                Beep((DWORD)(packed & 0xFFFF), 80);
            }
            HMODULE module{};
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&dcsvrBeepThread), &module);
            FreeLibraryAndExitThread(module, 0);
        }

        // DCSVR Far depth: the extended panel status (DcsVr_QuadViewsDisparityStatus2), once per frame.
        void dcsvrFarDepthStatus(bool warped, bool depthValid) {
            const auto now = std::chrono::steady_clock::now();
            if (m_dcsvrFarSecondAt.time_since_epoch().count() == 0) m_dcsvrFarSecondAt = now;
            if (warped) {
                m_dcsvrFarWarpedCount++;
                if (m_dcsvrFarDecision.reuse) m_dcsvrFarHeldCount++;
            }
            if (now - m_dcsvrFarSecondAt >= std::chrono::seconds(1)) {
                m_dcsvrFarWarpedLast = m_dcsvrFarWarpedCount;
                m_dcsvrFarHeldLast = m_dcsvrFarHeldCount;
                m_dcsvrFarWarpedCount = m_dcsvrFarHeldCount = 0;
                m_dcsvrFarSecondAt = now;
            }
            if (m_dcsvrCoverageThisFrame) m_dcsvrCoverageLastFrame = m_dcsvrFarFrames;
            // The coverage share is known while coverage ran within the last 90 frames.
            const bool coverageRecent = m_dcsvrCoverageLastFrame && m_dcsvrFarFrames < m_dcsvrCoverageLastFrame + 90;
            dcsvr::DisparityStatusWord status;
            status.on = !m_dcsvrFarKeyOff;
            status.enabled = true;
            status.depthValid = depthValid;
            status.held = warped && m_dcsvrFarDecision.reuse;
            status.offByKey = m_dcsvrFarKeyOff;
            status.coverage = m_dcsvrCoverageThisFrame;
            status.gain = m_dcsvrFarDecision.gain;
            status.warpedPerSecond = m_dcsvrFarWarpedLast;
            status.heldPerSecond = m_dcsvrFarHeldLast;
            status.coveragePercent = coverageRecent ? m_dcsvrCoveragePercent : 255u;
            dcsvr::PublishDisparityStatus2(status);
        }

        // DCSVR Far depth: the views of one pushed view's textures (depth, stencil when the format has one, the
        // pre-overlay copy when pushed, in the render target's view format), from the cache or created. False when one
        // cannot be created: no warp this frame.
        bool dcsvrDepthViews(const dcsvr::DepthViewLatch& latch, DcsvrDepthViews& out) {
            ID3D11Texture2D* texture = latch.texture.Get();
            ID3D11Texture2D* preOverlay = latch.preOverlay.Get();
            const uint32_t preOverlayFormat = preOverlay ? latch.desc.preOverlayFormat : 0u;
            for (DcsvrDepthViews& cached : m_dcsvrDepthViews) {
                if (cached.texture == texture && cached.preOverlayTexture == preOverlay && cached.preOverlayFormat == preOverlayFormat) {
                    cached.used = m_dcsvrFarFrames;
                    out = cached;
                    return true;
                }
            }
            DcsvrDepthViews views;
            views.texture = texture;
            views.preOverlayTexture = preOverlay;
            views.preOverlayFormat = preOverlayFormat;
            views.used = m_dcsvrFarFrames;
            DXGI_FORMAT depthFormat, stencilFormat;
            dcsvr::DepthSrvFormats(latch.desc.format, depthFormat, stencilFormat);
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            desc.Texture2D.MipLevels = 1;
            desc.Format = depthFormat;
            if (!texture || FAILED(m_applicationDevice->CreateShaderResourceView(texture, &desc, views.depth.ReleaseAndGetAddressOf()))) {
                return false;
            }
            if (stencilFormat != DXGI_FORMAT_UNKNOWN) {
                desc.Format = stencilFormat;
                if (FAILED(m_applicationDevice->CreateShaderResourceView(texture, &desc, views.stencil.ReleaseAndGetAddressOf()))) {
                    return false;
                }
            }
            if (preOverlay) {
                desc.Format = (DXGI_FORMAT)preOverlayFormat;
                if (FAILED(m_applicationDevice->CreateShaderResourceView(preOverlay, &desc, views.preOverlay.ReleaseAndGetAddressOf()))) {
                    return false;
                }
            }
            m_dcsvrDepthViews.push_back(views);
            out = views;
            return true;
        }

        // DCSVR Far depth: an eye's field texture at FieldSize of the depth viewport, recreated when that changes. Without the
        // memory for it (VRAM at its limit) the frame goes on without the warp: never an error returned to DCS.
        bool dcsvrFieldTexture(uint32_t eye, UINT width, UINT height) {
            DcsvrField& field = m_dcsvrField[eye];
            D3D11_TEXTURE2D_DESC desc{};
            if (field.image) {
                field.image->GetDesc(&desc);
                if (field.srv && field.uav && desc.Width == width && desc.Height == height &&
                    (!m_dcsvrCoverageCS || field.coverageUav)) {
                    return true;
                }
            }
            field = {};
            desc = {};
            desc.Width = width;
            desc.Height = height;
            desc.ArraySize = 1;
            desc.MipLevels = 1;
            desc.Format = DXGI_FORMAT_R16G16_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            if (width && height && SUCCEEDED(m_applicationDevice->CreateTexture2D(&desc, nullptr, field.image.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(m_applicationDevice->CreateShaderResourceView(field.image.Get(), nullptr, field.srv.ReleaseAndGetAddressOf())) &&
                SUCCEEDED(m_applicationDevice->CreateUnorderedAccessView(field.image.Get(), nullptr, field.uav.ReleaseAndGetAddressOf()))) {
                if (!m_dcsvrCoverageCS) {
                    return true;
                }
                desc.Format = DXGI_FORMAT_R8_UNORM;
                if (SUCCEEDED(m_applicationDevice->CreateTexture2D(&desc, nullptr, field.coverage.ReleaseAndGetAddressOf())) &&
                    SUCCEEDED(m_applicationDevice->CreateShaderResourceView(field.coverage.Get(), nullptr, field.coverageSrv.ReleaseAndGetAddressOf())) &&
                    SUCCEEDED(m_applicationDevice->CreateUnorderedAccessView(field.coverage.Get(), nullptr, field.coverageUav.ReleaseAndGetAddressOf()))) {
                    return true;
                }
            }
            field = {};
            if (!m_dcsvrFarNoMemoryLogged) {
                Log(fmt::format("DCSVR Far depth: no memory for a {}x{} field, frames go on without the warp\n", width, height));
                m_dcsvrFarNoMemoryLogged = true;
            }
            return false;
        }

        // DCSVR Far depth: one eye's overlay coverage inputs: the engine's pre-overlay copy, the focus swapchain image
        // DCS submitted for this frame and CoverageMain's constants. use stays false when the two are not one pixel grid
        // (logged once) or the submitted image cannot be read as a Texture2D (an array slice, MSAA, another format).
        struct DcsvrCoverageInput {
            bool use{false};
            ComPtr<ID3D11ShaderResourceView> preOverlay, submitted;
            dcsvr::CoverageConstants constants{};
        };
        void dcsvrCoverageInput(const XrCompositionLayerProjection* proj, uint32_t eye, const dcsvr::DepthViewLatch& latch, DcsvrCoverageInput& out) {
            out = {};
            if (!m_dcsvrCoverageOn || !m_dcsvrCoverageCS || !m_dcsvrCoverageConstants || !m_dcsvrField[eye].coverageUav || !latch.preOverlay) {
                return;
            }
            // The engine's copy in one view format, cached with the pushed texture's other views.
            const auto copyView = [&](DXGI_FORMAT readAs) -> ComPtr<ID3D11ShaderResourceView> {
                for (DcsvrDepthViews& cached : m_dcsvrDepthViews) {
                    if (cached.texture == latch.texture.Get() && cached.preOverlayTexture == latch.preOverlay.Get() &&
                        cached.preOverlayFormat == latch.desc.preOverlayFormat) {
                        if (!cached.coverageView || cached.coverageFormat != readAs) {
                            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                            srvDesc.Format = readAs;
                            srvDesc.Texture2D.MipLevels = 1;
                            cached.coverageFormat = readAs;
                            if (FAILED(m_applicationDevice->CreateShaderResourceView(latch.preOverlay.Get(), &srvDesc,
                                                                                     cached.coverageView.ReleaseAndGetAddressOf()))) {
                                cached.coverageView.Reset();
                            }
                        }
                        return cached.coverageView;
                    }
                }
                return nullptr;
            };
            const uint32_t w = latch.desc.preOverlaySize & 0xffffu, h = latch.desc.preOverlaySize >> 16;
            D3D11_TEXTURE2D_DESC fieldDesc{};
            m_dcsvrField[eye].image->GetDesc(&fieldDesc);
            if (latch.desc.flags & DCSVR_DEPTH_PRE_POST_OVERLAY) {
                // Both copies in one texture (before at (0, 0), after at (w, 0)): one target, one format, and
                // CopyToHMDPass, whatever it converts, out of the comparison.
                out.preOverlay = out.submitted = copyView((DXGI_FORMAT)latch.desc.preOverlayFormat);
                out.use = out.preOverlay && dcsvr::MakeCoverageConstants(fieldDesc.Width, fieldDesc.Height, w, h, (int32_t)w, 0, (int32_t)w,
                                                                         (int32_t)h, m_dcsvrFarDepth.overlayThreshold, out.constants);
                if (dcsvr::CoverageFormatIsHdr(latch.desc.preOverlayFormat)) {
                    dcsvr::SetCoverageHdr(out.constants);
                }
                if (!m_dcsvrCoverageGridLogged) {
                    Log(fmt::format("DCSVR Far depth: overlay coverage {}: the engine's copies before and after the overlays, {}x{} each "
                                    "(target view {}, {}), field {}x{}\n",
                                    out.use ? "on" : "off", w, h, latch.desc.preOverlayFormat,
                                    dcsvr::CoverageFormatIsHdr(latch.desc.preOverlayFormat) ? "HDR, relative change" : "sRGB steps",
                                    fieldDesc.Width, fieldDesc.Height));
                    m_dcsvrCoverageGridLogged = true;
                }
                if (!out.use) {
                    out.preOverlay.Reset();
                    out.submitted.Reset();
                }
                return;
            }
            const XrCompositionLayerProjectionView& view = proj->views[xr::StereoView::Count + eye];
            ID3D11Texture2D* image = nullptr;
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            {
                std::unique_lock lock(m_swapchainsMutex);
                const auto it = m_swapchains.find(view.subImage.swapchain);
                if (it == m_swapchains.end()) {
                    return;
                }
                Swapchain& swapchain = it->second;
                if (swapchain.images.empty()) {
                    uint32_t count = 0;
                    if (XR_FAILED(OpenXrApi::xrEnumerateSwapchainImages(view.subImage.swapchain, 0, &count, nullptr)) || !count) {
                        return;
                    }
                    std::vector<XrSwapchainImageD3D11KHR> d3d11Images(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
                    if (XR_FAILED(OpenXrApi::xrEnumerateSwapchainImages(
                            view.subImage.swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(d3d11Images.data())))) {
                        return;
                    }
                    for (uint32_t i = 0; i < count; i++) {
                        swapchain.images.push_back(d3d11Images[i].texture);
                    }
                }
                if (swapchain.lastReleasedIndex >= swapchain.images.size()) {
                    return;
                }
                image = swapchain.images[swapchain.lastReleasedIndex];
                format = (DXGI_FORMAT)swapchain.createInfo.format;
                D3D11_TEXTURE2D_DESC desc{};
                image->GetDesc(&desc);
                if (desc.ArraySize != 1 || view.subImage.imageArrayIndex != 0 || desc.SampleDesc.Count != 1 ||
                    !(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) || !dcsvr::PreOverlayViewFormatSupported(format)) {
                    return;
                }
                // The same view the flattening caches for this image (a Texture2D in the swapchain's format).
                auto& cached = swapchain.dcsvrSourceSrv[image];
                if (!cached) {
                    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    srvDesc.Format = format;
                    srvDesc.Texture2D.MipLevels = 1;
                    if (FAILED(m_applicationDevice->CreateShaderResourceView(image, &srvDesc, cached.ReleaseAndGetAddressOf()))) {
                        return;
                    }
                }
                out.submitted = cached;
            }
            // The copy read like the submitted image (encoding 0, when its texture can be viewed so) or as DCS's target.
            D3D11_TEXTURE2D_DESC preDesc{};
            latch.preOverlay->GetDesc(&preDesc);
            const DXGI_FORMAT readAs = m_dcsvrCoverageEncoding == 0 && dcsvr::PreOverlayViewCompatible(preDesc.Format, format)
                                           ? format
                                           : (DXGI_FORMAT)latch.desc.preOverlayFormat;
            out.preOverlay = copyView(readAs);
            if (!out.preOverlay) {
                out.submitted.Reset();
                return;
            }
            const XrRect2Di& rect = view.subImage.imageRect;
            out.use = dcsvr::MakeCoverageConstants(fieldDesc.Width, fieldDesc.Height, w, h, rect.offset.x, rect.offset.y, rect.extent.width,
                                                   rect.extent.height, m_dcsvrFarDepth.overlayThreshold, out.constants);
            if (!m_dcsvrCoverageGridLogged) {
                Log(fmt::format("DCSVR Far depth: overlay coverage {}: the engine's copy {}x{} (texture format {}, target view {}, read as {}), "
                                "the submitted focus image {}x{} at {},{} (format {}), field {}x{}\n",
                                out.use ? "on" : "off, not one pixel grid", w, h, (uint32_t)preDesc.Format, latch.desc.preOverlayFormat,
                                (uint32_t)readAs, rect.extent.width, rect.extent.height, rect.offset.x, rect.offset.y, (uint32_t)format,
                                fieldDesc.Width, fieldDesc.Height));
                m_dcsvrCoverageGridLogged = true;
            }
            if (!out.use) {
                out.submitted.Reset();
            }
        }

        // DCSVR Far depth: the coverage diagnostics, one sample at a time, read at least 6 frames after its copy without
        // waiting (not ready: tried again 6 frames later). Its share drives the statistics and the encoding flip.
        void dcsvrCoverageReadback() {
            if (!m_dcsvrCoverageStagingTexels || !m_dcsvrCoverageStaging || m_dcsvrFarFrames < m_dcsvrCoverageCopyFrame + 6) {
                return;
            }
            D3D11_MAPPED_SUBRESOURCE mapped;
            if (m_renderContext->Map(m_dcsvrCoverageStaging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped) != S_OK) {
                m_dcsvrCoverageCopyFrame = m_dcsvrFarFrames;
                return;
            }
            const double share = (double)*static_cast<const uint32_t*>(mapped.pData) / (double)m_dcsvrCoverageStagingTexels;
            m_renderContext->Unmap(m_dcsvrCoverageStaging.Get(), 0);
            m_dcsvrCoverageStagingTexels = 0;
            m_dcsvrCoverageStats.measured++;
            m_dcsvrCoverageStats.share += share;
            m_dcsvrCoveragePercent = (uint32_t)std::lround(std::clamp(share, 0.0, 1.0) * 100.0);
            if (share > m_dcsvrFarDepth.overlaySuspectShare) {
                m_dcsvrCoverageStats.suspect++;
            }
            // Nearly every texel changed, three samples in a row: read the copy the other way. A view really covered by
            // overlays (a full-screen menu) pins everything either way, so flipping there costs nothing.
            m_dcsvrCoverageSuspectRun = share >= 0.9 ? m_dcsvrCoverageSuspectRun + 1 : 0;
            if (m_dcsvrCoverageSuspectRun >= 3) {
                m_dcsvrCoverageSuspectRun = 0;
                m_dcsvrCoverageEncoding ^= 1u;
                if (++m_dcsvrCoverageFlips <= 4) {
                    Log(fmt::format("DCSVR Far depth: the overlays changed {:.0f}%% of the focus view three samples in a row: the engine's copy is now "
                                    "read {}\n",
                                    100.0 * share,
                                    m_dcsvrCoverageEncoding ? "in its render target's format" : "in the submitted image's format"));
                }
            }
        }

        // DCSVR Far depth diagnostics: one texture region as a 24-bit BMP. 8-bit RGBA/BGRA families as colour, R8 as grey;
        // other formats are skipped (logged). Waits for the GPU: only for the one-shot dump.
        bool dcsvrDumpBmp(ID3D11Texture2D* texture, UINT x, UINT y, UINT w, UINT h, const std::filesystem::path& path) {
            // DCSVR paths (0041): never a path relative to the current folder (no %LOCALAPPDATA%).
            if (!path.is_absolute()) {
                return false;
            }
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            const DXGI_FORMAT f = desc.Format;
            const bool rgba = f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            const bool bgra = f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                              f == DXGI_FORMAT_B8G8R8X8_TYPELESS || f == DXGI_FORMAT_B8G8R8X8_UNORM || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
            const bool grey = f == DXGI_FORMAT_R8_UNORM || f == DXGI_FORMAT_R8_TYPELESS;
            if ((!rgba && !bgra && !grey) || desc.SampleDesc.Count != 1 || x + w > desc.Width || y + h > desc.Height || !w || !h) {
                Log(fmt::format("DCSVR Far depth: coverage dump skipped {} (format {}, {}x{})\n", dcsvr::paths::ForLog(path.filename()), (uint32_t)f,
                                desc.Width, desc.Height));
                return false;
            }
            D3D11_TEXTURE2D_DESC sd = desc;
            sd.ArraySize = 1;
            sd.MipLevels = 1;
            sd.BindFlags = 0;
            sd.MiscFlags = 0;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> staging;
            if (FAILED(m_applicationDevice->CreateTexture2D(&sd, nullptr, staging.ReleaseAndGetAddressOf()))) {
                return false;
            }
            m_renderContext->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture, 0, nullptr);
            D3D11_MAPPED_SUBRESOURCE mapped;
            if (FAILED(m_renderContext->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                return false;
            }
            const UINT stride = (w * 3 + 3) & ~3u;
            std::vector<uint8_t> file(54 + (size_t)stride * h, 0);
            auto put32 = [&](size_t at, uint32_t v) { memcpy(&file[at], &v, 4); };
            file[0] = 'B';
            file[1] = 'M';
            put32(2, (uint32_t)file.size());
            put32(10, 54);
            put32(14, 40);
            put32(18, w);
            put32(22, h);
            file[26] = 1;
            file[28] = 24;
            put32(34, (uint32_t)(file.size() - 54));
            for (UINT row = 0; row < h; row++) {
                const uint8_t* src = static_cast<const uint8_t*>(mapped.pData) + (size_t)(y + row) * mapped.RowPitch;
                uint8_t* dst = &file[54 + (size_t)(h - 1 - row) * stride];
                for (UINT col = 0; col < w; col++) {
                    if (grey) {
                        const uint8_t v = src[x + col] ? 255 : 0;
                        dst[col * 3] = dst[col * 3 + 1] = dst[col * 3 + 2] = v;
                    } else {
                        const uint8_t* px = src + (size_t)(x + col) * 4;
                        dst[col * 3] = rgba ? px[2] : px[0];
                        dst[col * 3 + 1] = px[1];
                        dst[col * 3 + 2] = rgba ? px[0] : px[2];
                    }
                }
            }
            m_renderContext->Unmap(staging.Get(), 0);
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(file.data()), (std::streamsize)file.size());
            return out.good();
        }

        // DCSVR Far depth: the pupil shift layer's Depth boost records, read at each field build (dcsvrBuildFields).
        dcsvr::BoostOutReader m_dcsvrBoostReader;
        dcsvr::BoostHistory m_dcsvrBoostHistory;

        // DCSVR Far depth: FieldMain for both eyes (dcsvr_depthwarp_cs.hlsl) from this frame's projection and depth
        // viewport, the unjittered centre (the engine's jitterPx, else the estimate against Quad Views' focus frustum),
        // the rendered IPD and each eye's baseline, the gaze in each eye's frame (the focus centre without one) and the
        // gain.
        void dcsvrBuildFields(const XrCompositionLayerProjection* proj,
                              XrTime displayTime,
                              const dcsvr::DepthFrame& depth,
                              const DcsvrDepthViews (&views)[xr::StereoView::Count],
                              const DcsvrCoverageInput (&coverage)[xr::StereoView::Count],
                              const dcsvr::Quat (&eyes)[xr::StereoView::Count],
                              const dcsvr::TanFov (&focus)[xr::StereoView::Count],
                              const dcsvr::GazeSample& gaze) {
            // The rendered IPD in dcsvr::ChooseRenderedIpdWithBoost's order: the pupil shift layer's push for this
            // display time, else its Depth boost record (Local\DcsVrDepthBoost_v1: this display time's, else the newest
            // fresh one), else the engine's camera separation (50-90 mm times the record's scale, 1 without one), else
            // the eye poses DCS submitted.
            const XrVector3f& left = proj->views[xr::StereoView::Left].pose.position;
            const XrVector3f& right = proj->views[xr::StereoView::Right].pose.position;
            const float between[3] = {right.x - left.x, right.y - left.y, right.z - left.z};
            const float located = std::sqrt(between[0] * between[0] + between[1] * between[1] + between[2] * between[2]);
            float camera = 0.f;
            const DcsVrDepthView& leftView = depth.view[xr::StereoView::Left]->desc;
            const DcsVrDepthView& rightView = depth.view[xr::StereoView::Right]->desc;
            if (leftView.flags & rightView.flags & DCSVR_DEPTH_VIEWINV_VALID) {
                const float dx = rightView.viewInv[12] - leftView.viewInv[12];
                const float dy = rightView.viewInv[13] - leftView.viewInv[13];
                const float dz = rightView.viewInv[14] - leftView.viewInv[14];
                camera = std::sqrt(dx * dx + dy * dy + dz * dz);
            }
            const dcsvr::RenderedEyes pushed = dcsvr::SharedRenderedEyes().Load();
            const bool pushedNow = pushed.displayTime != 0 && pushed.displayTime == displayTime;
            const bool boostWasOpen = m_dcsvrBoostReader.Open();
            m_dcsvrBoostReader.Poll(m_dcsvrBoostHistory);
            if (!boostWasOpen && m_dcsvrBoostReader.Open()) {
                Log("DCSVR Far depth: rendered IPD from the Depth boost record (Local\\DcsVrDepthBoost_v1)\n");
            }
            dcsvr::BoostRecord boost{};
            const bool boostNow = m_dcsvrBoostHistory.Choose(displayTime, boost);
            const float ipd = dcsvr::ChooseRenderedIpdWithBoost(pushedNow ? pushed.ipdM : 0.f, boostNow ? &boost : nullptr, camera, located);

            // The overlay coverage of both eyes first (CoverageMain), counted into one buffer for the diagnostics.
            const bool covered = coverage[xr::StereoView::Left].use && coverage[xr::StereoView::Right].use;
            if (covered) {
                dcsvrCoverageReadback();
                const UINT zero[4] = {};
                if (m_dcsvrCoverageCountUav) {
                    m_renderContext->ClearUnorderedAccessViewUint(m_dcsvrCoverageCountUav.Get(), zero);
                }
                uint64_t texels = 0;
                for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                    const dcsvr::CoverageConstants& constants = coverage[eye].constants;
                    {
                        D3D11_MAPPED_SUBRESOURCE mappedResources;
                        CHECK_HRCMD(m_renderContext->Map(m_dcsvrCoverageConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResources));
                        memcpy(mappedResources.pData, &constants, sizeof(constants));
                        m_renderContext->Unmap(m_dcsvrCoverageConstants.Get(), 0);
                    }
                    ID3D11ShaderResourceView* nullPS[] = {nullptr, nullptr, nullptr};
                    m_renderContext->PSSetShaderResources(0, 3, nullPS);
                    ID3D11ShaderResourceView* sources[] = {coverage[eye].preOverlay.Get(), coverage[eye].submitted.Get()};
                    ID3D11UnorderedAccessView* targets[] = {m_dcsvrField[eye].coverageUav.Get(), m_dcsvrCoverageCountUav.Get()};
                    m_renderContext->CSSetConstantBuffers(2, 1, m_dcsvrCoverageConstants.GetAddressOf());
                    m_renderContext->CSSetShaderResources(3, 2, sources);
                    m_renderContext->CSSetUnorderedAccessViews(1, 2, targets, nullptr);
                    m_renderContext->CSSetShader(m_dcsvrCoverageCS.Get(), nullptr, 0);
                    m_renderContext->Dispatch(((UINT)constants.field[0] + 15) / 16, ((UINT)constants.field[1] + 15) / 16, 1);
                    ID3D11ShaderResourceView* nullSRV[] = {nullptr, nullptr};
                    ID3D11UnorderedAccessView* nullUAV[] = {nullptr, nullptr};
                    m_renderContext->CSSetUnorderedAccessViews(1, 2, nullUAV, nullptr);
                    m_renderContext->CSSetShaderResources(3, 2, nullSRV);
                    texels += (uint64_t)constants.field[0] * (uint64_t)constants.field[1];
                }
                m_dcsvrCoverageStats.frames++;
                // The diagnostic dump (dcsvr_far_depth_coverage_dump): 450 frames in, then 90 frames after each key-on.
                if (m_dcsvrCoverageDump && m_dcsvrFarFrames >= m_dcsvrCoverageDumpAt && localAppData.empty()) {
                    // DCSVR paths (0041): no %LOCALAPPDATA%, no folder for the dumps (never the current folder).
                    m_dcsvrCoverageDump = false;
                    Log("DCSVR Far depth: coverage dump skipped (no %%LOCALAPPDATA%%)\n");
                }
                if (m_dcsvrCoverageDump && m_dcsvrFarFrames >= m_dcsvrCoverageDumpAt) {
                    m_dcsvrCoverageDump = false;
                    const dcsvr::CoverageConstants& k = coverage[xr::StereoView::Left].constants;
                    const UINT w = (UINT)k.image[2], h = (UINT)k.image[3];
                    ComPtr<ID3D11Resource> pre, submitted;
                    coverage[xr::StereoView::Left].preOverlay->GetResource(pre.ReleaseAndGetAddressOf());
                    coverage[xr::StereoView::Left].submitted->GetResource(submitted.ReleaseAndGetAddressOf());
                    ComPtr<ID3D11Texture2D> preTexture, submittedTexture;
                    pre.As(&preTexture);
                    submitted.As(&submittedTexture);
                    const bool a = preTexture && dcsvrDumpBmp(preTexture.Get(), 0, 0, w, h, localAppData / "dcsvr-coverage-pre-overlay.bmp");
                    const bool b = submittedTexture && dcsvrDumpBmp(submittedTexture.Get(), (UINT)k.image[0], (UINT)k.image[1], w, h,
                                                                    localAppData / "dcsvr-coverage-submitted.bmp");
                    const bool c = dcsvrDumpBmp(m_dcsvrField[xr::StereoView::Left].coverage.Get(), 0, 0, (UINT)k.field[0], (UINT)k.field[1],
                                                localAppData / "dcsvr-coverage-mask.bmp");
                    Log(fmt::format("DCSVR Far depth: coverage dump (pre-overlay {}, submitted {}, mask {}) in {}, read {}\n", a, b, c,
                                    dcsvr::paths::ForLog(localAppData), m_dcsvrCoverageEncoding ? "as its target" : "as the submitted image"));
                }
                if (m_dcsvrCoverageSampleFrames > 0 && m_dcsvrCoverageCount && m_dcsvrCoverageStaging && !m_dcsvrCoverageStagingTexels &&
                    m_dcsvrFarFrames >= m_dcsvrCoverageCopyFrame + (uint64_t)m_dcsvrCoverageSampleFrames) {
                    m_renderContext->CopyResource(m_dcsvrCoverageStaging.Get(), m_dcsvrCoverageCount.Get());
                    m_dcsvrCoverageStagingTexels = texels;
                    m_dcsvrCoverageCopyFrame = m_dcsvrFarFrames;
                }
            }

            // Both eyes' grid from the next frame. It only grows until the curve or the depth's size changes.
            const float stepWidth = depth.view[xr::StereoView::Left]->desc.viewport[2];
            int nextStep = m_dcsvrFarStepWidth == stepWidth ? m_dcsvrFarStep : 1;
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                const DcsVrDepthView& view = depth.view[eye]->desc;
                dcsvr::FieldInputs in;
                in.proj = depth.proj[eye];
                if (view.flags & DCSVR_DEPTH_JITTER_KNOWN) {
                    float dx, dy;
                    dcsvr::JitterNdc(view.jitterPx[0], view.jitterPx[1], view.viewport[2], view.viewport[3], dx, dy);
                    in.c0x = in.proj.cx - dx;
                    in.c0y = in.proj.cy - dy;
                } else {
                    m_dcsvrFarJitter[eye].Centre(in.c0x, in.c0y);
                }
                std::copy(view.viewport, view.viewport + 6, in.viewport);
                in.step = m_dcsvrFarStep;
                nextStep = std::max(nextStep, dcsvr::FieldStep(m_dcsvrFarDepth, ipd, in.proj.sx, view.viewport[2]));
                in.hasStencil = views[eye].stencil != nullptr;
                in.hasCoverage = covered;
                m_dcsvrCoverageThisFrame = covered;
                in.eye = (int)eye;
                in.ipdM = ipd;
                if (pushedNow) {
                    std::copy(pushed.baseline[eye], pushed.baseline[eye] + 3, in.baseline);
                } else {
                    // Toward the right eye, in this eye's own frame (canted displays turn each eye's frame).
                    dcsvr::Rotate(dcsvr::Conjugate(eyes[eye]), between, in.baseline);
                }
                in.gazeValid = gaze.valid;
                if (gaze.valid) {
                    std::copy(gaze.eye[eye], gaze.eye[eye] + 3, in.gaze);
                }
                in.gain = m_dcsvrFarDecision.gain;
                in.focusShape = m_focusViewShape;
                in.smoothing = m_smoothenFocusViewEdges;
                dcsvr::DisparityConstants constants;
                dcsvr::FieldConstants(in, m_dcsvrFarDepth, constants);
                {
                    D3D11_MAPPED_SUBRESOURCE mappedResources;
                    CHECK_HRCMD(m_renderContext->Map(m_dcsvrFarConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResources));
                    memcpy(mappedResources.pData, &constants, sizeof(constants));
                    m_renderContext->Unmap(m_dcsvrFarConstants.Get(), 0);
                }
                DcsvrField& field = m_dcsvrField[eye];
                ID3D11ShaderResourceView* nullSRV[] = {nullptr, nullptr, nullptr};
                m_renderContext->PSSetShaderResources(0, 3, nullSRV);
                ID3D11ShaderResourceView* sources[] = {views[eye].depth.Get(), views[eye].stencil.Get(),
                                                       covered ? m_dcsvrField[eye].coverageSrv.Get() : nullptr};
                m_renderContext->CSSetConstantBuffers(0, 1, m_dcsvrFarConstants.GetAddressOf());
                m_renderContext->CSSetShaderResources(0, 3, sources);
                m_renderContext->CSSetUnorderedAccessViews(0, 1, field.uav.GetAddressOf(), nullptr);
                m_renderContext->CSSetShader(m_dcsvrFieldCS.Get(), nullptr, 0);
                m_renderContext->Dispatch(((UINT)constants.field[0] + 15) / 16, ((UINT)constants.field[1] + 15) / 16, 1);
                ID3D11UnorderedAccessView* nullUAV[] = {nullptr};
                m_renderContext->CSSetUnorderedAccessViews(0, 1, nullUAV, nullptr);
                m_renderContext->CSSetShaderResources(0, 3, nullSRV);
                field.held = true;
                field.eye = eyes[eye];
                field.focus = focus[eye];
            }
            m_dcsvrFarStep = nextStep;
            m_dcsvrFarStepWidth = stepWidth;
        }

        void compositeViewContent(uint32_t viewIndex,
                                  const XrCompositionLayerProjectionView& stereoView,
                                  Swapchain& swapchainForStereoView,
                                  const XrCompositionLayerProjectionView& focusView,
                                  Swapchain& swapchainForFocusView,
                                  XrCompositionLayerFlags layerFlags) {
            // TODO: Support D3D12.

            // Lazy initialization of the composition resources.
            if (!m_dcsvrCompositionReady) {
                initializeCompositionResources(m_applicationDevice.Get());
            }

            const auto populateSwapchainImagesCache = [&](std::vector<ID3D11Texture2D*>& images,
                                                          XrSwapchain swapchain) {
                if (!images.empty()) {
                    return;
                }

                TraceLocalActivity(local);
                TraceLoggingWriteStart(
                    local, "xrEndFrame_GatherInputOutput_PopulateImagesCache", TLXArg(swapchain, "Swapchain"));
                uint32_t count;
                CHECK_XRCMD(OpenXrApi::xrEnumerateSwapchainImages(swapchain, 0, &count, nullptr));
                std::vector<XrSwapchainImageD3D11KHR> d3d11Images(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
                CHECK_XRCMD(OpenXrApi::xrEnumerateSwapchainImages(
                    swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(d3d11Images.data())));
                for (uint32_t i = 0; i < count; i++) {
                    TraceLoggingWriteTagged(local,
                                            "xrEndFrame_GatherInputOutput_PopulateImagesCache",
                                            TLArg(i, "Index"),
                                            TLPArg(d3d11Images[i].texture, "Texture"));
                    images.push_back(d3d11Images[i].texture);
                }
                TraceLoggingWriteStop(local, "xrEndFrame_GatherInputOutput_PopulateImagesCache");
            };

            ID3D11Texture2D* sourceImage;
            ID3D11Texture2D* sourceFocusImage;
            ID3D11Texture2D* destinationImage = nullptr;
            // An output image goes back also when something below throws. This frame then ends in the error; with the image
            // kept, the runtime would refuse the wait for the next one and no later frame would come through either.
            bool outputAcquired = false;
            auto outputGuard = MakeScopeGuard([&] {
                if (outputAcquired) {
                    OpenXrApi::xrReleaseSwapchainImage(swapchainForStereoView.fullFovSwapchain[viewIndex], nullptr);
                }
            });
            {
                TraceLocalActivity(local);
                TraceLoggingWriteStart(local, "xrEndFrame_GatherInputOutput");

                // Grab the input textures.
                populateSwapchainImagesCache(swapchainForStereoView.images, stereoView.subImage.swapchain);
                sourceImage = swapchainForStereoView.images[swapchainForStereoView.lastReleasedIndex];
                populateSwapchainImagesCache(swapchainForFocusView.images, focusView.subImage.swapchain);
                sourceFocusImage = swapchainForFocusView.images[swapchainForFocusView.lastReleasedIndex];

                // Grab the output texture. DCSVR two layers: there is none, each output pass acquires its own.
                if (!m_dcsvrTwoLayerFrame) {
                    TraceLoggingWriteTagged(local,
                                            "xrEndFrame_GatherInputOutput_AcquireOutput",
                                            TLXArg(swapchainForStereoView.fullFovSwapchain[viewIndex], "Swapchain"));
                    uint32_t acquiredImageIndex;
                    CHECK_XRCMD(OpenXrApi::xrAcquireSwapchainImage(
                        swapchainForStereoView.fullFovSwapchain[viewIndex], nullptr, &acquiredImageIndex));
                    XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                    waitInfo.timeout = 10000000000;
                    TraceLoggingWriteTagged(local,
                                            "xrEndFrame_GatherInputOutput_WaitOutput",
                                            TLXArg(swapchainForStereoView.fullFovSwapchain[viewIndex], "Swapchain"));
                    CHECK_XRCMD(
                        OpenXrApi::xrWaitSwapchainImage(swapchainForStereoView.fullFovSwapchain[viewIndex], &waitInfo));
                    outputAcquired = true;

                    populateSwapchainImagesCache(swapchainForStereoView.fullFovSwapchainImages[viewIndex],
                                                 swapchainForStereoView.fullFovSwapchain[viewIndex]);
                    destinationImage = swapchainForStereoView.fullFovSwapchainImages[viewIndex][acquiredImageIndex];
                }

                TraceLoggingWriteStop(local, "xrEndFrame_GatherInputOutput");
            }

            if (IsTraceEnabled()) {
                m_compositionTimerIndex = (m_compositionTimerIndex + 1) % std::size(m_compositionTimer);
                // Latency is 3 frames.
                TraceLoggingWrite(g_traceProvider,
                                  "CompositionPerf",
                                  TLArg(m_compositionTimer[m_compositionTimerIndex]->query(), "CompositionGpuTime"));
                m_compositionTimer[m_compositionTimerIndex]->start();
            }

            // DCSVR direct source view: what composition and sharpening sample, per source.
            ComPtr<ID3D11ShaderResourceView> stereoSourceSrv;
            ComPtr<ID3D11ShaderResourceView> focusSourceSrv;
            // Copy to a flat texture for sampling.
            {
                TraceLocalActivity(local);
                TraceLoggingWriteStart(local, "xrEndFrame_Flatten");

                const auto flattenSourceImage = [&](ID3D11Texture2D* image,
                                                    const XrCompositionLayerProjectionView& view,
                                                    Swapchain& swapchain,
                                                    uint32_t startSlot) -> ComPtr<ID3D11ShaderResourceView> {
                    ComPtr<ID3D11ShaderResourceView> sourceSrv;
                    {
                        D3D11_TEXTURE2D_DESC sourceDesc{};
                        image->GetDesc(&sourceDesc);
                        if (sourceDesc.ArraySize == 1 && view.subImage.imageArrayIndex == 0 &&
                            sourceDesc.SampleDesc.Count == 1 && (sourceDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE) &&
                            view.subImage.imageRect.offset.x == 0 && view.subImage.imageRect.offset.y == 0 &&
                            view.subImage.imageRect.extent.width == (int32_t)sourceDesc.Width &&
                            view.subImage.imageRect.extent.height == (int32_t)sourceDesc.Height) {
                            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                            srvDesc.Format = (DXGI_FORMAT)swapchain.createInfo.format;
                            srvDesc.Texture2D.MipLevels = 1;
                            auto& cachedSrv = swapchain.dcsvrSourceSrv[image];
                            if (cachedSrv || SUCCEEDED(m_applicationDevice->CreateShaderResourceView(
                                    image, &srvDesc, cachedSrv.ReleaseAndGetAddressOf()))) {
                                swapchain.flatImage[startSlot + viewIndex].Reset();
                                return cachedSrv;
                            }
                        }
                    }
                    D3D11_TEXTURE2D_DESC desc{};
                    if (swapchain.flatImage[startSlot + viewIndex]) {
                        swapchain.flatImage[startSlot + viewIndex]->GetDesc(&desc);
                    }
                    if (!swapchain.flatImage[startSlot + viewIndex] ||
                        desc.Width != view.subImage.imageRect.extent.width ||
                        desc.Height != view.subImage.imageRect.extent.height) {
                        desc = {};
                        desc.ArraySize = 1;
                        desc.Width = view.subImage.imageRect.extent.width;
                        desc.Height = view.subImage.imageRect.extent.height;
                        desc.Format = (DXGI_FORMAT)swapchain.createInfo.format;
                        desc.MipLevels = 1;
                        desc.SampleDesc.Count = 1;
                        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                        CHECK_HRCMD(m_applicationDevice->CreateTexture2D(
                            &desc, nullptr, swapchain.flatImage[startSlot + viewIndex].ReleaseAndGetAddressOf()));
                    }
                    D3D11_BOX box{};
                    box.left = view.subImage.imageRect.offset.x;
                    box.top = view.subImage.imageRect.offset.y;
                    box.right = box.left + view.subImage.imageRect.extent.width;
                    box.bottom = box.top + view.subImage.imageRect.extent.height;
                    box.back = 1;
                    m_renderContext->CopySubresourceRegion(swapchain.flatImage[startSlot + viewIndex].Get(),
                                                           0,
                                                           0,
                                                           0,
                                                           0,
                                                           image,
                                                           view.subImage.imageArrayIndex,
                                                           &box);
                    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    srvDesc.Format = (DXGI_FORMAT)swapchain.createInfo.format;
                    srvDesc.Texture2D.MipLevels = 1;
                    CHECK_HRCMD(m_applicationDevice->CreateShaderResourceView(
                        swapchain.flatImage[startSlot + viewIndex].Get(), &srvDesc, sourceSrv.ReleaseAndGetAddressOf()));
                    return sourceSrv;
                };
                // TODO: We could reduce overhead by avoiding these 2 copies and modifying sampling in our shader to
                // consider the offset.
                stereoSourceSrv = flattenSourceImage(sourceImage, stereoView, swapchainForStereoView, 0);
                focusSourceSrv =
                    flattenSourceImage(sourceFocusImage, focusView, swapchainForFocusView, xr::StereoView::Count);

                // DCSVR three views (dcsvr_threeviews.h): the right periphery from the left one where DCS drew neither
                // its strip nor the cockpit. The left eye comes first: its source is kept for the right one.
                if (viewIndex == 0) {
                    m_dcsvrThreeViewsLeft = stereoSourceSrv;
                } else {
                    ID3D11ShaderResourceView* filled = nullptr;
                    if (m_dcsvrThreeViews.Active() && m_dcsvrThreeViewsLeft) {
                        filled = m_dcsvrThreeViews.Fill(m_applicationDevice.Get(), m_renderContext.Get(), m_dcsvrThreeViewsLeft.Get(),
                                                        stereoSourceSrv.Get(), (UINT)stereoView.subImage.imageRect.extent.width,
                                                        (UINT)stereoView.subImage.imageRect.extent.height, m_linearClampSampler.Get());
                    }
                    if (filled) {
                        stereoSourceSrv = filled;
                    }
                    const float dcsvrPeriphTan[4] = {std::tan(stereoView.fov.angleLeft), std::tan(stereoView.fov.angleRight),
                                                     std::tan(stereoView.fov.angleUp), std::tan(stereoView.fov.angleDown)};
                    const float dcsvrFocusTan[4] = {std::tan(focusView.fov.angleLeft), std::tan(focusView.fov.angleRight),
                                                    std::tan(focusView.fov.angleUp), std::tan(focusView.fov.angleDown)};
                    m_dcsvrThreeViews.MaybeDump(m_applicationDevice.Get(), m_renderContext.Get(), m_dcsvrThreeViewsLeft.Get(),
                                                stereoSourceSrv.Get(), filled != nullptr, dcsvrPeriphTan, dcsvrFocusTan);
                    m_dcsvrThreeViews.Report();
                }

                TraceLoggingWriteStop(local, "xrEndFrame_Flatten");
            }

            // Sharpen if needed.
            DcsvrSharpened* sharp = nullptr;
            if (m_sharpenFocusView) {
                sharp = dcsvrSharpenedTarget(swapchainForFocusView.dcsvrSharpened[viewIndex], m_dcsvrSharedSharp[0], viewIndex,
                                             (UINT)focusView.subImage.imageRect.extent.width,
                                             (UINT)focusView.subImage.imageRect.extent.height, "focus");
            }
            if (sharp) {
                TraceLocalActivity(local);
                TraceLoggingWriteStart(local, "xrEndFrame_Sharpen");

                // Create ephemeral SRV/UAV.
                ComPtr<ID3D11ShaderResourceView> srv = focusSourceSrv;
                ComPtr<ID3D11UnorderedAccessView>& uav = sharp->uav;

                // Set up the shader.
                SharpeningCSConstants sharpening{};
                CasSetup(sharpening.Const0,
                         sharpening.Const1,
                         std::clamp(m_sharpenFocusView, 0.f, 1.f),
                         (AF1)focusView.subImage.imageRect.extent.width,
                         (AF1)focusView.subImage.imageRect.extent.height,
                         (AF1)focusView.subImage.imageRect.extent.width,
                         (AF1)focusView.subImage.imageRect.extent.height);
                sharpening.DcsvrSkip[0] = m_debugFocusView ? 0.f : m_focusViewShape;
                sharpening.DcsvrSkip[1] = 2.f;
                sharpening.DcsvrSkip[2] = (float)focusView.subImage.imageRect.extent.width;
                sharpening.DcsvrSkip[3] = (float)focusView.subImage.imageRect.extent.height;
                // DCSVR sharpen taper: the composition's fade band (ProjectionPS: 2 x the edge smoothing).
                sharpening.DcsvrTaper[0] = m_dcsvrSharpenTaper && !m_debugFocusView && m_smoothenFocusViewEdges > 0.f
                                               ? std::clamp(2.f * m_smoothenFocusViewEdges, 0.01f, 0.95f) : 0.f;
                sharpening.DcsvrTaper[1] = m_focusViewShape;
                {
                    D3D11_MAPPED_SUBRESOURCE mappedResources;
                    CHECK_HRCMD(m_renderContext->Map(
                        m_sharpeningCSConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResources));
                    memcpy(mappedResources.pData, &sharpening, sizeof(sharpening));
                    m_renderContext->Unmap(m_sharpeningCSConstants.Get(), 0);
                }

                m_renderContext->CSSetConstantBuffers(0, 1, m_sharpeningCSConstants.GetAddressOf());
                m_renderContext->CSSetShaderResources(0, 1, srv.GetAddressOf());
                m_renderContext->CSSetUnorderedAccessViews(0, 1, uav.GetAddressOf(), nullptr);
                m_renderContext->CSSetShader(m_sharpeningCS.Get(), nullptr, 0);

                // This value is the image region dim that each thread group of the CAS shader operates on
                static const int threadGroupWorkRegionDim = 16;
                int dispatchX = (focusView.subImage.imageRect.extent.width + (threadGroupWorkRegionDim - 1)) /
                                threadGroupWorkRegionDim;
                int dispatchY = (focusView.subImage.imageRect.extent.height + (threadGroupWorkRegionDim - 1)) /
                                threadGroupWorkRegionDim;
                m_renderContext->Dispatch((UINT)dispatchX, (UINT)dispatchY, 1);

                // Unbind the resources used below to avoid D3D validation errors.
                ID3D11UnorderedAccessView* nullUAV[] = {nullptr};
                m_renderContext->CSSetUnorderedAccessViews(0, 1, nullUAV, nullptr);

                TraceLoggingWriteStop(local, "xrEndFrame_Sharpen");
            }

            // DCSVR periphery stability: the stabilised periphery replaces the source for what follows, so the periphery
            // contrast pass reads it and writes its own texture (sharpening never enters the history).
            // Only when the frame's decision runs the pass (strength 0 does not), and once per eye and frame: a second
            // projection layer of the same frame keeps its own image rather than blending with the first one's.
            if (m_dcsvrTemporal.enabled && m_dcsvrTemporalActive && m_dcsvrTemporalCS && m_dcsvrTemporalControl.Active() &&
                m_dcsvrHistory[viewIndex].time != m_dcsvrTemporalControl.Time()) {
                const UINT width = (UINT)stereoView.subImage.imageRect.extent.width;
                const UINT height = (UINT)stereoView.subImage.imageRect.extent.height;
                DcsvrHistory& history = m_dcsvrHistory[viewIndex];
                D3D11_TEXTURE2D_DESC desc{};
                if (history.image[0]) {
                    history.image[0]->GetDesc(&desc);
                }
                if (!history.image[0] || desc.Width != width || desc.Height != height) {
                    desc = {};
                    desc.ArraySize = 1;
                    desc.Width = width;
                    desc.Height = height;
                    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                    desc.MipLevels = 1;
                    desc.SampleDesc.Count = 1;
                    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                    // Without the memory for the history (VRAM at its limit) the frame goes on unfiltered: never an
                    // error returned to DCS from xrEndFrame for an optional pass.
                    bool created = true;
                    for (int i = 0; i < 2 && created; i++) {
                        created = SUCCEEDED(m_applicationDevice->CreateTexture2D(&desc, nullptr, history.image[i].ReleaseAndGetAddressOf())) &&
                                  SUCCEEDED(m_applicationDevice->CreateShaderResourceView(history.image[i].Get(), nullptr, history.srv[i].ReleaseAndGetAddressOf())) &&
                                  SUCCEEDED(m_applicationDevice->CreateUnorderedAccessView(history.image[i].Get(), nullptr, history.uav[i].ReleaseAndGetAddressOf()));
                    }
                    if (!created) {
                        history = {};
                        m_dcsvrTemporalControl.Invalidate();
                        if (!m_dcsvrTemporalNoMemoryLogged) {
                            Log(fmt::format("DCSVR periphery stability: no memory for the {}x{} history, this eye unfiltered\n", width, height));
                            m_dcsvrTemporalNoMemoryLogged = true;
                        }
                    }
                    history.next = 0;
                    history.fresh = true;
                }
                if (history.image[0] && history.image[1]) {
                // A frame decided for but not written (an early return in between) breaks the history's continuity.
                if (history.time != m_dcsvrTemporalControl.PreviousTime()) {
                    history.fresh = true;
                }
                history.time = m_dcsvrTemporalControl.Time();
                m_dcsvrTemporal.focusShape = m_focusViewShape;
                dcsvr::TemporalConstants temporal{};
                m_dcsvrTemporalControl.Constants((int)viewIndex,
                                                 {std::tan(focusView.fov.angleLeft), std::tan(focusView.fov.angleRight),
                                                  std::tan(focusView.fov.angleUp), std::tan(focusView.fov.angleDown)},
                                                 m_dcsvrTemporal, temporal);
                if (history.fresh) {
                    temporal.params[1] = 0.f;  // a new texture holds no history yet
                    history.fresh = false;
                }
                {
                    D3D11_MAPPED_SUBRESOURCE mappedResources;
                    CHECK_HRCMD(m_renderContext->Map(m_dcsvrTemporalConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResources));
                    memcpy(mappedResources.pData, &temporal, sizeof(temporal));
                    m_renderContext->Unmap(m_dcsvrTemporalConstants.Get(), 0);
                }
                const int write = history.next, read = 1 - history.next;
                ID3D11ShaderResourceView* nullSRV[] = {nullptr, nullptr};
                m_renderContext->PSSetShaderResources(0, 2, nullSRV);
                ID3D11ShaderResourceView* sources[] = {stereoSourceSrv.Get(), history.srv[read].Get()};
                m_renderContext->CSSetConstantBuffers(0, 1, m_dcsvrTemporalConstants.GetAddressOf());
                m_renderContext->CSSetShaderResources(0, 2, sources);
                m_renderContext->CSSetUnorderedAccessViews(0, 1, history.uav[write].GetAddressOf(), nullptr);
                m_renderContext->CSSetSamplers(0, 1, m_linearClampSampler.GetAddressOf());
                m_renderContext->CSSetShader(m_dcsvrTemporalCS.Get(), nullptr, 0);
                m_renderContext->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
                ID3D11UnorderedAccessView* nullUAV[] = {nullptr};
                m_renderContext->CSSetUnorderedAccessViews(0, 1, nullUAV, nullptr);
                m_renderContext->CSSetShaderResources(0, 2, nullSRV);
                history.next = read;
                stereoSourceSrv = history.srv[write];
                }
            }

            // DCSVR periphery contrast: CAS on the periphery at its own resolution, before the enlargement.
            ComPtr<ID3D11ShaderResourceView> dcsvrPeripherySource;
            // Only for an opaque layer: the pass writes alpha 1.
            DcsvrSharpened* target = nullptr;
            const UINT width = (UINT)stereoView.subImage.imageRect.extent.width;
            const UINT height = (UINT)stereoView.subImage.imageRect.extent.height;
            if (m_dcsvrPeripherySharpen > 0.f && !m_debugFocusView && !(layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT)) {
                target = dcsvrSharpenedTarget(swapchainForStereoView.dcsvrPeriphery[viewIndex], m_dcsvrSharedSharp[1], viewIndex,
                                              width, height, "periphery");
            }
            if (target) {
                SharpeningCSConstants periphery{};
                CasSetup(periphery.Const0, periphery.Const1, std::clamp(m_dcsvrPeripherySharpen, 0.f, 1.f),
                         (AF1)width, (AF1)height, (AF1)width, (AF1)height);
                periphery.DcsvrSkip[2] = (float)width;
                periphery.DcsvrSkip[3] = (float)height;
                {
                    D3D11_MAPPED_SUBRESOURCE mappedResources;
                    CHECK_HRCMD(m_renderContext->Map(m_sharpeningCSConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResources));
                    memcpy(mappedResources.pData, &periphery, sizeof(periphery));
                    m_renderContext->Unmap(m_sharpeningCSConstants.Get(), 0);
                }
                ID3D11ShaderResourceView* nullSRV[] = {nullptr, nullptr};
                m_renderContext->PSSetShaderResources(0, 2, nullSRV);
                m_renderContext->CSSetConstantBuffers(0, 1, m_sharpeningCSConstants.GetAddressOf());
                m_renderContext->CSSetShaderResources(0, 1, stereoSourceSrv.GetAddressOf());
                m_renderContext->CSSetUnorderedAccessViews(0, 1, target->uav.GetAddressOf(), nullptr);
                m_renderContext->CSSetShader(m_sharpeningCS.Get(), nullptr, 0);
                m_renderContext->Dispatch((width + 15) / 16, (height + 15) / 16, 1);
                ID3D11UnorderedAccessView* nullUAV[] = {nullptr};
                m_renderContext->CSSetUnorderedAccessViews(0, 1, nullUAV, nullptr);
                m_renderContext->CSSetShaderResources(0, 1, nullSRV);
                dcsvrPeripherySource = target->srv;
            }

            {
                TraceLocalActivity(local);
                TraceLoggingWriteStart(local, "xrEndFrame_Composite");

                // Create ephemeral SRV/RTV.
                ComPtr<ID3D11ShaderResourceView> srvForStereoView = dcsvrPeripherySource ? dcsvrPeripherySource : stereoSourceSrv;
                ComPtr<ID3D11ShaderResourceView> srvForFocusView = focusSourceSrv;
                if (sharp) {
                    srvForFocusView = sharp->srv;
                }
                // DCSVR two layers: no composition. The periphery (when it has a pass) and the focus go out each at its
                // own size, with Far depth's displacement and the debug outputs of the composition.
                if (m_dcsvrTwoLayerFrame) {
                    dcsvrTwoLayerOutput(viewIndex, focusView, swapchainForStereoView, swapchainForFocusView, srvForStereoView.Get(),
                                        srvForFocusView.Get(), sharp ? focusSourceSrv.Get() : nullptr);
                    TraceLoggingWriteStop(local, "xrEndFrame_Composite");
                    if (IsTraceEnabled()) {
                        m_compositionTimer[m_compositionTimerIndex]->stop();
                    }
                    return;
                }
                ComPtr<ID3D11RenderTargetView>& rtv = swapchainForStereoView.dcsvrRtv[destinationImage];
                if (!rtv) {
                    D3D11_RENDER_TARGET_VIEW_DESC desc{};
                    desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                    desc.Format = (DXGI_FORMAT)swapchainForStereoView.createInfo.format;
                    CHECK_HRCMD(m_applicationDevice->CreateRenderTargetView(
                        destinationImage, &desc, rtv.ReleaseAndGetAddressOf()));
                }

                // Compute the projection.
                ProjectionVSConstants projection;
                {
                    const DirectX::XMMATRIX baseLayerViewProjection =
                        ComposeProjectionMatrix(dcsvrFrameFov(viewIndex), NearFar{0.1f, 20.f});
                    const DirectX::XMMATRIX layerViewProjection =
                        ComposeProjectionMatrix(focusView.fov, NearFar{0.1f, 20.f});

                    DirectX::XMStoreFloat4x4(
                        &projection.focusProjection,
                        DirectX::XMMatrixTranspose(DirectX::XMMatrixInverse(nullptr, baseLayerViewProjection) *
                                                   layerViewProjection));
                }
                {
                    D3D11_MAPPED_SUBRESOURCE mappedResources;
                    CHECK_HRCMD(m_renderContext->Map(
                        m_projectionVSConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResources));
                    memcpy(mappedResources.pData, &projection, sizeof(projection));
                    m_renderContext->Unmap(m_projectionVSConstants.Get(), 0);
                }

                ProjectionPSConstants drawing{};
                drawing.smoothingArea = m_smoothenFocusViewEdges;
                drawing.focusViewShape = m_focusViewShape;
                drawing.dcsvrEdgeMatch = m_dcsvrEdgeMatch;
                drawing.ignoreAlpha = ~(layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT);
                drawing.isUnpremultipliedAlpha = layerFlags & XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
                drawing.debugFocusView = m_debugFocusView;
                // DCSVR Far depth: this eye's field moves the focus sample and the periphery sample alike
                // (dcsvr_depthwarp_ps.hlsli). Without it every Far depth constant stays 0 and nothing is bound at t2.
                if (m_dcsvrFarWarp && m_dcsvrField[viewIndex].srv) {
                    const XrFovf eyeFov = dcsvrFrameFov(viewIndex);
                    drawing.dcsvrWarp[0] = 1.f;
                    // Focus uv to periphery uv: the focus view's tangent span over the composited view's (one orientation).
                    drawing.dcsvrWarp[1] = (std::tan(focusView.fov.angleRight) - std::tan(focusView.fov.angleLeft)) /
                                           (std::tan(eyeFov.angleRight) - std::tan(eyeFov.angleLeft));
                    drawing.dcsvrWarp[2] = (std::tan(focusView.fov.angleUp) - std::tan(focusView.fov.angleDown)) /
                                           (std::tan(eyeFov.angleUp) - std::tan(eyeFov.angleDown));
                    if (m_dcsvrFarDecision.reuse) {
                        drawing.dcsvrWarp[3] = 1.f;
                        memcpy(drawing.dcsvrReuse, m_dcsvrField[viewIndex].reuse, sizeof(drawing.dcsvrReuse));
                    }
                }
                {
                    D3D11_MAPPED_SUBRESOURCE mappedResources;
                    CHECK_HRCMD(m_renderContext->Map(
                        m_projectionPSConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResources));
                    memcpy(mappedResources.pData, &drawing, sizeof(drawing));
                    m_renderContext->Unmap(m_projectionPSConstants.Get(), 0);
                }

                // Dispatch the composition shader.
                m_renderContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
                m_renderContext->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
                m_renderContext->RSSetState(m_noDepthRasterizer.Get());
                D3D11_VIEWPORT viewport{};
                const dcsvr::rim::Pixels& dcsvrRim = swapchainForStereoView.dcsvrRim[viewIndex];
                viewport.TopLeftX = (float)dcsvrRim.left;
                viewport.Width = (float)m_fullFovResolution.width;
                viewport.Height = (float)m_fullFovResolution.height;
                viewport.MaxDepth = 1.f;
                m_renderContext->RSSetViewports(1, &viewport);
                m_renderContext->VSSetConstantBuffers(0, 1, m_projectionVSConstants.GetAddressOf());
                m_renderContext->VSSetShader(m_projectionVS.Get(), nullptr, 0);
                m_renderContext->PSSetConstantBuffers(0, 1, m_projectionPSConstants.GetAddressOf());
                m_renderContext->PSSetSamplers(0, 1, m_linearClampSampler.GetAddressOf());
                // DCSVR Far depth: t2 the field, only while the warp runs.
                const bool dcsvrFieldBound = m_dcsvrFarWarp && m_dcsvrField[viewIndex].srv;
                ID3D11ShaderResourceView* srvs[] = {srvForStereoView.Get(), srvForFocusView.Get(),
                                                    dcsvrFieldBound ? m_dcsvrField[viewIndex].srv.Get() : nullptr};
                m_renderContext->PSSetShaderResources(0, 3, srvs);
                m_renderContext->PSSetShader(m_projectionPS.Get(), nullptr, 0);
                m_renderContext->Draw(3, 0);
                if (dcsvrFieldBound) {
                    // The next frame's FieldMain writes the field: it is not left bound as an input.
                    ID3D11ShaderResourceView* nullField[] = {nullptr};
                    m_renderContext->PSSetShaderResources(2, 1, nullField);
                }

                if (m_debugEyeGaze) {
                    XrOffset2Di eyeGaze; // Screen coordinates.
                    eyeGaze.x = (uint32_t)(m_fullFovResolution.width * (m_eyeGaze[viewIndex].x + 1.f) / 2.f);
                    eyeGaze.y = (uint32_t)(m_fullFovResolution.height * (1.f - m_eyeGaze[viewIndex].y) / 2.f);

                    const float color[] = {0.5f, 0, 0.5f, 1};
                    D3D11_RECT rect;
                    rect.left = dcsvrRim.left + eyeGaze.x - 10;
                    rect.right = dcsvrRim.left + eyeGaze.x + 10;
                    rect.top = eyeGaze.y - 10;
                    rect.bottom = eyeGaze.y + 10;
                    m_renderContext->ClearView(rtv.Get(), color, &rect, 1);
                }
                if (m_dcsvrRimShown && dcsvrRim.Both()) {
                    m_dcsvrRimShown = m_dcsvrRimPainter.Paint(m_applicationDevice.Get(), m_renderContext.Get(), g_dcsvr_edge_rim_ps,
                                                              sizeof(g_dcsvr_edge_rim_ps), m_projectionVS.Get(), m_linearClampSampler.Get(),
                                                              srvForStereoView.Get(), rtv.Get(), dcsvrBorders(dcsvrFrameFov(viewIndex)),
                                                              m_fullFovResolution.width, m_fullFovResolution.height, dcsvrRim,
                                                              !dcsvrTwoLayerLinearSource(swapchainForStereoView.createInfo.format));
                }

                TraceLoggingWriteStop(local, "xrEndFrame_Composite");
            }

            if (IsTraceEnabled()) {
                m_compositionTimer[m_compositionTimerIndex]->stop();
            }

            {
                TraceLocalActivity(local);
                TraceLoggingWriteStart(local, "xrEndFrame_CommitOutput");
                outputAcquired = false;
                CHECK_XRCMD(
                    OpenXrApi::xrReleaseSwapchainImage(swapchainForStereoView.fullFovSwapchain[viewIndex], nullptr));
                TraceLoggingWriteStop(local, "xrEndFrame_CommitOutput");
            }
        }

        // DCSVR edge rim (dcsvr_edge_rim.h): whether this frame's picture goes out with its soft edge. Not where its sides
        // are black or see-through, nor with depth: that has the picture's own field of view.
        bool dcsvrRimWanted(const XrCompositionLayerProjection& proj) const {
            if (!(m_dcsvrEdgeRim > 0.f) || m_dcsvrTwoLayers || m_dcsvrFovFixed || m_dcsvrHiddenEdges || m_debugFocusView ||
                (proj.layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT)) {
                return false;
            }
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                for (auto entry = reinterpret_cast<const XrBaseInStructure*>(proj.views[eye].next); entry; entry = entry->next) {
                    if (entry->type == XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR) return false;
                }
            }
            return true;
        }
        static dcsvr::rim::Borders dcsvrBorders(const XrFovf& fov) {
            return {std::tan(fov.angleLeft), std::tan(fov.angleRight), std::tan(fov.angleUp), std::tan(fov.angleDown)};
        }
        // The part of the images to show, and with the soft edge the field of view it then has.
        void dcsvrSubmitRim(const dcsvr::rim::Pixels& rim, XrCompositionLayerProjectionView& view) const {
            view.subImage.imageRect = {{rim.left, 0}, m_fullFovResolution};
            if (m_dcsvrRimShown && rim.Both()) {
                const dcsvr::rim::Borders wide = dcsvr::rim::Widened(dcsvrBorders(view.fov), m_fullFovResolution.width, rim);
                view.subImage.imageRect.offset.x = 0;
                view.subImage.imageRect.extent.width += rim.Both();
                view.fov.angleLeft = std::atan(wide.left);
                view.fov.angleRight = std::atan(wide.right);
            }
        }

        // DCSVR two layers: whether the settings ask for our own periphery output pass: a pass that changes the
        // periphery (stability, contrast, Far depth's displacement inside the focus rectangle) or the focus debug view
        // (the periphery black). By settings only (never by what a frame's passes did), so the swapchain the periphery
        // layer names does not change from frame to frame.
        // Three views (dcsvr_threeviews.h) fills the right periphery in our copy of it: the application's own image
        // is not what the composition would have shown, so a frame with three views engaged asks for the pass too
        // (and keeps it for the session once made, as dcsvrTwoLayerPrepare holds any periphery output).
        bool dcsvrTwoLayerPeripheryPass() const {
            return m_dcsvrTemporal.enabled || m_dcsvrPeripherySharpen > 0.f || m_dcsvrFarDepth.enabled || m_debugFocusView ||
                   m_dcsvrThreeViews.Active();
        }

        // DCSVR two layers: the colour the passes read from this swapchain is linear (an sRGB or a float format).
        static bool dcsvrTwoLayerLinearSource(int64_t format) {
            switch ((DXGI_FORMAT)format) {
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
            case DXGI_FORMAT_R16G16B16A16_FLOAT:
            case DXGI_FORMAT_R32G32B32A32_FLOAT:
            case DXGI_FORMAT_R11G11B10_FLOAT:
                return true;
            default:
                return false;
            }
        }

        // DCSVR two layers: the focus swapchain's format. Its bytes are sRGB-encoded colour. Pimax's compositor shows
        // them alike in a UNORM and in an sRGB swapchain, and blends a layer that is not premultiplied right only in
        // UNORM (tools/runtime-probe). Any other runtime may go by OpenXR's rule that UNORM is linear light and show the
        // opaque focus too bright beside its sRGB periphery: there the swapchain says what the bytes are.
        DXGI_FORMAT dcsvrFocusFormat(int64_t applicationFormat) const {
            const bool srgb = m_dcsvrTwoLayersAlpha == 2 ||
                              (m_dcsvrTwoLayersAlpha == 3 && dcsvrTwoLayerLinearSource(applicationFormat) &&
                               m_runtimeName.find("Pimax") == std::string::npos);
            return srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        }

        // DCSVR submission log: remembers a swapchain's format and array size for the submission line.
        void dcsvrNoteSwapchain(XrSwapchain handle, const XrSwapchainCreateInfo& createInfo) {
            if (handle == XR_NULL_HANDLE) {
                return;
            }
            std::unique_lock lock(m_dcsvrSubmitMutex);
            m_dcsvrSubmitFormats.insert_or_assign(handle, std::make_pair(createInfo.format, createInfo.arraySize));
        }

        // DCSVR submission log: a destroyed swapchain leaves the map (a session that remakes its swapchains, or our
        // outputs remade at a new size, no longer piles entries up, and a reused handle is not given the old format).
        void dcsvrForgetSwapchain(XrSwapchain handle) {
            if (handle == XR_NULL_HANDLE) {
                return;
            }
            std::unique_lock lock(m_dcsvrSubmitMutex);
            m_dcsvrSubmitFormats.erase(handle);
        }

        // DCSVR submission log: what goes to the runtime, one line at the session's first frame and whenever it
        // changes: per layer its type, flags, and per view the swapchain's format (DXGI number on D3D11), array
        // size, slice and rectangle. "DCSVR submission: 2 layer(s) | layer 0: projection flags 0x2
        // (source-alpha), 2 views; view 0: format 29 x2 slice 0 rect 0,0 2624x2592; ..."
        void dcsvrLogSubmission(const XrFrameEndInfo& info) {
            const auto flagNames = [](XrCompositionLayerFlags flags) {
                std::string names;
                const auto add = [&](XrCompositionLayerFlags bit, const char* name) {
                    if (flags & bit) {
                        names += (names.empty() ? "" : "+") + std::string(name);
                    }
                };
                add(XR_COMPOSITION_LAYER_CORRECT_CHROMATIC_ABERRATION_BIT, "chromatic");
                add(XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, "source-alpha");
                add(XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT, "unpremultiplied");
                add(0x8, "inverted-alpha"); // XR_COMPOSITION_LAYER_INVERTED_ALPHA_BIT_EXT, not in every SDK
                return names.empty() ? std::string("none") : names;
            };
            if (m_dcsvrSubmitDone.load(std::memory_order_relaxed)) {
                return;
            }
            std::unique_lock lock(m_dcsvrSubmitMutex);
            if (m_dcsvrSubmitLines >= kDcsvrSubmitLogLines) {
                m_dcsvrSubmitDone.store(true, std::memory_order_relaxed);
                return;
            }
            // The frame's fixed signature first (numbers only, no text, no allocation once the vector has grown):
            // the text below is made only when it differs from the last frame's, so a steady submission costs a
            // compare instead of a dozen formats a frame.
            std::vector<uint64_t>& sig = m_dcsvrSubmitSigScratch;
            sig.clear();
            const auto sigImage = [&](const XrSwapchainSubImage& sub) {
                const auto it = m_dcsvrSubmitFormats.find(sub.swapchain);
                sig.push_back((uint64_t)sub.swapchain);
                sig.push_back(it == m_dcsvrSubmitFormats.end() ? ~0ull : (uint64_t)it->second.first);
                sig.push_back(it == m_dcsvrSubmitFormats.end() ? ~0ull : (uint64_t)it->second.second);
                sig.push_back(((uint64_t)(uint32_t)sub.imageArrayIndex << 32) | (uint32_t)sub.imageRect.offset.x);
                sig.push_back(((uint64_t)(uint32_t)sub.imageRect.offset.y << 32) | (uint32_t)sub.imageRect.extent.width);
                sig.push_back((uint64_t)(uint32_t)sub.imageRect.extent.height);
            };
            sig.push_back(info.layerCount);
            for (uint32_t i = 0; i < info.layerCount; i++) {
                const XrCompositionLayerBaseHeader* base = info.layers[i];
                if (!base) {
                    sig.push_back(~0ull);
                    continue;
                }
                sig.push_back(((uint64_t)(uint32_t)base->type << 32) | (uint32_t)base->layerFlags);
                if (base->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                    const auto* proj = reinterpret_cast<const XrCompositionLayerProjection*>(base);
                    sig.push_back(proj->viewCount);
                    for (uint32_t v = 0; v < proj->viewCount; v++) {
                        sigImage(proj->views[v].subImage);
                    }
                } else if (base->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
                    const auto* quad = reinterpret_cast<const XrCompositionLayerQuad*>(base);
                    sig.push_back((uint64_t)quad->eyeVisibility);
                    sigImage(quad->subImage);
                }
            }
            if (sig == m_dcsvrSubmitSig) {
                return;
            }
            m_dcsvrSubmitSig.swap(sig);
            const auto image = [&](const XrSwapchainSubImage& sub) {
                const auto it = m_dcsvrSubmitFormats.find(sub.swapchain);
                return fmt::format("{} slice {} rect {},{} {}x{}",
                                   it == m_dcsvrSubmitFormats.end()
                                       ? std::string("format ? x?")
                                       : fmt::format("format {} x{}", it->second.first, it->second.second),
                                   sub.imageArrayIndex,
                                   sub.imageRect.offset.x,
                                   sub.imageRect.offset.y,
                                   sub.imageRect.extent.width,
                                   sub.imageRect.extent.height);
            };
            std::string text;
            for (uint32_t i = 0; i < info.layerCount; i++) {
                const XrCompositionLayerBaseHeader* base = info.layers[i];
                if (!base) {
                    continue;
                }
                text += fmt::format(" | layer {}: ", i);
                if (base->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
                    const auto* proj = reinterpret_cast<const XrCompositionLayerProjection*>(base);
                    text += fmt::format("projection flags 0x{:x} ({}), {} views", proj->layerFlags, flagNames(proj->layerFlags), proj->viewCount);
                    for (uint32_t v = 0; v < proj->viewCount; v++) {
                        text += fmt::format("; view {}: {}", v, image(proj->views[v].subImage));
                    }
                } else if (base->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
                    const auto* quad = reinterpret_cast<const XrCompositionLayerQuad*>(base);
                    text += fmt::format("quad flags 0x{:x} ({}), eye {}: {}", quad->layerFlags, flagNames(quad->layerFlags), (int)quad->eyeVisibility, image(quad->subImage));
                } else {
                    text += fmt::format("type {} flags 0x{:x} ({})", (int)base->type, base->layerFlags, flagNames(base->layerFlags));
                }
            }
            if (text == m_dcsvrSubmitLast) {
                return;
            }
            m_dcsvrSubmitLast = text;
            m_dcsvrSubmitLines++;
            Log(fmt::format("DCSVR submission: {} layer(s){}{}\n", info.layerCount, text,
                            m_dcsvrSubmitLines == kDcsvrSubmitLogLines ? " (the last line this session: further changes are not logged)" : ""));
        }

        // DCSVR two layers: one output swapchain, made at first use and again if the view's size changes.
        bool dcsvrTwoLayerEnsure(XrSession session, DcsvrOutSwapchain& out, XrSwapchainCreateInfo createInfo, const char* what) {
            if (out.handle != XR_NULL_HANDLE && out.extent.width == (int32_t)createInfo.width &&
                out.extent.height == (int32_t)createInfo.height && out.format == createInfo.format &&
                out.arraySize == createInfo.arraySize) {
                return true;
            }
            if (out.handle != XR_NULL_HANDLE) {
                OpenXrApi::xrDestroySwapchain(out.handle);
                dcsvrForgetSwapchain(out.handle);
                out = {};
            }
            if (!createInfo.width || !createInfo.height) {
                return false;
            }
            XrSwapchain handle{XR_NULL_HANDLE};
            const XrResult result = OpenXrApi::xrCreateSwapchain(session, &createInfo, &handle);
            if (XR_FAILED(result)) {
                Log(fmt::format("DCSVR two layers: no {} swapchain {}x{} x{} format {} ({})\n", what, createInfo.width,
                                createInfo.height, createInfo.arraySize, createInfo.format, xr::ToCString(result)));
                return false;
            }
            out.handle = handle;
            dcsvrNoteSwapchain(handle, createInfo);
            out.extent = {(int32_t)createInfo.width, (int32_t)createInfo.height};
            out.format = createInfo.format;
            out.arraySize = createInfo.arraySize;
            Log(fmt::format("DCSVR two layers: {} swapchain {}x{} x{} format {}\n", what, createInfo.width, createInfo.height,
                            createInfo.arraySize, createInfo.format));
            return true;
        }

        // DCSVR one sharpened picture: the picture `viewIndex` is sharpened into, made or remade at this size. Each eye is
        // sharpened and composed before the next one starts, so with dcsvr_shared_sharpening both eyes write the same
        // texture; the left eye's size decides, a right eye of another size keeps one of its own. Made zeroed: the focus
        // pass skips tiles by size, focus shape and margin alone, the same ones for both eyes. Null without the memory for
        // it: the picture then goes out unsharpened, never an error returned to DCS for an optional pass.
        DcsvrSharpened* dcsvrSharpenedTarget(
            DcsvrSharpened& own, DcsvrSharpened& shared, uint32_t viewIndex, UINT width, UINT height, const char* which) {
            const auto fits = [&](const DcsvrSharpened& picture) {
                D3D11_TEXTURE2D_DESC desc{};
                if (picture.image) {
                    picture.image->GetDesc(&desc);
                }
                return desc.Width == width && desc.Height == height;
            };
            const bool both = m_dcsvrSharedSharpening && (viewIndex == xr::StereoView::Left || fits(shared));
            if (both) {
                own = {};
            }
            DcsvrSharpened& picture = both ? shared : own;
            if (!fits(picture)) {
                DcsvrSharpened made;
                D3D11_TEXTURE2D_DESC desc{};
                desc.ArraySize = 1;
                desc.Width = width;
                desc.Height = height;
                desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                desc.MipLevels = 1;
                desc.SampleDesc.Count = 1;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                if (FAILED(m_applicationDevice->CreateTexture2D(&desc, nullptr, made.image.ReleaseAndGetAddressOf())) ||
                    FAILED(m_applicationDevice->CreateUnorderedAccessView(made.image.Get(), nullptr, made.uav.ReleaseAndGetAddressOf())) ||
                    FAILED(m_applicationDevice->CreateShaderResourceView(made.image.Get(), nullptr, made.srv.ReleaseAndGetAddressOf()))) {
                    picture = {};
                    if (!m_dcsvrSharpenNoMemoryLogged) {
                        Log(fmt::format("Sharpening: no memory for the {}x{} {} picture, it is shown unsharpened until there is\n", width, height, which));
                        m_dcsvrSharpenNoMemoryLogged = true;
                    }
                    return nullptr;
                }
                const float zero[4] = {0.f, 0.f, 0.f, 0.f};
                m_renderContext->ClearUnorderedAccessViewFloat(made.uav.Get(), zero);
                picture = made;
                if (m_dcsvrSharedSharpening) {
                    Log(fmt::format("Sharpened {} picture made: {}x{}, {}\n", which, width, height,
                                    both ? "one for both eyes" : "the right eye's own (another size)"));
                }
            }
            return &picture;
        }

        // An eye's output swapchain of the composed picture, on its stereo swapchain's entry (m_swapchainsMutex held).
        XrResult dcsvrComposedCreate(XrSession session, Swapchain& stereo, uint32_t viewIndex) {
            XrSwapchainCreateInfo createInfo = stereo.createInfo;
            createInfo.arraySize = 1;
            createInfo.mipCount = 1;
            createInfo.sampleCount = 1;
            createInfo.width = m_fullFovResolution.width;
            createInfo.height = m_fullFovResolution.height;
            TraceLoggingWrite(g_traceProvider,
                              "xrEndFrame_CreateSwapchain",
                              TLArg(m_fullFovResolution.width, "Width"),
                              TLArg(m_fullFovResolution.height, "Height"));
            // DCSVR edge rim: wider by its columns; not taken by the runtime, the picture alone.
            dcsvr::rim::Pixels& dcsvrRim = stereo.dcsvrRim[viewIndex];
            const auto dcsvrCreate = [&] {
                dcsvrRim = m_dcsvrRim[viewIndex];
                createInfo.width = m_fullFovResolution.width + dcsvrRim.Both();
                createInfo.height = m_fullFovResolution.height;
                XrResult made = OpenXrApi::xrCreateSwapchain(
                    session, &createInfo, &stereo.fullFovSwapchain[viewIndex]);
                if (XR_FAILED(made) && dcsvrRim.Both()) {
                    createInfo.width -= dcsvrRim.Both();
                    dcsvrRim = {};
                    made = OpenXrApi::xrCreateSwapchain(
                        session, &createInfo, &stereo.fullFovSwapchain[viewIndex]);
                }
                return made;
            };
            XrResult dcsvrCreated = dcsvrCreate();
            // DCSVR: a larger picture than the runtime asks for, refused (video memory, say): from here on
            // the size it asks for. Images made before stay: they show that part of themselves.
            if (XR_FAILED(dcsvrCreated) && (m_fullFovResolution.width > m_dcsvrRecommendedOutput.width ||
                                                 m_fullFovResolution.height > m_dcsvrRecommendedOutput.height)) {
                Log(fmt::format("Composited stereo resolution: {}x{} refused ({}), {}x{} instead\n",
                                m_fullFovResolution.width, m_fullFovResolution.height, xr::ToCString(dcsvrCreated),
                                m_dcsvrRecommendedOutput.width, m_dcsvrRecommendedOutput.height));
                dcsvrSetOutput(m_dcsvrRecommendedOutput);
                dcsvrCreated = dcsvrCreate();
            }
            if (XR_FAILED(dcsvrCreated)) return dcsvrCreated;
            dcsvrNoteSwapchain(stereo.fullFovSwapchain[viewIndex], createInfo);
            return XR_SUCCESS;
        }

        // DCSVR two layers, frame generation paused: both eyes' composed swapchains, made at the first pause. Refused (video
        // memory), the session goes on with two layers: never an error returned to DCS for this.
        bool dcsvrComposedReady(XrSession session, const XrCompositionLayerProjection* proj) {
            if (m_dcsvrComposedRefused) return false;
            std::unique_lock lock(m_swapchainsMutex);
            XrSwapchain* madeHere[xr::StereoView::Count]{};
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                const auto it = m_swapchains.find(proj->views[eye].subImage.swapchain);
                if (it == m_swapchains.end()) return true;  // the frame fails on this handle, either way
                if (it->second.fullFovSwapchain[eye] != XR_NULL_HANDLE) continue;
                if (const XrResult made = dcsvrComposedCreate(session, it->second, eye); XR_FAILED(made)) {
                    it->second.fullFovSwapchain[eye] = XR_NULL_HANDLE;
                    for (XrSwapchain* other : madeHere) {  // no use alone, and memory is short
                        if (!other) continue;
                        OpenXrApi::xrDestroySwapchain(*other);
                        dcsvrForgetSwapchain(*other);
                        *other = XR_NULL_HANDLE;
                    }
                    m_dcsvrComposedRefused = true;
                    Log(fmt::format("DCSVR two layers: no composed picture while frame generation is paused ({})\n", xr::ToCString(made)));
                    return false;
                }
                madeHere[eye] = &it->second.fullFovSwapchain[eye];
            }
            return true;
        }

        // DCSVR two layers: both eyes' output swapchains for this projection layer. False (and the mode off for the
        // rest of the session, composing as before) when the runtime refuses one: never an error returned to DCS.
        // peripheryPass: the periphery goes through our own pass and swapchain. Once that swapchain exists it stays in
        // use although the keys that asked for it are switched off live (the pass is then a plain copy): the layer
        // below, frame generation above all, keeps seeing the same swapchain instead of a hand-over back to the
        // application's and, at the next switch, to ours again.
        // dcsvr_two_layers=2: one swapchain per layer, an array of two on the left eye's entries (slice 0 left, slice 1
        // right), so the runtime and the layers below are handed two swapchains a frame instead of four. Eyes of
        // different sizes or an array the runtime refuses: one swapchain per eye for the session (as with 1).
        bool dcsvrTwoLayerPrepare(XrSession session, const XrCompositionLayerProjection* proj, bool& peripheryPass) {
            std::unique_lock lock(m_swapchainsMutex);
            peripheryPass = false;
            Swapchain* stereoEntry[xr::StereoView::Count]{};
            Swapchain* focusEntry[xr::StereoView::Count]{};
            bool wanted = dcsvrTwoLayerPeripheryPass();
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                const auto it = m_swapchains.find(proj->views[eye].subImage.swapchain);
                const auto it2 = m_swapchains.find(proj->views[xr::StereoView::Count + eye].subImage.swapchain);
                if (it == m_swapchains.end() || it2 == m_swapchains.end()) {
                    // The frame fails on this handle below, as it does without this mode.
                    return false;
                }
                stereoEntry[eye] = &it->second;
                focusEntry[eye] = &it2->second;
                wanted = wanted || stereoEntry[eye]->dcsvrPeripheryOut[eye].handle != XR_NULL_HANDLE;
            }
            const auto sameExtent = [](const XrCompositionLayerProjectionView& a, const XrCompositionLayerProjectionView& b) {
                return a.subImage.imageRect.extent.width == b.subImage.imageRect.extent.width &&
                       a.subImage.imageRect.extent.height == b.subImage.imageRect.extent.height;
            };
            if (m_dcsvrTwoLayers == 2 && (!sameExtent(proj->views[0], proj->views[1]) || !sameExtent(proj->views[2], proj->views[3]))) {
                m_dcsvrTwoLayers = 1;
                Log("DCSVR two layers: the eyes differ in size, one swapchain per eye\n");
            }
            const auto outputs = [&](bool array) {
            bool ready = true;
            for (uint32_t eye = 0; eye < (array ? 1u : (uint32_t)xr::StereoView::Count) && ready; eye++) {
                const XrCompositionLayerProjectionView& stereoView = proj->views[eye];
                const XrCompositionLayerProjectionView& focusView = proj->views[xr::StereoView::Count + eye];
                // The focus: 8 bits, with our alpha.
                XrSwapchainCreateInfo focusInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
                focusInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
                focusInfo.format = (int64_t)dcsvrFocusFormat(focusEntry[eye]->createInfo.format);
                focusInfo.sampleCount = 1;
                focusInfo.width = (uint32_t)std::max(focusView.subImage.imageRect.extent.width, 0);
                focusInfo.height = (uint32_t)std::max(focusView.subImage.imageRect.extent.height, 0);
                focusInfo.faceCount = 1;
                focusInfo.arraySize = array ? 2 : 1;
                focusInfo.mipCount = 1;
                ready = dcsvrTwoLayerEnsure(session, focusEntry[eye]->dcsvrFocusOut[eye], focusInfo,
                                            array ? "focus array" : eye ? "right focus" : "left focus");
                if (ready && wanted) {
                    // The periphery: the application's format and flags, as the composed image had.
                    XrSwapchainCreateInfo peripheryInfo = stereoEntry[eye]->createInfo;
                    peripheryInfo.arraySize = array ? 2 : 1;
                    peripheryInfo.mipCount = 1;
                    peripheryInfo.sampleCount = 1;
                    peripheryInfo.width = (uint32_t)std::max(stereoView.subImage.imageRect.extent.width, 0);
                    peripheryInfo.height = (uint32_t)std::max(stereoView.subImage.imageRect.extent.height, 0);
                    ready = dcsvrTwoLayerEnsure(session, stereoEntry[eye]->dcsvrPeripheryOut[eye], peripheryInfo,
                                                array ? "periphery array" : eye ? "right periphery" : "left periphery");
                }
            }
            return ready;
            };
            bool ready = outputs(m_dcsvrTwoLayers == 2);
            if (!ready && m_dcsvrTwoLayers == 2) {
                // Ensure replaces an array that was made by a swapchain of one eye.
                m_dcsvrTwoLayers = 1;
                Log("DCSVR two layers: no array swapchains, one swapchain per eye\n");
                ready = outputs(false);
            }
            if (!ready) {
                m_dcsvrTwoLayers = 0;
                Log("DCSVR two layers: off for this session, composing as before\n");
            }
            peripheryPass = ready && wanted;
            return ready;
        }

        // DCSVR two layers: one output pass, source to the next image of the swapchain (dcsvr_twolayer_ps.hlsl), then
        // the debug gaze marker if any. slice: the eye in an array swapchain (0 otherwise): both eyes' passes write one
        // acquired image, each through a view of its own slice.
        void dcsvrTwoLayerDraw(DcsvrOutSwapchain& out,
                               uint32_t slice,
                               ID3D11ShaderResourceView* source,
                               ID3D11ShaderResourceView* plainFocus,
                               ID3D11ShaderResourceView* field,
                               const DcsvrTwoLayerConstants& constants,
                               const D3D11_RECT* marker,
                               const float* markerColor,
                               ID3D11ShaderResourceView* bandPeriphery = nullptr,
                               ID3D11ShaderResourceView* bandMatch = nullptr) {
            if (!out.acquired) {
                CHECK_XRCMD(OpenXrApi::xrAcquireSwapchainImage(out.handle, nullptr, &out.acquiredIndex));
                XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                waitInfo.timeout = 10000000000;
                CHECK_XRCMD(OpenXrApi::xrWaitSwapchainImage(out.handle, &waitInfo));
                out.acquired = true;
            }
            if (out.images.empty()) {
                uint32_t count;
                CHECK_XRCMD(OpenXrApi::xrEnumerateSwapchainImages(out.handle, 0, &count, nullptr));
                std::vector<XrSwapchainImageD3D11KHR> d3d11Images(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
                CHECK_XRCMD(OpenXrApi::xrEnumerateSwapchainImages(
                    out.handle, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(d3d11Images.data())));
                for (uint32_t i = 0; i < count; i++) {
                    out.images.push_back(d3d11Images[i].texture);
                }
            }
            ID3D11Texture2D* const destinationImage = out.images[out.acquiredIndex];
            ComPtr<ID3D11RenderTargetView>& rtv = out.rtv[{destinationImage, slice}];
            if (!rtv) {
                D3D11_RENDER_TARGET_VIEW_DESC desc{};
                if (out.arraySize > 1) {
                    desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                    desc.Texture2DArray.FirstArraySlice = slice;
                    desc.Texture2DArray.ArraySize = 1;
                } else {
                    desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                }
                desc.Format = (DXGI_FORMAT)out.format;
                CHECK_HRCMD(m_applicationDevice->CreateRenderTargetView(destinationImage, &desc, rtv.ReleaseAndGetAddressOf()));
            }
            {
                D3D11_MAPPED_SUBRESOURCE mappedResources;
                CHECK_HRCMD(m_renderContext->Map(m_dcsvrTwoLayerConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResources));
                memcpy(mappedResources.pData, &constants, sizeof(constants));
                m_renderContext->Unmap(m_dcsvrTwoLayerConstants.Get(), 0);
            }
            m_renderContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            m_renderContext->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
            m_renderContext->RSSetState(m_noDepthRasterizer.Get());
            D3D11_VIEWPORT viewport{};
            viewport.Width = (float)out.extent.width;
            viewport.Height = (float)out.extent.height;
            viewport.MaxDepth = 1.f;
            m_renderContext->RSSetViewports(1, &viewport);
            // ProjectionVS for its full-target triangle, its uv and (the periphery pass, with Far depth) the pixel's
            // focus projection.
            m_renderContext->VSSetConstantBuffers(0, 1, m_projectionVSConstants.GetAddressOf());
            m_renderContext->VSSetShader(m_projectionVS.Get(), nullptr, 0);
            m_renderContext->PSSetConstantBuffers(0, 1, m_dcsvrTwoLayerConstants.GetAddressOf());
            m_renderContext->PSSetSamplers(0, 1, m_linearClampSampler.GetAddressOf());
            // t3: the periphery image for the opaque focus's blend in the focus pass (none otherwise).
            // t4: the band match's state (0037), focus pass only.
            ID3D11ShaderResourceView* srvs[] = {source, plainFocus, field, bandPeriphery, bandMatch};
            m_renderContext->PSSetShaderResources(0, 5, srvs);
            m_renderContext->PSSetShader(m_dcsvrTwoLayerPS.Get(), nullptr, 0);
            m_renderContext->Draw(3, 0);
            if (marker) {
                m_renderContext->ClearView(rtv.Get(), markerColor, marker, 1);
            }
            // Neither the sources (the next eye's passes write some of them, the next frame's FieldMain the field) nor
            // the target stay bound.
            ID3D11ShaderResourceView* none[] = {nullptr, nullptr, nullptr, nullptr, nullptr};
            m_renderContext->PSSetShaderResources(0, 5, none);
            m_renderContext->OMSetRenderTargets(0, nullptr, nullptr);
            if (slice + 1 >= out.arraySize) {
                out.acquired = false;
                CHECK_XRCMD(OpenXrApi::xrReleaseSwapchainImage(out.handle, nullptr));
            }
        }

        // DCSVR two layers: a marker's rectangle around (x, y) in a target, clipped to it; false when nothing is left.
        static bool dcsvrTwoLayerMarker(float x, float y, float halfWidth, float halfHeight, const XrExtent2Di& extent, D3D11_RECT& rect) {
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(halfWidth) || !std::isfinite(halfHeight)) {
                return false;
            }
            const float left = std::clamp(x - std::max(halfWidth, 1.f), 0.f, (float)extent.width);
            const float right = std::clamp(x + std::max(halfWidth, 1.f), 0.f, (float)extent.width);
            const float top = std::clamp(y - std::max(halfHeight, 1.f), 0.f, (float)extent.height);
            const float bottom = std::clamp(y + std::max(halfHeight, 1.f), 0.f, (float)extent.height);
            rect.left = (LONG)std::lround(left);
            rect.right = (LONG)std::lround(right);
            rect.top = (LONG)std::lround(top);
            rect.bottom = (LONG)std::lround(bottom);
            return rect.left < rect.right && rect.top < rect.bottom;
        }

        // DCSVR band match (0037, dcsvr_bandmatch.h): this eye's measurement and gain step (dcsvr_bandmatch_cs.hlsl), one
        // 16 x 16 group, before the eye's focus pass reads the gain. For the log line every 30 s the state is copied for the
        // CPU now and then (after the second eye) and read two frames later without waiting.
        void dcsvrBandMeasure(uint32_t eye, const XrFovf& eyeFov, const XrFovf& focusFov, ID3D11ShaderResourceView* peripherySource,
                              ID3D11ShaderResourceView* focusSource) {
            if (eye > 1) {
                return;
            }
            const auto size = [](ID3D11ShaderResourceView* srv, float& width, float& height) {
                ComPtr<ID3D11Resource> resource;
                srv->GetResource(resource.ReleaseAndGetAddressOf());
                ComPtr<ID3D11Texture2D> texture;
                D3D11_TEXTURE2D_DESC desc{};
                if (FAILED(resource.As(&texture))) {
                    return false;
                }
                texture->GetDesc(&desc);
                width = (float)desc.Width;
                height = (float)desc.Height;
                return width > 0 && height > 0;
            };
            const float eyeLeft = std::tan(eyeFov.angleLeft), eyeRight = std::tan(eyeFov.angleRight);
            const float eyeUp = std::tan(eyeFov.angleUp), eyeDown = std::tan(eyeFov.angleDown);
            const float focusLeft = std::tan(focusFov.angleLeft), focusRight = std::tan(focusFov.angleRight);
            const float focusUp = std::tan(focusFov.angleUp), focusDown = std::tan(focusFov.angleDown);
            float peripheryWidth, peripheryHeight, focusWidth, focusHeight;
            if (!(eyeRight > eyeLeft && eyeUp > eyeDown && focusRight > focusLeft && focusUp > focusDown) ||
                !size(peripherySource, peripheryWidth, peripheryHeight) || !size(focusSource, focusWidth, focusHeight)) {
                return;
            }
            // A scene cut (the engine's DcsVr_QuadViewsTemporalReset), or the match just turned on: both eyes snap.
            const uint32_t cuts = dcsvr::SceneCuts().load(std::memory_order_relaxed);
            if (cuts != m_dcsvrBandSceneCuts || !m_dcsvrBandWasOn) {
                m_dcsvrBandSceneCuts = cuts;
                m_dcsvrBandSnap[0] = m_dcsvrBandSnap[1] = true;
                m_dcsvrBandWasOn = true;
            }
            dcsvr::BandMatchConstants constants{};
            constants.shape[0] = m_smoothenFocusViewEdges;
            constants.shape[1] = m_focusViewShape;
            // k as the edge match takes it (0021): focus texels per tangent over the periphery's, per axis.
            const float kx = focusWidth / peripheryWidth * (eyeRight - eyeLeft) / (focusRight - focusLeft);
            const float ky = focusHeight / peripheryHeight * (eyeUp - eyeDown) / (focusUp - focusDown);
            constants.shape[2] = std::min(16.f, std::sqrt(std::abs(kx * ky)));
            constants.shape[3] = m_dcsvrBandMatchColor ? 1.f : 0.f;
            constants.band[0] = (focusRight - focusLeft) / (eyeRight - eyeLeft);
            constants.band[1] = (focusUp - focusDown) / (eyeUp - eyeDown);
            constants.band[2] = (focusLeft - eyeLeft) / (eyeRight - eyeLeft);
            constants.band[3] = (eyeUp - focusUp) / (eyeUp - eyeDown);
            constants.params[0] = dcsvr::kDcsvrBandRate;
            constants.params[1] = dcsvr::kDcsvrBandLimit;
            constants.params[2] = m_dcsvrBandSnap[eye] ? 1.f : 0.f;
            constants.slot[0] = eye * dcsvr::kBandStateStride;
            m_dcsvrBandSnap[eye] = false;
            {
                D3D11_MAPPED_SUBRESOURCE mapped;
                CHECK_HRCMD(m_renderContext->Map(m_dcsvrBandConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
                memcpy(mapped.pData, &constants, sizeof(constants));
                m_renderContext->Unmap(m_dcsvrBandConstants.Get(), 0);
            }
            ID3D11ShaderResourceView* srvs[] = {focusSource, peripherySource};
            m_renderContext->CSSetConstantBuffers(0, 1, m_dcsvrBandConstants.GetAddressOf());
            m_renderContext->CSSetShaderResources(0, 2, srvs);
            m_renderContext->CSSetSamplers(0, 1, m_linearClampSampler.GetAddressOf());
            m_renderContext->CSSetUnorderedAccessViews(0, 1, m_dcsvrBandUav.GetAddressOf(), nullptr);
            m_renderContext->CSSetShader(m_dcsvrBandCS.Get(), nullptr, 0);
            m_renderContext->Dispatch(1, 1, 1);
            ID3D11ShaderResourceView* noSrvs[] = {nullptr, nullptr};
            ID3D11UnorderedAccessView* noUav[] = {nullptr};
            m_renderContext->CSSetShaderResources(0, 2, noSrvs);
            m_renderContext->CSSetUnorderedAccessViews(0, 1, noUav, nullptr);
            m_renderContext->CSSetShader(nullptr, nullptr, 0);

            if (eye != 1) {
                return;
            }
            // The state for the log. Not every frame, or a threaded driver is held up by the Map each time (as
            // m_dcsvrCoverageSampleFrames), but for dcsvr_band_stats, which asks for the measurement.
            const uint64_t frame = m_dcsvrBandFrames++;
            const bool copy = m_dcsvrBandStats || frame % 45 == 0;
            m_dcsvrBandCopies = m_dcsvrBandCopies << 1 | (copy ? 1u : 0u);
            if (copy) {
                m_renderContext->CopyResource(m_dcsvrBandStaging[frame % 3].Get(), m_dcsvrBandState.Get());
            }
            if (m_dcsvrBandCopies & 4u) {
                D3D11_MAPPED_SUBRESOURCE mapped;
                ID3D11Buffer* const older = m_dcsvrBandStaging[(frame + 1) % 3].Get();
                if (SUCCEEDED(m_renderContext->Map(older, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) {
                    dcsvr::BandState states[2];
                    memcpy(states, mapped.pData, sizeof(states));
                    m_renderContext->Unmap(older, 0);
                    m_dcsvrBandStatsEye[0].Add(states[0]);
                    m_dcsvrBandStatsEye[1].Add(states[1]);
                }
            }
            const auto now = std::chrono::steady_clock::now();
            if (m_dcsvrBandStatsAt.time_since_epoch().count() == 0) {
                m_dcsvrBandStatsAt = now;
            } else if (now - m_dcsvrBandStatsAt >= std::chrono::seconds(30)) {
                Log(fmt::format("DCSVR band match ({}{}): {}; {}\n",
                                m_dcsvrBandMatch > 0.f ? fmt::format("gain applied at strength {:.2f}", m_dcsvrBandMatch) : std::string("measured only"),
                                m_dcsvrBandMatchColor ? ", per colour channel" : ", luminance",
                                dcsvr::BandStatsText("L", m_dcsvrBandStatsEye[0]), dcsvr::BandStatsText("R", m_dcsvrBandStatsEye[1])));
                m_dcsvrBandStatsEye[0].Clear();
                m_dcsvrBandStatsEye[1].Clear();
                m_dcsvrBandStatsAt = now;
            }
        }

        // DCSVR two layers: this eye's outputs. The periphery when it has a pass (else the application's own image is
        // submitted); the focus always, sharpened or not, with the composition's fade as its alpha.
        //  - Far depth: the composition's constants (dcsvrWarp, dcsvrReuse) and field for both passes, so the focus and,
        //    inside the focus rectangle, the periphery move by the same field.
        //  - debug_focus_view: the periphery black (the passes that would change it are off already).
        //  - debug_eye_gaze: the composition's square, at the same place and of the same angular size, in the focus
        //    (opaque) and in the periphery when it has a pass.
        void dcsvrTwoLayerOutput(uint32_t viewIndex,
                                 const XrCompositionLayerProjectionView& focusView,
                                 Swapchain& swapchainForStereoView,
                                 Swapchain& swapchainForFocusView,
                                 ID3D11ShaderResourceView* peripherySource,
                                 ID3D11ShaderResourceView* focusSource,
                                 ID3D11ShaderResourceView* plainFocusSource) {
            const XrFovf eyeFov = dcsvrFrameFov(viewIndex);
            // The eye's own, or the layer's array (xrEndFrame set them for this eye).
            if (!m_dcsvrEyeOut[0] || !m_dcsvrEyeOut[1]) {
                return;
            }
            DcsvrOutSwapchain& peripheryOut = *m_dcsvrEyeOut[0];
            DcsvrOutSwapchain& focusOut = *m_dcsvrEyeOut[1];
            const bool linearSource = dcsvrTwoLayerLinearSource(swapchainForFocusView.createInfo.format);

            // Far depth, exactly as the composition sets it up.
            DcsvrTwoLayerConstants shared{};
            ID3D11ShaderResourceView* field = nullptr;
            if (m_dcsvrFarWarp && m_dcsvrField[viewIndex].srv) {
                field = m_dcsvrField[viewIndex].srv.Get();
                shared.dcsvrWarp[0] = 1.f;
                shared.dcsvrWarp[1] = (std::tan(focusView.fov.angleRight) - std::tan(focusView.fov.angleLeft)) /
                                      (std::tan(eyeFov.angleRight) - std::tan(eyeFov.angleLeft));
                shared.dcsvrWarp[2] = (std::tan(focusView.fov.angleUp) - std::tan(focusView.fov.angleDown)) /
                                      (std::tan(eyeFov.angleUp) - std::tan(eyeFov.angleDown));
                if (m_dcsvrFarDecision.reuse) {
                    shared.dcsvrWarp[3] = 1.f;
                    memcpy(shared.dcsvrReuse, m_dcsvrField[viewIndex].reuse, sizeof(shared.dcsvrReuse));
                }
            }

            // The debug gaze marker: the composition's 20 pixel square of the composed image, in each target's pixels.
            D3D11_RECT peripheryMarker{}, focusMarker{};
            bool markPeriphery = false, markFocus = false;
            if (m_debugEyeGaze && m_fullFovResolution.width > 0 && m_fullFovResolution.height > 0) {
                const float across = (m_eyeGaze[viewIndex].x + 1.f) / 2.f;  // 0 left .. 1 right of the eye's view
                const float down = (1.f - m_eyeGaze[viewIndex].y) / 2.f;    // 0 top .. 1 bottom
                const float halfAcross = 10.f / (float)m_fullFovResolution.width;
                const float halfDown = 10.f / (float)m_fullFovResolution.height;
                if (peripheryOut.handle != XR_NULL_HANDLE) {
                    markPeriphery = dcsvrTwoLayerMarker(across * peripheryOut.extent.width, down * peripheryOut.extent.height,
                                                        halfAcross * peripheryOut.extent.width, halfDown * peripheryOut.extent.height,
                                                        peripheryOut.extent, peripheryMarker);
                }
                const float eyeLeft = std::tan(eyeFov.angleLeft), eyeRight = std::tan(eyeFov.angleRight);
                const float eyeUp = std::tan(eyeFov.angleUp), eyeDown = std::tan(eyeFov.angleDown);
                const float focusLeft = std::tan(focusView.fov.angleLeft), focusRight = std::tan(focusView.fov.angleRight);
                const float focusUp = std::tan(focusView.fov.angleUp), focusDown = std::tan(focusView.fov.angleDown);
                if (focusOut.handle != XR_NULL_HANDLE && focusRight > focusLeft && focusUp > focusDown) {
                    const float u = (eyeLeft + across * (eyeRight - eyeLeft) - focusLeft) / (focusRight - focusLeft);
                    const float v = (focusUp - (eyeUp + down * (eyeDown - eyeUp))) / (focusUp - focusDown);
                    markFocus = dcsvrTwoLayerMarker(u * focusOut.extent.width, v * focusOut.extent.height,
                                                    halfAcross * (eyeRight - eyeLeft) / (focusRight - focusLeft) * focusOut.extent.width,
                                                    halfDown * (eyeUp - eyeDown) / (focusUp - focusDown) * focusOut.extent.height,
                                                    focusOut.extent, focusMarker);
                }
            }
            // The composition clears linear 0.5 into the application's format; a UNORM focus target takes encoded bytes.
            const bool srgbFocus = focusOut.format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            const float peripheryMarkerColor[] = {0.5f, 0, 0.5f, 1};
            const float focusEncoded = linearSource && !srgbFocus ? 0.7353569f : 0.5f;
            const float focusMarkerColor[] = {focusEncoded, 0, focusEncoded, 1};

            if (peripheryOut.handle != XR_NULL_HANDLE) {
                // The pixel's focus projection, as the composition's vertex shader gets it.
                ProjectionVSConstants projection;
                {
                    const DirectX::XMMATRIX baseLayerViewProjection =
                        ComposeProjectionMatrix(eyeFov, NearFar{0.1f, 20.f});
                    const DirectX::XMMATRIX layerViewProjection =
                        ComposeProjectionMatrix(focusView.fov, NearFar{0.1f, 20.f});

                    DirectX::XMStoreFloat4x4(
                        &projection.focusProjection,
                        DirectX::XMMatrixTranspose(DirectX::XMMatrixInverse(nullptr, baseLayerViewProjection) *
                                                   layerViewProjection));
                }
                {
                    D3D11_MAPPED_SUBRESOURCE mappedResources;
                    CHECK_HRCMD(m_renderContext->Map(
                        m_projectionVSConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResources));
                    memcpy(mappedResources.pData, &projection, sizeof(projection));
                    m_renderContext->Unmap(m_projectionVSConstants.Get(), 0);
                }
                DcsvrTwoLayerConstants periphery = shared;
                periphery.dcsvrDebug[0] = m_debugFocusView ? 1.f : 0.f;
                dcsvrTwoLayerDraw(peripheryOut, peripheryOut.arraySize > 1 ? viewIndex : 0, peripherySource, nullptr, field, periphery,
                                  markPeriphery ? &peripheryMarker : nullptr, peripheryMarkerColor);
            }
            if (focusOut.handle != XR_NULL_HANDLE) {
                DcsvrTwoLayerConstants focus = shared;
                focus.smoothingArea = m_smoothenFocusViewEdges;
                focus.focusViewShape = m_focusViewShape;
                focus.focusLayer = 1.f;
                // The source views read linear from an sRGB (or float) swapchain; the target takes encoded bytes.
                focus.encodeSrgb = linearSource ? 1.f : 0.f;
                // DCSVR two-layer alpha: the focus alpha convention (0 unpremultiplied, 1 premultiplied, 2 the same
                // bytes in an sRGB swapchain).
                // The opaque focus (alpha 3) goes out with 0's flags, so the pass writes 0's bytes, composed or (no
                // periphery source below) not: as they are, or (the pass's own 3) through an sRGB target.
                focus.dcsvrEdge[2] = m_dcsvrTwoLayersAlpha == 3 ? (srgbFocus ? 3.f : 0.f) : (float)m_dcsvrTwoLayersAlpha;
                // DCSVR opaque focus (0024): alpha 1, the composed result over the whole rectangle: the periphery image
                // (t3) read at the same direction, focus uv * span + offset in the periphery's uv (both views look the
                // same way, as for the edge match's k).
                const bool opaqueFocus = m_dcsvrTwoLayersAlpha == 3 && peripherySource;
                if (opaqueFocus) {
                    const float eyeLeft = std::tan(eyeFov.angleLeft), eyeRight = std::tan(eyeFov.angleRight);
                    const float eyeUp = std::tan(eyeFov.angleUp), eyeDown = std::tan(eyeFov.angleDown);
                    const float focusLeft = std::tan(focusView.fov.angleLeft), focusRight = std::tan(focusView.fov.angleRight);
                    const float focusUp = std::tan(focusView.fov.angleUp), focusDown = std::tan(focusView.fov.angleDown);
                    if (eyeRight > eyeLeft && eyeUp > eyeDown) {
                        focus.dcsvrBand[0] = (focusRight - focusLeft) / (eyeRight - eyeLeft);
                        focus.dcsvrBand[1] = (focusUp - focusDown) / (eyeUp - eyeDown);
                        focus.dcsvrBand[2] = (focusLeft - eyeLeft) / (eyeRight - eyeLeft);
                        focus.dcsvrBand[3] = (eyeUp - focusUp) / (eyeUp - eyeDown);
                    }
                    // 0034: w = 1 + the alpha ramp's width (dcsvr_two_layers_opaque_ramp; 1 alone: alpha 1, no blending).
                    focus.dcsvrEdge[3] = 1.f + m_dcsvrOpaqueRamp;
                    focus.dcsvrDebug[0] = m_debugFocusView ? 1.f : 0.f;
                    // 0036 focus fade-in: the last frames' focus areas in this one's NDC; from 0.4 of the radius
                    // outwards (full at 0.6), so the middle, where a saccade lands, is never held back.
                    if (m_dcsvrFocusFadeIn > 0.f && m_focusViewShape >= 1.f && !m_debugFocusView) {
                        const dcsvr::TanFov current{focusLeft, focusRight, focusUp, focusDown};
                        float rects[dcsvr::FocusFadeHistory::Depth][4]{};
                        const int count = m_dcsvrFadeHistory.Rects((int)viewIndex, m_dcsvrFadeTime, current, rects);
                        if (count > 0) {
                            focus.dcsvrFade[0] = m_dcsvrFocusFadeIn;
                            focus.dcsvrFade[1] = 0.4f;
                            focus.dcsvrFade[2] = 0.6f;
                            focus.dcsvrFade[3] = (float)count;
                            memcpy(focus.dcsvrFadeRect, rects, sizeof(focus.dcsvrFadeRect));
                        }
                        if (!m_dcsvrFadeLogged) {
                            Log(fmt::format("DCSVR focus fade-in: a newly covered border strip fades in over {:.1f} rendered frames\n",
                                            m_dcsvrFocusFadeIn));
                            m_dcsvrFadeLogged = true;
                        }
                    }
                    m_dcsvrFadeHistory.Push((int)viewIndex, m_dcsvrFadeTime, {focusLeft, focusRight, focusUp, focusDown});
                }
                // Sharpened: outside the rounded shape the sharpening skips tiles, the plain image fills them.
                const bool fill = plainFocusSource && m_focusViewShape >= 1.f && !m_debugFocusView;
                focus.dcsvrDebug[1] = fill ? 1.f : 0.f;
                // DCSVR edge match: k, one periphery texel in focus texels, as the composition takes it from the
                // derivatives of both views. Both views look the same way, so per axis it is the focus texels per tangent
                // over the periphery's (source texture sizes, as the composition's GetDimensions): k = sqrt(kx * ky).
                if (m_dcsvrEdgeMatch > 0.f && !m_debugFocusView && peripherySource && focusSource) {
                    const auto size = [](ID3D11ShaderResourceView* srv, float& width, float& height) {
                        ComPtr<ID3D11Resource> resource;
                        srv->GetResource(resource.ReleaseAndGetAddressOf());
                        ComPtr<ID3D11Texture2D> texture;
                        D3D11_TEXTURE2D_DESC desc{};
                        if (FAILED(resource.As(&texture))) {
                            return false;
                        }
                        texture->GetDesc(&desc);
                        width = (float)desc.Width;
                        height = (float)desc.Height;
                        return width > 0 && height > 0;
                    };
                    float peripheryWidth, peripheryHeight, focusWidth, focusHeight;
                    const float eyeAcross = std::tan(eyeFov.angleRight) - std::tan(eyeFov.angleLeft);
                    const float eyeDown = std::tan(eyeFov.angleUp) - std::tan(eyeFov.angleDown);
                    const float focusAcross = std::tan(focusView.fov.angleRight) - std::tan(focusView.fov.angleLeft);
                    const float focusDown = std::tan(focusView.fov.angleUp) - std::tan(focusView.fov.angleDown);
                    if (size(peripherySource, peripheryWidth, peripheryHeight) && size(focusSource, focusWidth, focusHeight) &&
                        focusAcross > 0.f && focusDown > 0.f) {
                        const float kx = focusWidth / peripheryWidth * eyeAcross / focusAcross;
                        const float ky = focusHeight / peripheryHeight * eyeDown / focusDown;
                        focus.dcsvrEdge[0] = m_dcsvrEdgeMatch;
                        focus.dcsvrEdge[1] = std::min(16.f, std::sqrt(std::abs(kx * ky)));
                    }
                }
                // DCSVR band match (0037, live): measured whenever the match or its statistics are on; the gain goes to
                // the focus pass (t4, dcsvrDebug.zw) only with a strength above 0.
                ID3D11ShaderResourceView* bandMatch = nullptr;
                if ((m_dcsvrBandMatch > 0.f || m_dcsvrBandStats) && m_dcsvrBandCS && m_dcsvrBandUav && !m_debugFocusView &&
                    peripherySource && focusSource) {
                    dcsvrBandMeasure(viewIndex, eyeFov, focusView.fov, peripherySource, focusSource);
                    if (m_dcsvrBandMatch > 0.f && viewIndex <= 1) {
                        focus.dcsvrDebug[2] = m_dcsvrBandMatch;
                        focus.dcsvrDebug[3] = (float)(viewIndex * dcsvr::kBandStateStride);
                        bandMatch = m_dcsvrBandSrv.Get();
                    }
                } else {
                    m_dcsvrBandWasOn = false;
                }
                dcsvrTwoLayerDraw(focusOut, focusOut.arraySize > 1 ? viewIndex : 0, focusSource, fill ? plainFocusSource : nullptr, field, focus,
                                  markFocus ? &focusMarker : nullptr, focusMarkerColor, opaqueFocus ? peripherySource : nullptr, bandMatch);
            }
        }

        void initializeDeviceContext(ID3D11Device* device) {
            UINT creationFlags = 0;
            if (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) {
                creationFlags |= D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED;
            }
            const D3D_FEATURE_LEVEL featureLevel = device->GetFeatureLevel();

            CHECK_HRCMD(device->QueryInterface(m_applicationDevice.ReleaseAndGetAddressOf()));

            // Create a switchable context state for the API layer.
            CHECK_HRCMD(m_applicationDevice->CreateDeviceContextState(creationFlags,
                                                                      &featureLevel,
                                                                      1,
                                                                      D3D11_SDK_VERSION,
                                                                      __uuidof(ID3D11Device),
                                                                      nullptr,
                                                                      m_layerContextState.ReleaseAndGetAddressOf()));

            ComPtr<ID3D11DeviceContext> context;
            m_applicationDevice->GetImmediateContext(context.ReleaseAndGetAddressOf());
            CHECK_HRCMD(context->QueryInterface(m_renderContext.ReleaseAndGetAddressOf()));

            // For statistics.
            {
                XrGraphicsBindingD3D11KHR bindings{};
                bindings.device = device;
                std::shared_ptr<graphics::IGraphicsDevice> graphicsDevice =
                    graphics::internal::wrapApplicationDevice(bindings);
                for (uint32_t i = 0; i < std::size(m_appFrameGpuTimer); i++) {
                    m_appFrameGpuTimer[i] = graphicsDevice->createTimer();
                }
                m_appFrameCpuTimer = general::createTimer();
                m_appRenderCpuTimer = general::createTimer();
            }
        }

        void initializeCompositionResources(ID3D11Device* device) {
            TraceLoggingWrite(g_traceProvider, "InitializeCompositionResources");

            // For FOV projection.
            {
                D3D11_SAMPLER_DESC desc{};
                desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
                desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
                desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                desc.MaxAnisotropy = 1;
                desc.MinLOD = D3D11_MIP_LOD_BIAS_MIN;
                desc.MaxLOD = D3D11_MIP_LOD_BIAS_MAX;
                CHECK_HRCMD(
                    m_applicationDevice->CreateSamplerState(&desc, m_linearClampSampler.ReleaseAndGetAddressOf()));
            }
            {
                D3D11_RASTERIZER_DESC desc{};
                desc.FillMode = D3D11_FILL_SOLID;
                desc.CullMode = D3D11_CULL_NONE;
                desc.FrontCounterClockwise = TRUE;
                CHECK_HRCMD(
                    m_applicationDevice->CreateRasterizerState(&desc, m_noDepthRasterizer.ReleaseAndGetAddressOf()));
            }
            {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = (UINT)std::max((size_t)16, sizeof(ProjectionVSConstants));
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                CHECK_HRCMD(m_applicationDevice->CreateBuffer(
                    &desc, nullptr, m_projectionVSConstants.ReleaseAndGetAddressOf()));
            }
            {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = (UINT)std::max((size_t)16, sizeof(ProjectionPSConstants));
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                CHECK_HRCMD(m_applicationDevice->CreateBuffer(
                    &desc, nullptr, m_projectionPSConstants.ReleaseAndGetAddressOf()));
            }
            CHECK_HRCMD(m_applicationDevice->CreateVertexShader(
                g_ProjectionVS, sizeof(g_ProjectionVS), nullptr, m_projectionVS.ReleaseAndGetAddressOf()));
            CHECK_HRCMD(m_applicationDevice->CreatePixelShader(
                g_ProjectionPS, sizeof(g_ProjectionPS), nullptr, m_projectionPS.ReleaseAndGetAddressOf()));

            // DCSVR two layers: the output pass and its constants, only in that mode.
            if (m_dcsvrTwoLayers) {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = (UINT)sizeof(DcsvrTwoLayerConstants);
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                CHECK_HRCMD(m_applicationDevice->CreateBuffer(&desc, nullptr, m_dcsvrTwoLayerConstants.ReleaseAndGetAddressOf()));
                CHECK_HRCMD(m_applicationDevice->CreatePixelShader(
                    g_dcsvr_twolayer_ps, sizeof(g_dcsvr_twolayer_ps), nullptr, m_dcsvrTwoLayerPS.ReleaseAndGetAddressOf()));
                // DCSVR band match (0037): small and always made in this mode, so the live keys can turn it on.
                desc.ByteWidth = (UINT)sizeof(dcsvr::BandMatchConstants);
                CHECK_HRCMD(m_applicationDevice->CreateBuffer(&desc, nullptr, m_dcsvrBandConstants.ReleaseAndGetAddressOf()));
                CHECK_HRCMD(m_applicationDevice->CreateComputeShader(
                    g_dcsvr_bandmatch_cs, sizeof(g_dcsvr_bandmatch_cs), nullptr, m_dcsvrBandCS.ReleaseAndGetAddressOf()));
                D3D11_BUFFER_DESC stateDesc{};
                stateDesc.ByteWidth = 2 * dcsvr::kBandStateStride;
                stateDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
                stateDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
                const dcsvr::BandState initial[2]{};
                D3D11_SUBRESOURCE_DATA initialData{initial, 0, 0};
                CHECK_HRCMD(m_applicationDevice->CreateBuffer(&stateDesc, &initialData, m_dcsvrBandState.ReleaseAndGetAddressOf()));
                D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
                uavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
                uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                uavDesc.Buffer.NumElements = stateDesc.ByteWidth / 4;
                uavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
                CHECK_HRCMD(m_applicationDevice->CreateUnorderedAccessView(m_dcsvrBandState.Get(), &uavDesc, m_dcsvrBandUav.ReleaseAndGetAddressOf()));
                D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                srvDesc.Format = DXGI_FORMAT_R32_TYPELESS;
                srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
                srvDesc.BufferEx.NumElements = stateDesc.ByteWidth / 4;
                srvDesc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
                CHECK_HRCMD(m_applicationDevice->CreateShaderResourceView(m_dcsvrBandState.Get(), &srvDesc, m_dcsvrBandSrv.ReleaseAndGetAddressOf()));
                D3D11_BUFFER_DESC stagingDesc{};
                stagingDesc.ByteWidth = stateDesc.ByteWidth;
                stagingDesc.Usage = D3D11_USAGE_STAGING;
                stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                for (auto& staging : m_dcsvrBandStaging) {
                    CHECK_HRCMD(m_applicationDevice->CreateBuffer(&stagingDesc, nullptr, staging.ReleaseAndGetAddressOf()));
                }
            }

            // For CAS sharpening.
            {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = (UINT)std::max((size_t)16, sizeof(SharpeningCSConstants));
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                CHECK_HRCMD(m_applicationDevice->CreateBuffer(
                    &desc, nullptr, m_sharpeningCSConstants.ReleaseAndGetAddressOf()));
            }
            CHECK_HRCMD(m_applicationDevice->CreateComputeShader(
                g_SharpeningCS, sizeof(g_SharpeningCS), nullptr, m_sharpeningCS.ReleaseAndGetAddressOf()));

            // DCSVR periphery stability.
            {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = (UINT)sizeof(dcsvr::TemporalConstants);
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                CHECK_HRCMD(m_applicationDevice->CreateBuffer(&desc, nullptr, m_dcsvrTemporalConstants.ReleaseAndGetAddressOf()));
            }
            CHECK_HRCMD(m_applicationDevice->CreateComputeShader(
                g_dcsvr_temporal_cs, sizeof(g_dcsvr_temporal_cs), nullptr, m_dcsvrTemporalCS.ReleaseAndGetAddressOf()));

            // DCSVR Far depth: the field pass and its constants, only when enabled.
            if (m_dcsvrFarDepth.enabled) {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = (UINT)sizeof(dcsvr::DisparityConstants);
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                CHECK_HRCMD(m_applicationDevice->CreateBuffer(&desc, nullptr, m_dcsvrFarConstants.ReleaseAndGetAddressOf()));
                CHECK_HRCMD(m_applicationDevice->CreateComputeShader(
                    g_dcsvr_depthwarp_cs, sizeof(g_dcsvr_depthwarp_cs), nullptr, m_dcsvrFieldCS.ReleaseAndGetAddressOf()));
                // The overlay coverage: its pass, constants and diagnostics. Any of them missing only means no coverage
                // (and no warp while it is required), never an error returned to DCS.
                desc.ByteWidth = (UINT)sizeof(dcsvr::CoverageConstants);
                if (FAILED(m_applicationDevice->CreateBuffer(&desc, nullptr, m_dcsvrCoverageConstants.ReleaseAndGetAddressOf())) ||
                    FAILED(m_applicationDevice->CreateComputeShader(
                        g_dcsvr_coverage_cs, sizeof(g_dcsvr_coverage_cs), nullptr, m_dcsvrCoverageCS.ReleaseAndGetAddressOf()))) {
                    m_dcsvrCoverageConstants.Reset();
                    m_dcsvrCoverageCS.Reset();
                }
                D3D11_BUFFER_DESC count{};
                count.ByteWidth = 16;
                count.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                count.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
                D3D11_UNORDERED_ACCESS_VIEW_DESC countView{};
                countView.Format = DXGI_FORMAT_R32_TYPELESS;
                countView.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                countView.Buffer.NumElements = 4;
                countView.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
                if (SUCCEEDED(m_applicationDevice->CreateBuffer(&count, nullptr, m_dcsvrCoverageCount.ReleaseAndGetAddressOf())) &&
                    SUCCEEDED(m_applicationDevice->CreateUnorderedAccessView(m_dcsvrCoverageCount.Get(), &countView,
                                                                             m_dcsvrCoverageCountUav.ReleaseAndGetAddressOf()))) {
                    count.BindFlags = 0;
                    count.MiscFlags = 0;
                    count.Usage = D3D11_USAGE_STAGING;
                    count.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    if (FAILED(m_applicationDevice->CreateBuffer(&count, nullptr, m_dcsvrCoverageStaging.ReleaseAndGetAddressOf()))) {
                        m_dcsvrCoverageStaging.Reset();
                    }
                } else {
                    m_dcsvrCoverageCount.Reset();
                    m_dcsvrCoverageCountUav.Reset();
                }
            }

            // For statistics.
            {
                XrGraphicsBindingD3D11KHR bindings{};
                bindings.device = device;
                std::shared_ptr<graphics::IGraphicsDevice> graphicsDevice =
                    graphics::internal::wrapApplicationDevice(bindings);
                for (uint32_t i = 0; i < std::size(m_compositionTimer); i++) {
                    m_compositionTimer[i] = graphicsDevice->createTimer();
                }
            }
            m_dcsvrCompositionReady = true;
        }

        void populateFovTables(XrSystemId systemId, XrSession session) {
            if (!m_needComputeBaseFov) {
                // DCSVR eye views (0055): a session begun again, or another one. The first xrLocateViews asks where the eyes
                // are now: that takes no frame of the layer's own, which a runtime may hold here (xrBeginSession).
                m_dcsvrMeasureTries = MeasureTries;
                if (!m_fullFovResolution.width) {
                    dcsvrMeasureOutput(systemId);
                }
                return;
            }

            cacheStereoView(session);
            dcsvrMeasureEyes();
            dcsvrPlaceFocus();
            m_dcsvrEyeViews.Add(dcsvrCachedViews(std::numeric_limits<XrTime>::min()));
            dcsvrMeasureOutput(systemId);
            dcsvrLogFocusPlace();
            m_needComputeBaseFov = false;
        }

        // The size of the pictures handed to the runtime. DCSVR eye views (0055): once per session (the swapchains of one
        // keep it).
        void dcsvrMeasureOutput(XrSystemId systemId) {
            {
                XrViewConfigurationView stereoViews[xr::StereoView::Count]{{XR_TYPE_VIEW_CONFIGURATION_VIEW},
                                                                           {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
                uint32_t count;
                CHECK_XRCMD(OpenXrApi::xrEnumerateViewConfigurationViews(GetXrInstance(),
                                                                         systemId,
                                                                         XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                                         xr::StereoView::Count,
                                                                         &count,
                                                                         stereoViews));
                // DCSVR uneven eyes (0050): one size for both eyes' pictures, the larger view's on each axis (it was the
                // left eye's: a wider or taller right view lost pixels).
                XrExtent2Di dcsvrOutput{};
                m_dcsvrRecommendedOutput = {};
                m_dcsvrWidest = std::numeric_limits<int32_t>::max();
                for (const auto& eye : stereoViews) {
                    m_dcsvrRecommendedOutput.width = std::max(m_dcsvrRecommendedOutput.width, (int32_t)eye.recommendedImageRectWidth);
                    m_dcsvrRecommendedOutput.height = std::max(m_dcsvrRecommendedOutput.height, (int32_t)eye.recommendedImageRectHeight);
                    m_dcsvrWidest = std::min(m_dcsvrWidest, (int32_t)std::min(eye.maxImageRectWidth, 16384u));
                    const float newWidth =
                        (m_stereoOutputMultiplier > 0.f ? m_stereoOutputMultiplier : m_focusPixelDensity) * eye.recommendedImageRectWidth;
                    const float ratio = (float)eye.recommendedImageRectHeight / eye.recommendedImageRectWidth;
                    const float newHeight = newWidth * ratio;

                    dcsvrOutput.width =
                        std::max(dcsvrOutput.width, (int32_t)std::min((uint32_t)newWidth, eye.maxImageRectWidth));
                    dcsvrOutput.height =
                        std::max(dcsvrOutput.height, (int32_t)std::min((uint32_t)newHeight, eye.maxImageRectHeight));
                }
                dcsvrSetOutput(dcsvrOutput);
            }

            Log(fmt::format("Composited stereo resolution: {}x{}\n", m_fullFovResolution.width, m_fullFovResolution.height));
            if (m_dcsvrEdgeRim > 0.f) {
                Log(fmt::format("DCSVR edge rim: {:g} degrees, {} and {} pixels at the left eye's sides, {} and {} at the right eye's\n",
                                m_dcsvrEdgeRim, m_dcsvrRim[0].left, m_dcsvrRim[0].right, m_dcsvrRim[1].left, m_dcsvrRim[1].right));
            }
        }

        // The pictures' size and, DCSVR edge rim, its columns, for this session's images. None where they do not fit or are never shown.
        void dcsvrSetOutput(XrExtent2Di size) {
            m_fullFovResolution = size;
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                m_dcsvrRim[eye] = dcsvr::rim::Measure(dcsvrBorders(m_cachedEyeFov[eye]), size.width,
                                                      m_dcsvrTwoLayers || m_dcsvrFovFixed ? 0.f : m_dcsvrEdgeRim);
                if (size.width + m_dcsvrRim[eye].Both() > m_dcsvrWidest) m_dcsvrRim[eye] = {};
            }
        }

        // DCSVR focus place (0049): at the start and with the eyes' views, how far each eye's resting focus lies outward of
        // the plain direction.
        void dcsvrLogFocusPlace() {
            float outward[xr::StereoView::Count]{};
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                const XrFovf& fov = m_cachedEyeFov[eye];
                const float left = std::tan(fov.angleLeft), right = std::tan(fov.angleRight);
                const auto angle = [&](float x) { return std::atan(left + (right - left) * 0.5f * (x + 1.f)) * 57.2957795f; };
                XrVector2f plain{};
                ProjectPoint(XrView{XR_TYPE_VIEW, nullptr, m_cachedEyePoses[eye], fov}, {0.f, 0.f, -1.f}, 0.f, {}, plain);
                outward[eye] = (angle(m_centerOfFov[eye].x) - angle(plain.x)) * (eye == xr::StereoView::Left ? -1.f : 1.f);
            }
            const float distance = m_dcsvrGaze.focusDistance;
            Log(fmt::format("DCSVR focus place: {}, {:.1f} degrees outward in the left eye, {:.1f} in the right (dcsvr_focus_distance={:g})\n",
                            distance < 0.f    ? std::string("moved by the eyes' places")
                            : distance > 0.f ? fmt::format("aimed at a point {:g} m away", distance)
                                             : std::string("the same direction for both eyes"),
                            outward[0], outward[1], distance));
        }

        static dcsvr::FocusArea dcsvrArea(const XrFovf& fov) { return {fov.angleLeft, fov.angleRight, fov.angleUp, fov.angleDown}; }
        static dcsvr::FocusTurn dcsvrTurn(const XrPosef& pose) {
            return {pose.orientation.x, pose.orientation.y, pose.orientation.z, pose.orientation.w};
        }
        dcsvr::EyeViews dcsvrCachedViews(XrTime from) const {
            return {from, {dcsvrArea(m_cachedEyeFov[0]), dcsvrArea(m_cachedEyeFov[1])}, {dcsvrTurn(m_cachedEyePoses[0]), dcsvrTurn(m_cachedEyePoses[1])}};
        }
        // This eye's view in the frame xrEndFrame is at.
        XrFovf dcsvrFrameFov(uint32_t eye) const {
            const dcsvr::FocusArea& area = m_dcsvrFrameViews.area[eye];
            return {area.left, area.right, area.up, area.down};
        }

        // DCSVR eye views (0055): xrLocateViews has the eyes' views as the runtime gives them now. Others than before (the
        // lenses moved apart, a setting of the headset's software, another session): the focus is placed on these, and the
        // frames from this display time on are composed and shown with them. Quad Views kept the first session's: DCS drew
        // the new views, and they were shown as the old ones.
        void dcsvrFollowViews(XrSession session, XrTime time, XrViewStateFlags flags, const XrView* views) {
            const dcsvr::FocusArea now[xr::StereoView::Count] = {dcsvrArea(views[0].fov), dcsvrArea(views[1].fov)};
            if (!dcsvr::Usable(now[0]) || !dcsvr::Usable(now[1])) {
                return;
            }
            const bool others = !dcsvr::Same(now[0], dcsvrArea(m_cachedEyeFov[0])) || !dcsvr::Same(now[1], dcsvrArea(m_cachedEyeFov[1]));
            if (others) {
                m_dcsvrMeasureTries = MeasureTries;
                m_cachedEyeFov[0] = views[0].fov;
                m_cachedEyeFov[1] = views[1].fov;
            }
            // Where the eyes are, as soon as the runtime knows it.
            bool moved = false;
            if (m_dcsvrMeasureTries && (flags & (XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT))) {
                m_dcsvrMeasureTries--;
                XrPosef pose[xr::StereoView::Count];
                if (dcsvrEyesInHead(session, time, pose)) {
                    m_dcsvrMeasureTries = 0;
                    moved = memcmp(pose, m_cachedEyePoses, sizeof(pose)) != 0;
                    m_cachedEyePoses[0] = pose[0];
                    m_cachedEyePoses[1] = pose[1];
                }
            }
            if (!others && !moved) {
                return;
            }
            dcsvrMeasureEyes();
            dcsvrPlaceFocus();
            m_dcsvrFilter.PlaceChanged();
            m_dcsvrEyeViews.Add(dcsvrCachedViews(time));
            if (others && m_dcsvrViewLines < 20) {
                m_dcsvrViewLines++;
                const auto degrees = [](const dcsvr::FocusArea& a) {
                    return fmt::format("{:.1f} {:.1f} {:.1f} {:.1f}", a.left * 57.2957795f, a.right * 57.2957795f, a.up * 57.2957795f, a.down * 57.2957795f);
                };
                Log(fmt::format("DCSVR eye views: the runtime gives other fields of view, left eye {}, right eye {} (degrees left, right, up, down)\n",
                                degrees(now[0]), degrees(now[1])));
                dcsvrLogFocusPlace();
            }
        }

        // The eyes in the head's frame at a display time; false when the runtime does not say.
        bool dcsvrEyesInHead(XrSession session, XrTime time, XrPosef (&pose)[xr::StereoView::Count]) {
            XrReferenceSpaceCreateInfo spaceCreateInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
            spaceCreateInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
            spaceCreateInfo.poseInReferenceSpace = Pose::Identity();
            XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
            locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            // A time no frame has: a layer below that keeps the views of each display time (Cheeky's) would take these for
            // the ones DCS located.
            locateInfo.displayTime = time - 1;
            if (XR_FAILED(OpenXrApi::xrCreateReferenceSpace(session, &spaceCreateInfo, &locateInfo.space))) {
                return false;
            }
            XrViewState state{XR_TYPE_VIEW_STATE};
            XrView view[xr::StereoView::Count]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            uint32_t count = 0;
            const XrResult result = OpenXrApi::xrLocateViews(session, &locateInfo, &state, xr::StereoView::Count, &count, view);
            OpenXrApi::xrDestroySpace(locateInfo.space);
            if (XR_FAILED(result) || !(state.viewStateFlags & (XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT)) ||
                !dcsvrIsPose(view[0].pose) || !dcsvrIsPose(view[1].pose)) {
                return false;
            }
            pose[0] = view[0].pose;
            pose[1] = view[1].pose;
            return true;
        }
        static bool dcsvrIsPose(const XrPosef& pose) {
            return dcsvr::Usable(dcsvrTurn(pose)) && std::isfinite(pose.position.x + pose.position.y + pose.position.z);
        }

        // Where the focus rests on each eye's view (straight ahead) and the fixed focus around it. DCSVR focus place (0049): at
        // the session's start and when dcsvr_focus_distance changes in flight (dcsvrLiveGazeTake).
        void dcsvrPlaceFocus() {
            XrView view[xr::StereoView::Count]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                view[eye].fov = m_cachedEyeFov[eye];
                view[eye].pose = m_cachedEyePoses[eye];

                // Calculate the "resting" gaze position.
                XrVector2f projectedGaze{};
                ProjectPoint(view[eye], {0.f, 0.f, -1.f}, m_dcsvrGaze.focusDistance, dcsvrEyeShift(eye), projectedGaze);
                m_eyeGaze[eye] = m_centerOfFov[eye] = projectedGaze;
                m_eyeGaze[eye] = m_eyeGaze[eye] + dcsvrOffset(eye, m_horizontalFixedOffset, m_verticalFixedOffset);
                m_dcsvrGivenGaze[eye] = m_eyeGaze[eye];

                // Populate the FOV for the focus view (when no eye tracking is used).
                const XrVector2f section{m_dcsvrUnit[eye].x * m_horizontalFovSection[0],
                                         m_dcsvrUnit[eye].y * m_verticalFovSection[0]};
                const XrVector2f min{std::clamp(m_eyeGaze[eye].x - section.x, -1.f, 1.f),
                                     std::clamp(m_eyeGaze[eye].y - section.y, -1.f, 1.f)};
                const XrVector2f max{std::clamp(m_eyeGaze[eye].x + section.x, -1.f, 1.f),
                                     std::clamp(m_eyeGaze[eye].y + section.y, -1.f, 1.f)};
                m_cachedEyeFov[eye + xr::StereoView::Count] =
                    xr::math::ComputeBoundingFov(m_cachedEyeFov[eye], min, max);
            }
        }

        // DCSVR focus place (0049): with a negative dcsvr_focus_distance each eye's focus lies where Quad Views 1.1.3 puts it:
        // moved on the view by the eye's place in the head's frame, the metres taken as NDC. 2.4 degrees outward in each eye
        // at 65.5 mm. In the unit both eyes share (0050): the same angle in both.
        XrVector2f dcsvrEyeShift(uint32_t eye) const {
            const XrVector3f& place = m_cachedEyePoses[eye].position;
            return m_dcsvrGaze.focusDistance < 0.f ? XrVector2f{m_dcsvrUnit[eye].x * place.x, m_dcsvrUnit[eye].y * place.y} : XrVector2f{};
        }

        // DCSVR uneven eyes (0050): the settings give the focus's size and offsets as shares of a view. With two views of
        // different sizes (a lens offset or FOV crop on one eye) a share of each eye's own is another angle in each: the
        // focus then had two sizes and, moved off centre, two directions. Both eyes take shares of the two views' mean.
        // m_dcsvrUnit: the mean over this eye's own half view, 1 exactly with even eyes.
        void dcsvrMeasureEyes() {
            XrVector2f size[xr::StereoView::Count];
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                const XrFovf& fov = m_cachedEyeFov[eye];
                size[eye] = {std::tan(fov.angleRight) - std::tan(fov.angleLeft), std::tan(fov.angleUp) - std::tan(fov.angleDown)};
            }
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                const XrVector2f unit{0.5f * (size[0].x + size[1].x) / size[eye].x, 0.5f * (size[0].y + size[1].y) / size[eye].y};
                m_dcsvrUnit[eye] = {std::isfinite(unit.x) && unit.x > 0.f ? unit.x : 1.f,
                                    std::isfinite(unit.y) && unit.y > 0.f ? unit.y : 1.f};
            }
        }

        // An offset of the settings (sideways outward, mirrored per eye; up) in this eye's NDC. DCSVR right eye's offset
        // (0051): dcsvr_right_horizontal_offset, when given, is the right eye's own sideways one, fixed and tracked.
        XrVector2f dcsvrOffset(uint32_t eye, float horizontal, float vertical) const {
            return {m_dcsvrUnit[eye].x * (eye == xr::StereoView::Left ? -horizontal : m_dcsvrRightHorizontalOffset.value_or(horizontal)),
                    m_dcsvrUnit[eye].y * vertical};
        }

        void cacheStereoView(XrSession session) {
            XrReferenceSpaceCreateInfo spaceCreateInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
            spaceCreateInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
            spaceCreateInfo.poseInReferenceSpace = Pose::Identity();

            XrSpace viewSpace;
            CHECK_XRCMD(OpenXrApi::xrCreateReferenceSpace(session, &spaceCreateInfo, &viewSpace));

            XrViewLocateInfo viewLocateInfo{XR_TYPE_VIEW_LOCATE_INFO};
            viewLocateInfo.space = viewSpace;
            viewLocateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;

            XrView view[xr::StereoView::Count]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            const auto dcsvrStart = std::chrono::steady_clock::now();
            while (true) {
                XrFrameState frameState{XR_TYPE_FRAME_STATE};
                CHECK_XRCMD(OpenXrApi::xrWaitFrame(session, nullptr, &frameState));
                CHECK_XRCMD(OpenXrApi::xrBeginFrame(session, nullptr));

                viewLocateInfo.displayTime = frameState.predictedDisplayTime;

                XrViewState viewState{XR_TYPE_VIEW_STATE};
                uint32_t count;
                CHECK_XRCMD(OpenXrApi::xrLocateViews(session, &viewLocateInfo, &viewState, 2, &count, view));
                // DCSVR eye views (0055): a headset nothing tracks yet (its base stations off, in its bag) held DCS here for
                // good. After two seconds its fields of view are enough, and xrLocateViews asks for the eyes' places. The
                // same time is given to a runtime whose first answer cannot be drawn.
                const bool located = viewState.viewStateFlags & (XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT);
                const bool usable = dcsvr::Usable(dcsvrArea(view[0].fov)) && dcsvr::Usable(dcsvrArea(view[1].fov));
                if (!located || !dcsvrIsPose(view[0].pose) || !dcsvrIsPose(view[1].pose)) {
                    view[0].pose = view[1].pose = Pose::Identity();
                    m_dcsvrMeasureTries = MeasureTries;
                } else {
                    m_dcsvrMeasureTries = 0;
                }
                if ((located && usable) || ((located || usable) && std::chrono::steady_clock::now() - dcsvrStart > 2s)) {
                    break;
                }
            }

            OpenXrApi::xrDestroySpace(viewSpace);

            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                m_cachedEyeFov[eye] = view[eye].fov;
                m_cachedEyePoses[eye] = view[eye].pose;

                TraceLoggingWrite(g_traceProvider,
                                  "CacheStereoView",
                                  TLArg(eye, "ViewIndex"),
                                  TLArg(xr::ToString(m_cachedEyePoses[eye]).c_str(), "Pose"),
                                  TLArg(xr::ToString(m_cachedEyeFov[eye]).c_str(), "Fov"));
            }
        }

        const std::string getXrPath(XrPath path) {
            if (path == XR_NULL_PATH) {
                return "";
            }

            char buf[XR_MAX_PATH_LENGTH];
            uint32_t count;
            CHECK_XRCMD(OpenXrApi::xrPathToString(GetXrInstance(), path, sizeof(buf), &count, buf));
            std::string str;
            str.assign(buf, count - 1);
            return str;
        }

        // DCSVR live settings (dcsvr_live.h): the live keys as the layer holds them now.
        // The gaze filter's settings, Far depth's curve and its key: as the last parse left them (the gaze belongs to
        // xrLocateViews' thread, the curve's parse state is not in the members).
        dcsvr::live::Values dcsvrLiveCurrent() const {
            dcsvr::live::Values values = m_dcsvrLiveLast;
            values.sharpen = m_sharpenFocusView;
            values.smoothing = m_smoothenFocusViewEdges;
            values.taper = m_dcsvrSharpenTaper;
            values.peripherySharpen = m_dcsvrPeripherySharpen;
            values.edgeRim = m_dcsvrEdgeRim;
            values.temporal = m_dcsvrTemporal.enabled;
            values.tauMs = m_dcsvrTemporal.tauMs;
            values.rampDeg = m_dcsvrTemporal.rampDeg;
            values.clip = m_dcsvrTemporal.clip;
            values.temporalSaccadeReset = m_dcsvrTemporal.saccadeReset;
            values.opaqueRamp = m_dcsvrOpaqueRamp;
            values.focusFadeIn = m_dcsvrFocusFadeIn;
            values.bandMatch = m_dcsvrBandMatch;
            values.bandMatchColor = m_dcsvrBandMatchColor;
            values.bandStats = m_dcsvrBandStats;
            return values;
        }

        // DCSVR live settings: once per frame in xrEndFrame, where the debug keys change the same values and before
        // anything of the frame reads them. Hands the file check to the thread pool at most once a second and applies
        // a finished reload, all live keys at once (a try-lock: never waits). A reload sets every live key to its file
        // value, also one the debug keys changed since.
        void dcsvrLiveTick() {
            if (!m_dcsvrLive) {
                return;
            }
            m_dcsvrLive->Tick(std::chrono::steady_clock::now());
            dcsvr::live::Result reload;
            if (!m_dcsvrLive->Take(reload)) {
                return;
            }
            const dcsvr::live::Values before = dcsvrLiveCurrent();
            const dcsvr::live::Values& values = reload.values;
            m_sharpenFocusView = values.sharpen;
            m_smoothenFocusViewEdges = values.smoothing;
            m_dcsvrSharpenTaper = values.taper;
            m_dcsvrPeripherySharpen = values.peripherySharpen;
            m_dcsvrEdgeRim = values.edgeRim;
            m_dcsvrTemporal.enabled = values.temporal;
            m_dcsvrTemporal.tauMs = values.tauMs;
            m_dcsvrTemporal.rampDeg = values.rampDeg;
            m_dcsvrTemporal.clip = values.clip;
            m_dcsvrTemporal.saccadeReset = values.temporalSaccadeReset;
            // 0034: the opaque focus's ramp, read by this thread's focus pass and submission from this frame on.
            m_dcsvrOpaqueRamp = values.opaqueRamp;
            // 0036: the focus fade-in, read by this thread's focus pass from this frame on (its line again).
            if (m_dcsvrFocusFadeIn != values.focusFadeIn) m_dcsvrFadeLogged = false;
            m_dcsvrFocusFadeIn = values.focusFadeIn;
            // 0037: the band match from the next frame; another mode (luminance / per channel) snaps the gain.
            m_dcsvrBandMatch = values.bandMatch;
            m_dcsvrBandStats = values.bandStats;
            if (m_dcsvrBandMatchColor != values.bandMatchColor) {
                m_dcsvrBandMatchColor = values.bandMatchColor;
                m_dcsvrBandSnap[0] = m_dcsvrBandSnap[1] = true;
            }
            if (before.temporal && !values.temporal) {
                // Periphery stability off: its history's memory goes back now; on again, it starts over.
                for (auto& history : m_dcsvrHistory) {
                    history = {};
                }
                m_dcsvrTemporalControl.Invalidate();
            }
            if (before.temporal != values.temporal || before.tauMs != values.tauMs || before.rampDeg != values.rampDeg ||
                before.clip != values.clip || before.temporalSaccadeReset != values.temporalSaccadeReset) {
                m_dcsvrTemporalLogged = false;  // its "on" line again, with the new values
            }
            // 0026: the gaze filter's settings go to xrLocateViews' thread, which takes them before its next frame
            // (dcsvrLiveGazeTake); the filter's state (speeds, a saccade in progress) stays.
            if (!dcsvr::live::SameGaze(before.gaze, values.gaze) || !(before.head == values.head)) {
                std::lock_guard lock(m_dcsvrGazeLiveMutex);
                m_dcsvrGazeLive = values.gaze;
                m_dcsvrHeadLive = values.head;
                m_dcsvrGazeLiveReady.store(true, std::memory_order_release);
            }
            // 0026: Far depth's curve, read by this thread's Far depth pass from the next frame (constant-buffer values;
            // the gain controller keeps its gain), and its "on" line again.
            if (!dcsvr::live::SameFarCurve(before, values)) {
                dcsvr::live::FarCurve<dcsvr::DisparitySettings, dcsvr::FarDepthPreset>(values, m_dcsvrFarDepth);
                m_dcsvrFarStepWidth = 0.f;
                m_dcsvrFarLogged = false;
            }
            // 0026: Far depth's key, polled by this thread; counted as held until released, so the press that set it in
            // DCS Control does not switch. Without a key the switch can no longer turn Far depth back on: on.
            if (before.farKeyVk != values.farKeyVk || before.farKeyMods != values.farKeyMods) {
                m_dcsvrFarKeyVk = values.farKeyVk;
                m_dcsvrFarKeyMods = values.farKeyMods;
                m_dcsvrFarKeyDown = m_dcsvrFarKeyVk != 0;
                if (!m_dcsvrFarKeyVk) {
                    m_dcsvrFarKeyOff = false;
                }
            }
            m_dcsvrLiveLast = values;
            const std::string changed = dcsvr::live::Changes(before, values);
            std::string ignored;
            for (const auto& name : reload.ignored) {
                ignored += (ignored.empty() ? "" : ", ") + name;
            }
            Log("DCSVR live settings: settings.cfg reloaded: %s%s%s\n",
                changed.empty() ? "no live key changed" : changed.c_str(),
                ignored.empty() ? "" : "; kept until the next start: ",
                ignored.c_str());
        }

        // DCSVR live settings (0026): on xrLocateViews' thread, before the gaze filter runs: a reload's gaze settings, if
        // one is waiting (an atomic read otherwise; a try-lock: busy, the next frame takes them).
        void dcsvrLiveGazeTake() {
            if (!m_dcsvrGazeLiveReady.load(std::memory_order_acquire)) {
                return;
            }
            std::unique_lock lock(m_dcsvrGazeLiveMutex, std::try_to_lock);
            if (!lock.owns_lock()) {
                return;
            }
            const bool moved = m_dcsvrGaze.focusDistance != m_dcsvrGazeLive.focusDistance;
            m_dcsvrGaze = m_dcsvrGazeLive;
            m_dcsvrHead = m_dcsvrHeadLive;
            // DCSVR focus place (0049): another dcsvr_focus_distance in flight places the fixed focus again, and the gaze
            // filter lets go of the old place.
            if (moved && !m_needComputeBaseFov) {
                dcsvrPlaceFocus();
                m_dcsvrFilter.PlaceChanged();
            }
            m_dcsvrGazeLiveReady.store(false, std::memory_order_relaxed);
        }

        void handleDebugKeys() {
            if (m_debugKeys) {
                bool log = false;

#define DEBUG_ACTION(label, key, action)                                                                               \
    static bool wasCtrl##label##Pressed = false;                                                                       \
    const bool isCtrl##label##Pressed = GetAsyncKeyState(VK_CONTROL) < 0 && GetAsyncKeyState(key) < 0;                 \
    if (!wasCtrl##label##Pressed && isCtrl##label##Pressed) {                                                          \
        log = true;                                                                                                    \
        action;                                                                                                        \
    }                                                                                                                  \
    wasCtrl##label##Pressed = isCtrl##label##Pressed;

                DEBUG_ACTION(SharpenLess, 'J', {
                    if (!GetAsyncKeyState(VK_SHIFT)) {
                        m_sharpenFocusView = std::clamp(m_sharpenFocusView + 0.1f, 0.f, 1.f);
                    } else {
                        m_horizontalFocusWideningMultiplier =
                            std::clamp(m_horizontalFocusWideningMultiplier + 0.05f, 0.f, 2.f);
                    }
                });
                DEBUG_ACTION(SharpenMore, 'U', {
                    if (!GetAsyncKeyState(VK_SHIFT)) {
                        m_sharpenFocusView = std::clamp(m_sharpenFocusView - 0.1f, 0.f, 1.f);
                    } else {
                        m_horizontalFocusWideningMultiplier =
                            std::clamp(m_horizontalFocusWideningMultiplier - 0.05f, 0.f, 2.f);
                    }
                });
                DEBUG_ACTION(ToggleSharpen, 'N', {
                    static float lastSharpenFocusView = m_sharpenFocusView;
                    if (m_sharpenFocusView) {
                        lastSharpenFocusView = m_sharpenFocusView;
                        m_sharpenFocusView = 0;
                    } else {
                        m_sharpenFocusView = lastSharpenFocusView;
                    }
                });
                DEBUG_ACTION(SmoothenThicknessLess, 'I', {
                    if (!GetAsyncKeyState(VK_SHIFT)) {
                        m_smoothenFocusViewEdges = std::clamp(m_smoothenFocusViewEdges + 0.01f, 0.f, 1.f);
                    } else {
                        m_verticalFocusWideningMultiplier =
                            std::clamp(m_verticalFocusWideningMultiplier + 0.05f, 0.f, 2.f);
                    }
                });
                DEBUG_ACTION(SmoothenThicknessMore, 'K', {
                    if (!GetAsyncKeyState(VK_SHIFT)) {
                        m_smoothenFocusViewEdges = std::clamp(m_smoothenFocusViewEdges - 0.01f, 0.f, 1.f);
                    } else {
                        m_verticalFocusWideningMultiplier =
                            std::clamp(m_verticalFocusWideningMultiplier - 0.05f, 0.f, 2.f);
                    }
                });
                DEBUG_ACTION(ToggleSmoothen, 'M', {
                    static float lastSmoothenFocusViewEdges = m_smoothenFocusViewEdges;
                    if (m_smoothenFocusViewEdges) {
                        lastSmoothenFocusViewEdges = m_smoothenFocusViewEdges;
                        m_smoothenFocusViewEdges = 0;
                    } else {
                        m_smoothenFocusViewEdges = lastSmoothenFocusViewEdges;
                    }
                });
                DEBUG_ACTION(VerticalFocusOffsetUp, 'O', {
                    if (!GetAsyncKeyState(VK_SHIFT)) {
                        m_verticalFocusOffset = std::clamp(m_verticalFocusOffset + 0.01f, -1.f, 1.f);
                    } else {
                        m_horizontalFocusOffset = std::clamp(m_horizontalFocusOffset + 0.01f, -1.f, 1.f);
                    }
                });
                DEBUG_ACTION(VerticalFocusOffsetDown, 'L', {
                    if (!GetAsyncKeyState(VK_SHIFT)) {
                        m_verticalFocusOffset = std::clamp(m_verticalFocusOffset - 0.01f, -1.f, 1.f);
                    } else {
                        m_horizontalFocusOffset = std::clamp(m_horizontalFocusOffset - 0.01f, -1.f, 1.f);
                    }
                });

                if (log) {
                    Log(fmt::format("sharpen_focus_view={:.1f}\n", m_sharpenFocusView));
                    Log(fmt::format("smoothen_focus_view_edges={:.2f}\n", m_smoothenFocusViewEdges));
                    Log(fmt::format("horizontal_focus_offset={:.2f}\n", m_horizontalFocusOffset));
                    Log(fmt::format("vertical_focus_offset={:.2f}\n", m_verticalFocusOffset));
                    Log(fmt::format("focus_horizontal_widening_multiplier={:.2f}\n",
                                    m_horizontalFocusWideningMultiplier));
                    Log(fmt::format("focus_vertical_widening_multiplier={:.2f}\n", m_verticalFocusWideningMultiplier));
                }
            }
        }

        const std::string& GetApplicationExecutableName() const {
            return m_applicationExecutableName;
        }

        void LoadConfiguration(const std::filesystem::path& configPath) {
            // Look in %LocalAppData% first, then fallback to your installation folder.
            Log(fmt::format("Trying to locate configuration file at '{}'...\n", dcsvr::paths::ForLog(configPath)));
            std::ifstream configFile;
            configFile.open(configPath);
            if (configFile.is_open()) {
                bool active = true;
                unsigned int lineNumber = 0;
                std::string line;
                while (std::getline(configFile, line)) {
                    lineNumber++;
                    active = ParseConfigurationStatement(line, lineNumber, active);
                }
                configFile.close();
            } else {
                Log("Not found\n");
            }
        }

        bool ParseConfigurationStatement(const std::string& line, unsigned int lineNumber, bool active) {
            try {
                if (line.empty()) {
                    return active;
                }

                // Handle comments.
                if ((line[0] == '/' && line.size() > 1 && line[1] == '/') || line[0] == '#') {
                    return active;
                }

                // Toggle active section.
                if (line[0] == '[' && line[line.size() - 1] == ']') {
                    if (line.substr(1, 4) == "app:") {
                        return GetApplicationName().find(line.substr(5, line.size() - 6)) != std::string::npos;
                    } else if (line.substr(1, 4) == "exe:") {
                        return GetApplicationExecutableName().find(line.substr(5, line.size() - 6)) !=
                               std::string::npos;
                    } else {
                        return m_runtimeName.find(line.substr(1, line.size() - 2)) != std::string::npos ||
                               m_systemName.find(line.substr(1, line.size() - 2)) != std::string::npos;
                    }
                }

                // Skip sections not for the current runtime.
                if (!active) {
                    return active;
                }

                const auto offset = line.find('=');
                if (offset != std::string::npos) {
                    const std::string name = line.substr(0, offset);
                    const std::string value = line.substr(offset + 1);

                    bool parsed = false;
                    if (name == "peripheral_multiplier") {
                        m_peripheralPixelDensity = std::max(0.1f, std::stof(value));
                        parsed = true;
                    } else if (name == "dcsvr_two_layers") {
                        const int dcsvrLayers = std::stoi(value);
                        m_dcsvrTwoLayers = dcsvrLayers == 2 ? 2 : dcsvrLayers != 0 ? 1 : 0;
                        parsed = true;
                    } else if (name == "dcsvr_two_layers_alpha") {
                        const int dcsvrAlpha = std::stoi(value);
                        m_dcsvrTwoLayersAlpha = dcsvrAlpha >= 1 && dcsvrAlpha <= 3 ? dcsvrAlpha : 0;
                        Log(fmt::format("DCSVR two layers: focus alpha {}\n",
                                        m_dcsvrTwoLayersAlpha == 3   ? "opaque focus (composed in the focus pass, alpha ramped over the fade band)"
                                        : m_dcsvrTwoLayersAlpha == 2 ? "premultiplied, sRGB swapchain"
                                        : m_dcsvrTwoLayersAlpha == 1 ? "premultiplied"
                                                                     : "unpremultiplied"));
                        parsed = true;
                    } else if (name == "dcsvr_two_layers_opaque_ramp") {
                        m_dcsvrOpaqueRamp = dcsvr::live::OpaqueRamp(std::stof(value));
                        Log(fmt::format("DCSVR two layers: opaque focus alpha ramp {}\n", dcsvr::live::OpaqueRampText(m_dcsvrOpaqueRamp)));
                        parsed = true;
                    } else if (name == "dcsvr_focus_fade_in") {
                        m_dcsvrFocusFadeIn = std::clamp(std::stof(value), 0.f, 3.f);
                        parsed = true;
                    } else if (name == "dcsvr_band_match") {
                        m_dcsvrBandMatch = std::clamp(std::stof(value), 0.f, 1.f);
                        parsed = true;
                    } else if (name == "dcsvr_band_match_color") {
                        m_dcsvrBandMatchColor = std::stoi(value) != 0;
                        parsed = true;
                    } else if (name == "dcsvr_band_stats") {
                        m_dcsvrBandStats = std::stoi(value) != 0;
                        parsed = true;
                    } else if (name == "stereo_output_multiplier") {
                        m_stereoOutputMultiplier = std::max(0.1f, std::stof(value));
                        parsed = true;
                    } else if (name == "focus_multiplier") {
                        m_focusPixelDensity = std::max(0.1f, std::stof(value));
                        parsed = true;
                    } else if (name == "horizontal_fixed_section") {
                        m_horizontalFovSection[0] = std::clamp(std::stof(value), 0.1f, 0.9f);
                        parsed = true;
                    } else if (name == "vertical_fixed_section") {
                        m_verticalFovSection[0] = std::clamp(std::stof(value), 0.1f, 0.9f);
                        parsed = true;
                    } else if (name == "horizontal_focus_section") {
                        m_horizontalFovSection[1] = std::clamp(std::stof(value), 0.1f, 0.9f);
                        parsed = true;
                    } else if (name == "vertical_focus_section") {
                        m_verticalFovSection[1] = std::clamp(std::stof(value), 0.1f, 0.9f);
                        parsed = true;
                    } else if (name == "horizontal_fixed_offset") {
                        m_horizontalFixedOffset = std::clamp(std::stof(value), -0.5f, 0.5f);
                        parsed = true;
                    } else if (name == "vertical_fixed_offset") {
                        m_verticalFixedOffset = std::clamp(std::stof(value), -0.5f, 0.5f);
                        parsed = true;
                    } else if (name == "dcsvr_right_horizontal_offset") {
                        m_dcsvrRightHorizontalOffset = std::clamp(std::stof(value), -0.5f, 0.5f);
                        parsed = true;
                    } else if (name == "horizontal_focus_offset") {
                        m_horizontalFocusOffset = std::clamp(std::stof(value), -0.5f, 0.5f);
                        parsed = true;
                    } else if (name == "vertical_focus_offset") {
                        m_verticalFocusOffset = std::clamp(std::stof(value), -0.5f, 0.5f);
                        parsed = true;
                    } else if (name == "horizontal_focus_widening_multiplier") {
                        m_horizontalFocusWideningMultiplier = std::clamp(std::stof(value), 0.f, 2.f);
                        parsed = true;
                    } else if (name == "vertical_focus_widening_multiplier") {
                        m_verticalFocusWideningMultiplier = std::clamp(std::stof(value), 0.f, 2.f);
                        parsed = true;
                    } else if (name == "focus_widening_deadzone") {
                        m_focusWideningDeadzone = std::clamp(std::stof(value), 0.f, 0.5f);
                        parsed = true;
                    } else if (name == "prefer_foveated_rendering") {
                        m_preferFoveatedRendering = std::stoi(value);
                        parsed = true;
                    } else if (name == "force_no_eye_tracking") {
                        m_forceNoEyeTracking = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_saccade_widening") {
                        m_dcsvrGaze.widening = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_saccade_speed") {
                        m_dcsvrGaze.speed = std::clamp(std::stof(value), 30.f, 1000.f);
                        parsed = true;
                    } else if (name == "dcsvr_saccade_lead_ms") {
                        m_dcsvrGaze.leadMs = std::clamp(std::stof(value), 0.f, 200.f);
                        parsed = true;
                    } else if (name == "dcsvr_saccade_max_extend") {
                        m_dcsvrGaze.maxExtend = std::clamp(std::stof(value), 0.f, 1.f);
                        parsed = true;
                    } else if (name == "dcsvr_saccade_hold_ms") {
                        m_dcsvrGaze.holdMs = std::clamp(std::stof(value), 0.f, 200.f);
                        parsed = true;
                    } else if (name == "dcsvr_saccade_end_speed") {
                        m_dcsvrGaze.endSpeed = std::clamp(std::stof(value), 10.f, 1000.f);
                        parsed = true;
                    } else if (name == "dcsvr_saccade_tail") {
                        m_dcsvrGaze.tail = std::stoi(value) != 0;
                        parsed = true;
                    } else if (name == "dcsvr_gaze_deadzone") {
                        m_dcsvrGaze.deadzoneDeg = std::clamp(std::stof(value), 0.f, 3.f);
                        parsed = true;
                    } else if (name == "dcsvr_lost_ease_ms") {
                        m_dcsvrGaze.lostEaseMs = std::clamp(std::stof(value), 0.f, 1000.f);
                        parsed = true;
                    } else if (name == "dcsvr_focus_distance") {
                        m_dcsvrGaze.focusDistance = dcsvr::FocusDistance(std::stof(value));
                        parsed = true;
                    } else if (name.rfind("dcsvr_head_", 0) == 0) {
                        parsed = dcsvr::live::ApplyKey(name, value, m_dcsvrLiveLast);
                        m_dcsvrHead = m_dcsvrLiveLast.head;
                    } else if (name == "dcsvr_gaze_glide_ms") {
                        m_dcsvrGaze.glideMs = std::clamp(std::stof(value), 0.f, 200.f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth") {
                        m_dcsvrFarDepth.enabled = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_preset") {
                        // subtle, default or strong (or 0-2): gamma and Z0 (docs/FAR_DEPTH.md section 1). An explicit
                        // dcsvr_far_depth_z0_m or dcsvr_far_depth_gamma keeps winning, whichever line comes first.
                        const std::string preset = dcsvrSettingWord(value);
                        if (preset == "subtle" || preset == "0") {
                            m_dcsvrFarDepth.ApplyPreset(dcsvr::FarDepthPreset::Subtle);
                        } else if (preset == "default" || preset == "1") {
                            m_dcsvrFarDepth.ApplyPreset(dcsvr::FarDepthPreset::Default);
                        } else if (preset == "strong" || preset == "2") {
                            m_dcsvrFarDepth.ApplyPreset(dcsvr::FarDepthPreset::Strong);
                        } else if (preset == "near" || preset == "3") {
                            m_dcsvrFarDepth.ApplyPreset(dcsvr::FarDepthPreset::Near);
                        } else {
                            throw std::invalid_argument(value);
                        }
                        if (m_dcsvrFarZ0Override > 0.f) {
                            m_dcsvrFarDepth.z0M = m_dcsvrFarZ0Override;
                        }
                        if (m_dcsvrFarGammaOverride > 0.f) {
                            m_dcsvrFarDepth.gamma = m_dcsvrFarGammaOverride;
                        }
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_world_ipd") {
                        // The Near preset's eye distance factor for the world (1 or less: the infinity-anchored curve).
                        m_dcsvrFarDepth.worldIpdScale = std::clamp(std::stof(value), 0.f, 2.f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_z0_m") {
                        m_dcsvrFarDepth.z0M = m_dcsvrFarZ0Override = std::clamp(std::stof(value), 5.f, 2000.f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_gamma") {
                        // Below 1, or the target disparity never rises above the natural one beyond Z0.
                        m_dcsvrFarDepth.gamma = m_dcsvrFarGammaOverride = std::clamp(std::stof(value), 0.05f, 0.95f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_fade_start_m") {
                        m_dcsvrFarDepth.fadeStartM = std::clamp(std::stof(value), 100.f, 100000.f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_fade_end_m") {
                        m_dcsvrFarDepth.fadeEndM = std::clamp(std::stof(value), 100.f, 200000.f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_max_arcmin") {
                        m_dcsvrFarDepth.maxArcmin = std::clamp(std::stof(value), 0.f, 10.f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_inner_deg") {
                        m_dcsvrFarDepth.innerDeg = std::clamp(std::stof(value), 0.f, 60.f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_outer_deg") {
                        m_dcsvrFarDepth.outerDeg = std::clamp(std::stof(value), 0.f, 90.f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_drift_per_s") {
                        m_dcsvrFarDepth.driftPerS = std::clamp(std::stof(value), 0.f, 1.f);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_gating") {
                        // gated: the gain drifts too slowly to be seen; immediate: live A/B only.
                        const std::string gating = dcsvrSettingWord(value);
                        if (gating == "gated" || gating == "1") {
                            m_dcsvrFarDepth.gated = true;
                        } else if (gating == "immediate" || gating == "0") {
                            m_dcsvrFarDepth.gated = false;
                        } else {
                            throw std::invalid_argument(value);
                        }
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_hold_frames") {
                        m_dcsvrFarDepth.holdFrames = std::clamp(std::stoi(value), 0, 8);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_allow_unmasked") {
                        // Live A/B only: depth without the engine's overlay coverage moves HUD symbology and glass.
                        m_dcsvrFarDepth.requireCoverage = !std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_coverage") {
                        // Live A/B only: 0 ignores the engine's pre-overlay copy (no CoverageMain).
                        m_dcsvrCoverageOn = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_toggle") {
                        // virtual-key:modifiers in decimal (1 Ctrl, 2 Alt, 4 Shift), 0:0 none.
                        const auto colon = value.find(':');
                        m_dcsvrFarKeyVk = std::clamp(std::stoi(value.substr(0, colon)), 0, 255);
                        m_dcsvrFarKeyMods = colon == std::string::npos ? 0 : std::clamp(std::stoi(value.substr(colon + 1)), 0, 7);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_coverage_dump") {
                        // Diagnostics: once, about 10 s after the coverage starts, the left eye's pre-overlay copy, the
                        // submitted focus image and the coverage mask as BMPs next to settings.cfg (one stall, logged).
                        m_dcsvrCoverageDump = m_dcsvrCoverageDumpSetting = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_coverage_sample") {
                        // Frames between two diagnostic samples of the coverage (0: none, and no automatic encoding).
                        m_dcsvrCoverageSampleFrames = std::clamp(std::stoi(value), 0, 100000);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_mode") {
                        // Only the fused composition is built into the layer; the compute fallback (WarpMain) stays in
                        // the offline test until the fused route is rejected live.
                        const std::string mode = dcsvrSettingWord(value);
                        if (mode != "fused" && mode != "0" && mode != "compute" && mode != "1") {
                            throw std::invalid_argument(value);
                        }
                        if (mode == "compute" || mode == "1") {
                            Log("DCSVR Far depth: the compute fallback is not built into this layer, the fused composition is used\n");
                        }
                        m_dcsvrFarDepth.mode = dcsvr::FarDepthMode::Fused;
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_debug") {
                        m_dcsvrFarDepth.debug = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_far_depth_debug_scale") {
                        m_dcsvrFarDepth.debugScale = std::clamp(std::stof(value), 1.f, 16.f);
                        parsed = true;
                    } else if (name == "dcsvr_temporal") {
                        m_dcsvrTemporal.enabled = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_temporal_tau_ms") {
                        m_dcsvrTemporal.tauMs = std::clamp(std::stof(value), 0.f, 200.f);
                        parsed = true;
                    } else if (name == "dcsvr_temporal_ramp_deg") {
                        m_dcsvrTemporal.rampDeg = std::clamp(std::stof(value), 1.f, 30.f);
                        parsed = true;
                    } else if (name == "dcsvr_temporal_clip") {
                        m_dcsvrTemporal.clip = std::clamp(std::stof(value), 0.25f, 4.f);
                        parsed = true;
                    } else if (name == "dcsvr_temporal_saccade_reset") {
                        m_dcsvrTemporal.saccadeReset = std::stoi(value) != 0;
                        parsed = true;
                    } else if (name == "dcsvr_temporal_debug") {
                        m_dcsvrTemporal.debug = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_edge_rim") {
                        m_dcsvrEdgeRim = dcsvr::live::EdgeRim(std::stof(value));
                        parsed = true;
                    } else if (name == "dcsvr_periphery_sharpen") {
                        m_dcsvrPeripherySharpen = std::clamp(std::stof(value), 0.f, 1.f);
                        parsed = true;
                    } else if (name == "dcsvr_shared_sharpening") {
                        m_dcsvrSharedSharpening = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_sharpen_taper") {
                        m_dcsvrSharpenTaper = std::stoi(value);
                        parsed = true;
                    } else if (name == "dcsvr_edge_match") {
                        m_dcsvrEdgeMatch = std::clamp(std::stof(value), 0.f, 1.f);
                        parsed = true;
                    } else if (name == "focus_view_shape") {
                        m_focusViewShape = std::clamp(std::stof(value), 0.f, 16.f);
                        parsed = true;
                    } else if (name == "smoothen_focus_view_edges") {
                        m_smoothenFocusViewEdges = std::clamp(std::stof(value), 0.f, 0.5f);
                        parsed = true;
                    } else if (name == "sharpen_focus_view") {
                        m_sharpenFocusView = std::clamp(std::stof(value), 0.f, 1.f);
                        parsed = true;
                    } else if (name == "turbo_mode") {
                        m_useTurboMode = std::stoi(value);
                        parsed = true;
                    } else if (name == "unadvertise") {
                        m_unadvertiseQuadViews = std::stoi(value);
                        parsed = true;
                    } else if (name == "debug_simulate_tracking") {
                        m_debugSimulateTracking = std::stoi(value);
                        parsed = true;
                    } else if (name == "debug_focus_view") {
                        m_debugFocusView = std::stoi(value);
                        parsed = true;
                    } else if (name == "debug_eye_gaze") {
                        m_debugEyeGaze = std::stoi(value);
                        parsed = true;
                    } else if (name == "debug_keys") {
                        m_debugKeys = std::stoi(value);
                        parsed = true;
                    } else {
                        Log("L%u: Unrecognized option\n", lineNumber);
                    }

                    if (parsed) {
                        LogText(fmt::format("  Found option '{}={}'\n", name, value));
                    }
                } else {
                    Log("L%u: Improperly formatted option\n", lineNumber);
                }
            } catch (...) {
                Log("L%u: Parsing error\n", lineNumber);
            }

            return active;
        }

        bool isSystemHandled(XrSystemId systemId) const {
            return systemId == m_systemId;
        }

        // DCSVR focus area (0054): the focus views as DCS gets them, kept for the frame's end.
        void dcsvrFocusHandOut(XrTime displayTime, const XrView* views) {
            if (!m_needFocusFovCorrectionQuirk) {
                return;
            }
            dcsvr::FocusArea area[xr::StereoView::Count];
            dcsvr::FocusTurn turn[xr::StereoView::Count];
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                const XrView& view = views[xr::StereoView::Count + eye];
                const XrQuaternionf& q = view.pose.orientation;
                area[eye] = {view.fov.angleLeft, view.fov.angleRight, view.fov.angleUp, view.fov.angleDown};
                turn[eye] = {q.x, q.y, q.z, q.w};
            }
            m_dcsvrFocusAreas.HandOut(displayTime, area, turn);
        }

        // The field of view each focus picture of this layer was drawn with, for everything that places one: DCS can hand
        // back another frame's (dcsvr_focus_area.h).
        void dcsvrFocusDrawn(const XrCompositionLayerProjection* proj, XrTime displayTime) {
            for (uint32_t eye = 0; eye < xr::StereoView::Count; eye++) {
                const XrCompositionLayerProjectionView& view = proj->views[xr::StereoView::Count + eye];
                m_dcsvrFocusFov[eye] = view.fov;
                if (m_needFocusFovCorrectionQuirk) {
                    const XrQuaternionf& q = view.pose.orientation;
                    const dcsvr::FocusArea drawn = m_dcsvrFocusAreas.Drawn(
                        displayTime, (int)eye, {view.fov.angleLeft, view.fov.angleRight, view.fov.angleUp, view.fov.angleDown}, {q.x, q.y, q.z, q.w});
                    m_dcsvrFocusFov[eye] = {drawn.left, drawn.right, drawn.up, drawn.down};
                }
            }
            char text[320];
            if (m_needFocusFovCorrectionQuirk && m_dcsvrFocusAreas.Report(std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count(), text)) {
                Log(fmt::format("{}\n", text));
            }
        }

        // DCSVR turbo (0053): the background wait for a frame. Under m_frameMutex, and only when no other xrWaitFrame is in
        // the runtime.
        void dcsvrTurboWait(XrSession session, uint64_t frame) {
            TraceLoggingWrite(g_traceProvider, "AsyncWaitStart", TLArg(frame, "Frame"));
            m_dcsvrRuntimeFrame = frame;
            {
                std::unique_lock lock(m_asyncWaitMutex);
                m_dcsvrTimeBefore = m_lastPredictedDisplayTime;
            }
            m_dcsvrTurboStuck = false;
            m_dcsvrTurboThread = std::make_shared<DcsvrTurboThread>();
            m_asyncWaitPromise = std::async(std::launch::async, [this, session, frame, own = m_dcsvrTurboThread] {
                TraceLocalActivity(local);

                XrFrameState frameState{XR_TYPE_FRAME_STATE};
                TraceLoggingWriteStart(local, "AsyncWaitFrame");
                const XrResult result = OpenXrApi::xrWaitFrame(session, nullptr, &frameState);
                std::unique_lock lock(own->mutex);
                if (own->left) {
                    return;
                }
                CHECK_XRCMD(result);
                TraceLoggingWriteStop(local,
                                      "AsyncWaitFrame",
                                      TLArg(!!frameState.shouldRender, "ShouldRender"),
                                      TLArg(frameState.predictedDisplayTime, "PredictedDisplayTime"),
                                      TLArg(frameState.predictedDisplayPeriod, "PredictedDisplayPeriod"));
                dcsvrPredicted(frame, frameState);
            });
        }

        // What the runtime said of a frame, and how many periods its frames are apart: the smaller of the last two steps, so
        // that one late frame does not count.
        void dcsvrPredicted(uint64_t frame, const XrFrameState& frameState) {
            std::unique_lock lock(m_asyncWaitMutex);
            const XrDuration period = frameState.predictedDisplayPeriod;
            const bool next = m_dcsvrPredictedFrame && frame == m_dcsvrPredictedFrame + 1 && period > 0;
            const XrDuration step =
                next ? std::max(XrDuration(1), (frameState.predictedDisplayTime - m_lastPredictedDisplayTime + period / 2) / period) : 1;
            m_dcsvrPeriods = std::min(step, std::exchange(m_dcsvrLastStep, step));
            m_dcsvrPredictedAt = std::chrono::steady_clock::now();
            m_dcsvrPredictedFrame = frame;
            m_lastPredictedDisplayTime = frameState.predictedDisplayTime;
            m_lastPredictedDisplayPeriod = frameState.predictedDisplayPeriod;
            m_lastShouldRender = frameState.shouldRender;
        }

        // What Turbo tells the application of a frame. While the runtime has not said it: the last frame it spoke of and as
        // many whole periods as its frames are apart (two at half the refresh rate), or as have passed since then.
        void dcsvrPredict(uint64_t frame, XrFrameState& frameState) {
            std::unique_lock lock(m_asyncWaitMutex);
            const XrDuration period = m_lastPredictedDisplayPeriod;
            XrDuration ahead = 0;
            if (frame > m_dcsvrPredictedFrame && period > 0) {
                const std::chrono::nanoseconds since = std::chrono::steady_clock::now() - m_dcsvrPredictedAt;
                ahead = std::max(XrDuration(frame - m_dcsvrPredictedFrame) * m_dcsvrPeriods, since.count() / period + 1);
            }
            frameState.predictedDisplayTime = m_lastPredictedDisplayTime + ahead * period;
            frameState.predictedDisplayPeriod = period;
            frameState.shouldRender = m_lastShouldRender ? XR_TRUE : XR_FALSE;
        }

        // Under m_frameMutex: Turbo's wait is over, or the headset software hangs in it. Five seconds for that, once: DCS
        // destroys its swapchains one by one, then the session, and must come to its end.
        bool dcsvrTurboSettled() {
            const bool over = m_asyncWaitPromise.wait_for(m_dcsvrTurboStuck ? 0s : 5s) == std::future_status::ready;
            m_dcsvrTurboStuck = !over;
            return over;
        }

        // The frame Turbo waits for ends with its session: no background wait stays, every count starts over.
        void dcsvrTurboReset(XrSession session) {
            std::unique_lock lock(m_frameMutex);
            if (m_asyncWaitPromise.valid()) {
                TraceLocalActivity(local);

                // The application left without this xrBeginFrame, and the runtime holds the wait until it comes.
                for (; m_dcsvrRealWaits; m_dcsvrRealWaits--) {
                    OpenXrApi::xrBeginFrame(session, nullptr);
                }
                TraceLoggingWriteStart(local, "TurboReset_AsyncWaitNow");
                const bool over = dcsvrTurboSettled();
                TraceLoggingWriteStop(local, "TurboReset_AsyncWaitNow", TLArg(over, "Over"));

                if (!over) {
                    // The thread is left in the headset software. It touches nothing here when it comes back, the DLL stays
                    // for it, and so does a reference to its future: the last one to go would wait for it after all.
                    {
                        std::unique_lock threadLock(m_dcsvrTurboThread->mutex);
                        m_dcsvrTurboThread->left = true;
                    }
                    new std::shared_future<void>(m_asyncWaitPromise);
                    HMODULE self{};
                    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                       reinterpret_cast<LPCWSTR>(&dcsvrBeepThread), &self);
                    Log("Turbo: the headset software did not return from xrWaitFrame, its thread is left behind\n");
                }
                m_asyncWaitPromise = {};
            }
            m_dcsvrPredictedFrame = m_dcsvrAppFrame = m_dcsvrRuntimeFrame = 0;
            m_dcsvrLastStep = m_dcsvrPeriods = 1;
            m_dcsvrRealWaits = 0;
            m_dcsvrBegun = m_dcsvrTurboNext = false;
        }

        bool isSessionHandled(XrSession session) const {
            return session == m_session;
        }

        enum Tracker {
            None = 0,
            SimulatedTracking,
            EyeTrackerFB,
            EyeGazeInteraction,
        };

        std::string m_applicationExecutableName;
        bool m_bypassApiLayer{false};
        bool m_useQuadViews{false};
        bool m_requestedFoveatedRendering{false};
        bool m_requestedDepthSubmission{false};
        bool m_requestedD3D11{false};
        // DCSVR eye tracker (0042): XR_EXT_eye_gaze_interaction / XR_FB_eye_tracking_social enabled on this instance;
        // the eye-gaze binding suggested once per instance; the gaze-read error logged once per session.
        bool m_dcsvrEyeGazeExtEnabled{false};
        bool m_dcsvrEyeTrackingFbExtEnabled{false};
        bool m_dcsvrEyeGazeBindingSuggested{false};
        bool m_dcsvrEyeGazeReadErrorLogged{false};
        std::string m_runtimeName;
        XrSystemId m_systemId{XR_NULL_SYSTEM_ID};
        std::string m_systemName;
        bool m_loggedResolution{false};
        Tracker m_trackerType{Tracker::None};

        float m_peripheralPixelDensity{0.5f};
        float m_focusPixelDensity{1.f};
        float m_stereoOutputMultiplier{0.f};
        // DCSVR two layers (dcsvr_two_layers): the periphery and the focus submitted as two projection layers instead
        // of one composed image. 1: one output swapchain per eye and layer; 2: one per layer, an array of two (slice 0
        // left, slice 1 right). Read at start only; 2 falls to 1 and 1 to 0 for the session if the runtime refuses a
        // swapchain.
        int m_dcsvrTwoLayers{0};
        bool m_dcsvrTwoLayerFrame{false};  // this frame goes out as two layers
        bool m_dcsvrComposedRefused{false};  // no composed swapchains this session (dcsvrComposedReady)
        // DCSVR two layers (dcsvr_two_layers_alpha): the focus layer's alpha convention. 0 colour not premultiplied
        // (SOURCE_ALPHA | UNPREMULTIPLIED, UNORM swapchain); 1 premultiplied on the encoded values (SOURCE_ALPHA alone,
        // UNORM); 2 the same bytes in an R8G8B8A8_UNORM_SRGB swapchain; 3 opaque focus (0024: no blend flags, the focus
        // pass writes the composed result over the whole focus rectangle, in the format of dcsvrFocusFormat). Read at
        // start only (it picks the swapchain).
        int m_dcsvrTwoLayersAlpha{0};
        // DCSVR opaque focus (0034, dcsvr_two_layers_opaque_ramp, live): the width of the focus layer's alpha ramp in the
        // focus radius (0.4: 0031's ramp at edge blend 0.2); 0: alpha 1 everywhere and no blend flags (0024).
        float m_dcsvrOpaqueRamp{0.4f};
        // 0036 (fovea temporal): dcsvr_focus_fade_in, rendered frames a newly covered border strip takes to full (0 off,
        // live); the focus fields of the last frames per eye; the display time of the frame being drawn.
        float m_dcsvrFocusFadeIn{0.f};
        dcsvr::FocusFadeHistory m_dcsvrFadeHistory;
        int64_t m_dcsvrFadeTime{0};
        bool m_dcsvrFadeLogged{false};
        // DCSVR band match (0037, dcsvr_bandmatch.h; two layers only, live): dcsvr_band_match the strength of the focus
        // gain (0 off), dcsvr_band_match_color per colour channel instead of the luminance, dcsvr_band_stats the
        // measurement and its log line without the gain. The state buffer holds both eyes (kBandStateStride each).
        float m_dcsvrBandMatch{0.f};
        bool m_dcsvrBandMatchColor{false};
        bool m_dcsvrBandStats{false};
        ComPtr<ID3D11ComputeShader> m_dcsvrBandCS;
        ComPtr<ID3D11Buffer> m_dcsvrBandConstants;
        ComPtr<ID3D11Buffer> m_dcsvrBandState;
        ComPtr<ID3D11UnorderedAccessView> m_dcsvrBandUav;
        ComPtr<ID3D11ShaderResourceView> m_dcsvrBandSrv;
        ComPtr<ID3D11Buffer> m_dcsvrBandStaging[3];
        uint64_t m_dcsvrBandFrames{0};
        uint32_t m_dcsvrBandCopies{0};  // which of the last frames were copied, the newest in bit 0
        uint32_t m_dcsvrBandSceneCuts{0};
        bool m_dcsvrBandSnap[2]{true, true};
        bool m_dcsvrBandWasOn{false};
        dcsvr::BandStats m_dcsvrBandStatsEye[2];
        std::chrono::steady_clock::time_point m_dcsvrBandStatsAt{};
        // The outputs of the eye being drawn ([0] periphery, [1] focus), set by xrEndFrame under the swapchains' lock.
        DcsvrOutSwapchain* m_dcsvrEyeOut[2]{};
        ComPtr<ID3D11Buffer> m_dcsvrTwoLayerConstants;
        ComPtr<ID3D11PixelShader> m_dcsvrTwoLayerPS;
        // [0] = non-foveated, [1] = foveated
        float m_horizontalFovSection[2]{0.5f, 0.35f};
        float m_verticalFovSection[2]{0.45f, 0.35f};
        float m_horizontalFocusOffset{0.f};
        float m_verticalFocusOffset{0.f};
        float m_horizontalFixedOffset{0.f};
        std::optional<float> m_dcsvrRightHorizontalOffset;  // DCSVR (0051): only with its key; else the mirrored one
        float m_verticalFixedOffset{0.f};
        float m_horizontalFocusWideningMultiplier{0.5f};
        float m_verticalFocusWideningMultiplier{0.2f};
        float m_focusWideningDeadzone{0.15f};
        bool m_preferFoveatedRendering{true};
        bool m_forceNoEyeTracking{false};
        float m_smoothenFocusViewEdges{0.2f};
        float m_focusViewShape{0.f};
        float m_dcsvrEdgeMatch{0.f};
        bool m_dcsvrSharpenTaper{false};
        // DCSVR one sharpened picture for both eyes (dcsvr_shared_sharpening=1; read at start, off without the key).
        bool m_dcsvrSharedSharpening{false};
        DcsvrSharpened m_dcsvrSharedSharp[2];  // the focus view, the periphery
        float m_dcsvrPeripherySharpen{0.f};
        // DCSVR periphery stability: settings, the gaze of each located display time, the per-frame decision, each
        // eye's history (two textures written in turn) and the pass.
        dcsvr::TemporalSettings m_dcsvrTemporal{};
        // DCSVR gaze export: the process's one gaze history, also read by DcsVr_QuadViewsGaze.
        dcsvr::GazeHistory& m_dcsvrGazeHistory{dcsvr::SharedGazeHistory()};
        dcsvr::TemporalController m_dcsvrTemporalControl;
        // DCSVR three views (dcsvr_threeviews.h): the fill pass and the left eye's source of this frame.
        dcsvr::ThreeViews m_dcsvrThreeViews;
        ComPtr<ID3D11ShaderResourceView> m_dcsvrThreeViewsLeft;
        bool m_dcsvrTemporalActive{false};
        bool m_dcsvrTemporalLogged{false};
        bool m_dcsvrTemporalNoMemoryLogged{false};
        std::chrono::steady_clock::time_point m_dcsvrTemporalStatsAt{};
        struct DcsvrHistory {
            ComPtr<ID3D11Texture2D> image[2];
            ComPtr<ID3D11ShaderResourceView> srv[2];
            ComPtr<ID3D11UnorderedAccessView> uav[2];
            int next{0};
            bool fresh{true};
            int64_t time{0};  // display time of the frame this history was last written for
        };
        DcsvrHistory m_dcsvrHistory[xr::StereoView::Count];
        ComPtr<ID3D11Buffer> m_dcsvrTemporalConstants;
        ComPtr<ID3D11ComputeShader> m_dcsvrTemporalCS;
        // DCSVR Far depth: the settings (dcsvr_far_depth*), the gain controller and this frame's decision, the jitter
        // centre of each eye, each eye's field (kept as the held field for a frame or two without depth), the views of
        // the engine's textures and the field pass. The engine's pushes land in dcsvr::SharedDepthImport().
        dcsvr::DisparitySettings m_dcsvrFarDepth{};
        float m_dcsvrFarZ0Override{0.f};  // an explicit Z0 or gamma wins over the preset, whichever line comes first
        float m_dcsvrFarGammaOverride{0.f};
        dcsvr::DisparityController m_dcsvrFarControl;
        dcsvr::DisparityDecision m_dcsvrFarDecision{};
        int m_dcsvrFarStep{1};  // dcsvr::FieldStep: depth texels per field texel
        float m_dcsvrFarStepWidth{0.f};  // the depth width it was chosen for; 0 = choose again
        dcsvr::JitterCentreEstimator m_dcsvrFarJitter[xr::StereoView::Count];
        XrTime m_dcsvrFarTime{0};
        bool m_dcsvrFarFrameWarp{false};  // this display time's fields are valid for both eyes
        bool m_dcsvrFarWarp{false};       // and the projection layer being composited uses them
        bool m_dcsvrFarLogged{false};
        bool m_dcsvrFarNoMemoryLogged{false};
        uint64_t m_dcsvrFarFrames{0};
        std::chrono::steady_clock::time_point m_dcsvrFarStatsAt{};
        DcsvrField m_dcsvrField[xr::StereoView::Count];
        std::vector<DcsvrDepthViews> m_dcsvrDepthViews;
        ComPtr<ID3D11Buffer> m_dcsvrFarConstants;
        ComPtr<ID3D11ComputeShader> m_dcsvrFieldCS;
        // DCSVR Far depth overlay coverage (CoverageMain): its pass and constants, and its diagnostics: the changed field
        // texels of both eyes, sampled every m_dcsvrCoverageSampleFrames frames into a staging buffer read 6 or more
        // frames later. Never every frame: any Map of the immediate context synchronises a threaded driver with DCS's
        // render thread, even with DO_NOT_WAIT.
        ComPtr<ID3D11ComputeShader> m_dcsvrCoverageCS;
        ComPtr<ID3D11Buffer> m_dcsvrCoverageConstants;
        ComPtr<ID3D11Buffer> m_dcsvrCoverageCount;
        ComPtr<ID3D11UnorderedAccessView> m_dcsvrCoverageCountUav;
        ComPtr<ID3D11Buffer> m_dcsvrCoverageStaging;
        uint64_t m_dcsvrCoverageStagingTexels{0};  // the field texels of both eyes behind the pending copy, 0 when none
        uint64_t m_dcsvrCoverageCopyFrame{0};      // m_dcsvrFarFrames when it was copied (or last tried)
        bool m_dcsvrCoverageOn{true};              // dcsvr_far_depth_coverage
        int m_dcsvrCoverageSampleFrames{45};       // dcsvr_far_depth_coverage_sample: frames between samples, 0 none
        // How the copy is read: 0 in the submitted image's view format (DCS's target holds the bytes CopyToHMDPass copies
        // into the swapchain: the same bytes then read alike, whatever the two formats say), 1 in the render target's
        // own view format (a CopyToHMDPass that converts). Samples with nearly the whole view changed, three in a row,
        // flip it: the wrong reading changes every pixel.
        uint32_t m_dcsvrCoverageEncoding{0};
        uint32_t m_dcsvrCoverageSuspectRun{0};
        uint32_t m_dcsvrCoverageFlips{0};
        bool m_dcsvrCoverageDump{false};  // dcsvr_far_depth_coverage_dump: one-shot BMPs of the left eye's inputs and mask
        bool m_dcsvrCoverageDumpSetting{false};
        uint64_t m_dcsvrCoverageDumpAt{450};  // m_dcsvrFarFrames from which it fires on a frame with coverage (the A/B key re-arms)
        bool m_dcsvrCoverageThisFrame{false};
        uint32_t m_dcsvrCoveragePercent{255};  // the last sample's share x 100, 255 unknown
        uint64_t m_dcsvrCoverageLastFrame{0};  // m_dcsvrFarFrames of the last frame with coverage
        // DCSVR Far depth's in-flight A/B switch (dcsvr_far_depth_toggle=virtual-key:modifiers, 1 Ctrl, 2 Alt, 4 Shift;
        // 0:0 none, the format of DCS Control's other in-flight keys): off shows the unwarped image at once, on brings the
        // full effect back at once (counted as a scene cut). The engine keeps exporting either way.
        int m_dcsvrFarKeyVk{0};
        int m_dcsvrFarKeyMods{0};
        dcsvr_flight_keys::Press m_dcsvrFarPress;
        bool m_dcsvrFarKeyOff{false};
        bool m_dcsvrFarKeyDown{false};

        // DCSVR submission log: the format and array size of every swapchain a submitted layer can name (the
        // application's and the layer's own), and the last logged description (one line per session and per change,
        // at most kDcsvrSubmitLogLines lines a session, so a layout that alternates never floods the log).
        std::mutex m_dcsvrSubmitMutex;
        std::unordered_map<XrSwapchain, std::pair<int64_t, uint32_t>> m_dcsvrSubmitFormats;
        std::string m_dcsvrSubmitLast;
        uint32_t m_dcsvrSubmitLines{0};
        std::vector<uint64_t> m_dcsvrSubmitSig;         // the last logged frame's signature
        std::vector<uint64_t> m_dcsvrSubmitSigScratch;  // this frame's, reused
        std::atomic<bool> m_dcsvrSubmitDone{false};     // the session's last line logged: no lock, no work
        static constexpr uint32_t kDcsvrSubmitLogLines = 16;
        std::chrono::steady_clock::time_point m_dcsvrFarKeyAt{};
        uint32_t m_dcsvrFarToggles{0};
        // The extended panel status (DcsVr_QuadViewsDisparityStatus2): frames warped and held in the last whole second.
        std::chrono::steady_clock::time_point m_dcsvrFarSecondAt{};
        uint32_t m_dcsvrFarWarpedCount{0}, m_dcsvrFarHeldCount{0}, m_dcsvrFarWarpedLast{0}, m_dcsvrFarHeldLast{0};
        struct {
            uint64_t frames{0};    // frames with both eyes' coverage built
            uint64_t measured{0};  // of them, read back
            double share{0.0};     // the sum of their covered shares (before the dilation)
            uint64_t suspect{0};   // read back above overlaySuspectShare
            uint64_t missing{0};   // frames whose coverage could not be built (no submitted image, another pixel grid)
        } m_dcsvrCoverageStats;
        bool m_dcsvrCoverageGridLogged{false};
        float m_sharpenFocusView{0.7f};
        bool m_useTurboMode{true};
        bool m_unadvertiseQuadViews{false};

        bool m_needComputeBaseFov{true};
        XrFovf m_cachedEyeFov[xr::QuadView::Count]{};
        XrPosef m_cachedEyePoses[xr::StereoView::Count]{};
        XrVector2f m_centerOfFov[xr::StereoView::Count]{};
        XrVector2f m_dcsvrUnit[xr::StereoView::Count]{{1.f, 1.f}, {1.f, 1.f}};  // DCSVR uneven eyes (dcsvrMeasureEyes)
        XrVector2f m_eyeGaze[xr::StereoView::Count]{};
        // DCSVR head-turn compensation (dcsvr_edge_gaze.h): the turns of the views, the gaze as the runtime's head sees it, and where
        // m_eyeGaze lies on the views the runtime gave (the same without a turn).
        dcsvr_edge_lead::Mapping m_dcsvrEdgeTurns;
        XrVector2f m_dcsvrGivenGaze[xr::StereoView::Count]{};
        // DCSVR eye views (0055): the ones above are xrLocateViews' own; xrEndFrame takes its frame's from the history.
        static constexpr uint32_t MeasureTries = 100;
        uint32_t m_dcsvrMeasureTries{0};  // xrLocateViews has yet to ask where the eyes are, at most this often
        uint32_t m_dcsvrViewLines{0};
        dcsvr::EyeViewHistory m_dcsvrEyeViews;
        dcsvr::EyeViews m_dcsvrFrameViews{};
        // DCSVR saccade: settings and state (native/quadviews/dcsvr_gaze.h).
        dcsvr::GazeSettings m_dcsvrGaze{};
        dcsvr::HeadSettings m_dcsvrHead{}, m_dcsvrHeadLive{};
        dcsvr::HeadFocus m_dcsvrHeadFocus{};
        dcsvr::GazeFilter m_dcsvrFilter;
        std::chrono::steady_clock::time_point m_dcsvrStatsAt{};

        XrExtent2Di m_fullFovResolution{};
        XrExtent2Di m_dcsvrRecommendedOutput{};  // the size the runtime asks for, both eyes' larger one
        int32_t m_dcsvrWidest{0};                // the widest image it takes
        // DCSVR edge rim (dcsvr_edge_rim.h): the key in degrees, the columns of this session's images, and this frame's answer.
        float m_dcsvrEdgeRim{0.f};
        dcsvr::rim::Pixels m_dcsvrRim[xr::StereoView::Count];
        bool m_dcsvrRimShown{false};
        std::atomic<bool> m_dcsvrFovFixed{false}, m_dcsvrHiddenEdges{false};
        dcsvr::rim::Painter m_dcsvrRimPainter;

        std::mutex m_swapchainsMutex;
        std::unordered_map<XrSwapchain, Swapchain> m_swapchains;

        std::mutex m_spacesMutex;
        std::set<XrSpace> m_gazeSpaces;

        XrSession m_session{XR_NULL_HANDLE};

        XrEyeTrackerFB m_eyeTrackerFB{XR_NULL_HANDLE};
        XrActionSet m_eyeTrackerActionSet{XR_NULL_HANDLE};
        XrAction m_eyeGazeAction{XR_NULL_HANDLE};
        XrSpace m_eyeSpace{XR_NULL_HANDLE};
        XrSpace m_viewSpace{XR_NULL_HANDLE};

        bool m_needPollEvent{true};
        bool m_needAttachActionSets{true};
        bool m_needSyncActions{true};
        uint64_t m_framesElapsed{0};

        ComPtr<ID3D11Device5> m_applicationDevice;
        ComPtr<ID3D11DeviceContext4> m_renderContext;
        ComPtr<ID3DDeviceContextState> m_layerContextState;
        ComPtr<ID3D11SamplerState> m_linearClampSampler;
        ComPtr<ID3D11RasterizerState> m_noDepthRasterizer;
        ComPtr<ID3D11Buffer> m_projectionVSConstants;
        ComPtr<ID3D11Buffer> m_projectionPSConstants;
        ComPtr<ID3D11VertexShader> m_projectionVS;
        ComPtr<ID3D11PixelShader> m_projectionPS;
        ComPtr<ID3D11Buffer> m_sharpeningCSConstants;
        ComPtr<ID3D11ComputeShader> m_sharpeningCS;
        // All of initializeCompositionResources done: a failure in the middle makes everything again on the next frame.
        bool m_dcsvrCompositionReady{false};
        bool m_dcsvrSharpenNoMemoryLogged{false};

        // Turbo mode.
        std::mutex m_frameMutex;
        XrTime m_waitedFrameTime{0};
        std::mutex m_asyncWaitMutex;  // the last prediction: the background wait writes it without m_frameMutex
        std::shared_future<void> m_asyncWaitPromise;
        // Turbo's background wait and the session it belongs to: left once the session is gone and the wait is not over.
        struct DcsvrTurboThread {
            std::mutex mutex;
            bool left{false};
        };
        std::shared_ptr<DcsvrTurboThread> m_dcsvrTurboThread;
        bool m_dcsvrTurboStuck{false};  // the wait has had its five seconds
        XrTime m_lastPredictedDisplayTime{0};
        XrTime m_lastPredictedDisplayPeriod{0};
        bool m_lastShouldRender{true};
        // DCSVR turbo (0053): of the last prediction, its frame, when it came and how many periods the frames are apart.
        uint64_t m_dcsvrPredictedFrame{0};
        std::chrono::steady_clock::time_point m_dcsvrPredictedAt{};
        XrDuration m_dcsvrLastStep{1};
        XrDuration m_dcsvrPeriods{1};
        // The session's frames, counted, under m_frameMutex.
        uint64_t m_dcsvrAppFrame{0};        // the last one the application waited for
        uint64_t m_dcsvrRuntimeFrame{0};    // the last one waited for in the runtime, by the application or in the background
        uint32_t m_dcsvrRealWaits{0};       // the application's waits in the runtime whose xrBeginFrame is to come
        bool m_dcsvrBegun{false};           // the frame to end next began in the runtime
        bool m_dcsvrTurboNext{false};       // Turbo starts at the application's next xrWaitFrame
        XrTime m_dcsvrTimeBefore{0};        // the runtime's display time of the frame before m_dcsvrRuntimeFrame

        bool m_needDeferredSwapchainReleaseQuirk{false};

        // FOV submission quirk. DCSVR focus area (0054): what DCS was given, and what it drew the layer at hand with.
        bool m_needFocusFovCorrectionQuirk{false};
        dcsvr::FocusAreas m_dcsvrFocusAreas;
        XrFovf m_dcsvrFocusFov[xr::StereoView::Count]{};

        bool m_isSupportedGraphicsApi{false};

        // For logging useful warnings when eye tracking is not usable.
        std::chrono::time_point<std::chrono::steady_clock> m_lastGoodEyeTrackingData{};
        std::optional<XrVector3f> m_lastGoodEyeGaze;
        bool m_loggedEyeTrackingWarning{false};

        bool m_debugFocusView{false};
        bool m_debugEyeGaze{false};
        bool m_debugSimulateTracking{false};
        bool m_debugKeys{false};
        // DCSVR live settings: the reloader of settings.cfg's post-process keys, and Quad Views' defaults for them.
        std::shared_ptr<dcsvr::live::Reloader> m_dcsvrLive;
        dcsvr::live::Values m_dcsvrLiveDefaults{};
        bool m_dcsvrLiveDefaultsTaken{false};
        // 0026: the last parse's values (xrEndFrame's thread), and the gaze settings handed to xrLocateViews' thread.
        dcsvr::live::Values m_dcsvrLiveLast{};
        std::mutex m_dcsvrGazeLiveMutex;
        dcsvr::GazeSettings m_dcsvrGazeLive{};
        std::atomic<bool> m_dcsvrGazeLiveReady{false};

        std::shared_ptr<general::ITimer> m_appFrameCpuTimer;
        std::shared_ptr<general::ITimer> m_appRenderCpuTimer;
        std::shared_ptr<graphics::IGraphicsTimer> m_appFrameGpuTimer[3];
        uint32_t m_appFrameGpuTimerIndex{0};

        uint64_t m_lastAppRenderCpuTime{0};
        uint64_t m_lastAppFrameGpuTime{0};
        std::deque<std::chrono::time_point<std::chrono::steady_clock>> m_frameTimes;

        std::shared_ptr<graphics::IGraphicsTimer> m_compositionTimer[3 * xr::StereoView::Count];
        uint32_t m_compositionTimerIndex{0};
    };

    // This method is required by the framework to instantiate your OpenXrApi implementation.
    OpenXrApi* GetInstance() {
        if (!g_instance) {
            g_instance = std::make_unique<OpenXrLayer>();
        }
        return g_instance.get();
    }

} // namespace openxr_api_layer

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH:
        TraceLoggingRegister(openxr_api_layer::log::g_traceProvider);
        break;

    case DLL_PROCESS_DETACH:
        TraceLoggingUnregister(openxr_api_layer::log::g_traceProvider);
        break;

    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
        break;
    }
    return TRUE;
}

// DCSVR gaze export: the gaze Quad Views used for a display time, for DCS Control's pupil shift layer (found with
// GetModuleHandle/GetProcAddress). Flags: 1 a sample, 2 a real gaze (not the fixed focus), 4 a saccade; left and right
// receive the one combined gaze as a unit vector in each eye's view frame, of the head as the runtime gave it (also while
// "Fast head-turn compensation" turns the views DCS draws). See dcsvr_perception.h.
// The periphery stability's state for DCS Control's in-headset panel (OFXR): see dcsvr::PeripheryStatus.
extern "C" __declspec(dllexport) uint64_t DcsVr_QuadViewsPeripheryStatus() noexcept {
    return dcsvr::PeripheryStatus().load(std::memory_order_relaxed);
}

// A scene cut the head pose does not show (another view or camera, a respawn): the periphery stability's next frame
// starts over. Callable from any thread; does nothing with periphery stability off.
extern "C" __declspec(dllexport) void DcsVr_QuadViewsTemporalReset() noexcept {
    dcsvr::SceneCuts().fetch_add(1u, std::memory_order_relaxed);
}

extern "C" __declspec(dllexport) void DcsVr_QuadViewsRecenter() noexcept {
    dcsvr::headRecenter.store(true, std::memory_order_relaxed);
}

// Whether head angle is on: the engine module's Lua hook asks before it reads DCS's input.
extern "C" __declspec(dllexport) int DcsVr_QuadViewsHeadFocusOn() noexcept {
    return dcsvr::headFocusOn.load(std::memory_order_relaxed) ? 1 : 0;
}

// noexcept, with nothing thrown across the C boundary (the history's mutex can throw): 0, no sample, instead.
extern "C" __declspec(dllexport) uint32_t DcsVr_QuadViewsGaze(int64_t displayTime, float left[3], float right[3]) noexcept {
    try {
        return dcsvr::ExportGaze(dcsvr::SharedGazeHistory().At(displayTime), left, right);
    } catch (...) {
        return 0u;
    }
}

// DCSVR Far depth: the engine module's depth of both focus views (native/quadviews/dcsvr_depth_export.h, the contract,
// and docs/FAR_DEPTH.md section 5). Resolved with GetModuleHandle + GetProcAddress. noexcept, with nothing thrown across
// the C boundary (the import's mutex can throw): the answer is then "rejected" or nothing. The checks, the render
// thread among them, are dcsvr::DepthImport's.
extern "C" __declspec(dllexport) uint32_t DcsVr_QuadViewsDepthApi() noexcept {
    // A volatile read: the linker's identical-code folding cannot merge it with another function returning 1, so the
    // export keeps its own address (a debugger or a symbol lookup then names it).
    static volatile uint32_t version = 1u;
    return version;
}

// Which HMD views the engine should copy: both focus views (0b1100) while a session runs with Far depth enabled, else 0
// (the engine then copies nothing and frees its copies). One atomic load.
extern "C" __declspec(dllexport) uint32_t DcsVr_QuadViewsDepthWanted() noexcept {
    return dcsvr::SharedDepthImport().Wanted();
}

// One view's depth, pushed on DCS's render thread right after the engine recorded its copy: 1 accepted (Quad Views
// holds a reference), else a DcsVrDepthPushResult code.
extern "C" __declspec(dllexport) uint32_t DcsVr_QuadViewsDepth(const DcsVrDepthView* view) noexcept {
    try {
        return dcsvr::SharedDepthImport().Push(view);
    } catch (...) {
        return DCSVR_DEPTH_PUSH_NULL_OR_SIZE;
    }
}

// The engine drops a generation (uninstall, device change): Quad Views releases its references to those textures.
extern "C" __declspec(dllexport) void DcsVr_QuadViewsDepthRelease(uint32_t generation) noexcept {
    try {
        dcsvr::SharedDepthImport().Release(generation);
    } catch (...) {
    }
}

// Far depth's state for DCS Control's in-headset panel (dcsvr::DisparityStatus): bit 0 on (enabled, an opaque layer),
// bit 1 warped, bit 2 the engine's depth valid, bit 3 held fields bridged the frame, bits 8-15 the gain x 255, bits
// 16-23 the last skip reason (dcsvr::DisparitySkip), bits 24-31 an update counter. "On": bit 0 with bit 2 or 3;
// "waiting for engine": bit 0 without bits 2 and 3; "off": bit 0 clear (also 0, before the first frame or disabled).
extern "C" __declspec(dllexport) uint32_t DcsVr_QuadViewsDisparityStatus() noexcept {
    return dcsvr::DisparityStatus().load(std::memory_order_relaxed);
}

// Far depth's extended state for the in-headset panel (dcsvr::DisparityStatusWord, the bit layout there): on, enabled,
// depth valid, held, switched off by the key, coverage this frame, the gain x 100, frames warped and held in the last
// second, the coverage share (255 unknown) and an update counter. 0 while Far depth is disabled or before its first frame.
extern "C" __declspec(dllexport) uint64_t DcsVr_QuadViewsDisparityStatus2() noexcept {
    return dcsvr::DisparityStatus2().load(std::memory_order_relaxed);
}
