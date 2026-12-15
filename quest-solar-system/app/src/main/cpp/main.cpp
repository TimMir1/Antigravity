#include <android/log.h>
#include <android_native_app_glue.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

#include "solar_system.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "SolarSystemAR", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "SolarSystemAR", __VA_ARGS__)

namespace {

struct SwapchainInfo {
    XrSwapchain handle = XR_NULL_HANDLE;
    int32_t width = 0;
    int32_t height = 0;
    std::vector<XrSwapchainImageOpenGLESKHR> images;
    std::vector<GLuint> fbos;
    std::vector<GLuint> depthBuffers;
};

struct AppState {
    bool resumed = false;
    ANativeWindow* window = nullptr;
};

void HandleAppCmd(struct android_app* app, int32_t cmd) {
    auto* state = static_cast<AppState*>(app->userData);
    switch (cmd) {
        case APP_CMD_RESUME: state->resumed = true; break;
        case APP_CMD_PAUSE: state->resumed = false; break;
        case APP_CMD_INIT_WINDOW: state->window = app->window; break;
        case APP_CMD_TERM_WINDOW: state->window = nullptr; break;
        default: break;
    }
}

void CreateProjectionMatrix(float* m, const XrFovf& fov, float nearZ, float farZ) {
    float tanLeft = std::tan(fov.angleLeft);
    float tanRight = std::tan(fov.angleRight);
    float tanDown = std::tan(fov.angleDown);
    float tanUp = std::tan(fov.angleUp);

    float tanWidth = tanRight - tanLeft;
    float tanHeight = tanUp - tanDown;

    std::memset(m, 0, 16 * sizeof(float));
    m[0] = 2.0f / tanWidth;
    m[5] = 2.0f / tanHeight;
    m[8] = (tanRight + tanLeft) / tanWidth;
    m[9] = (tanUp + tanDown) / tanHeight;
    m[10] = -(farZ + nearZ) / (farZ - nearZ);
    m[11] = -1.0f;
    m[14] = -(2.0f * farZ * nearZ) / (farZ - nearZ);
}

void CreateViewMatrix(float* m, const XrPosef& pose) {
    // Inverse of rigid transform (R^T, -R^T * t)
    float qx = pose.orientation.x, qy = pose.orientation.y, qz = pose.orientation.z, qw = pose.orientation.w;
    float r[16]{};
    r[0] = 1 - 2 * (qy * qy + qz * qz);
    r[1] = 2 * (qx * qy - qz * qw);
    r[2] = 2 * (qx * qz + qy * qw);

    r[4] = 2 * (qx * qy + qz * qw);
    r[5] = 1 - 2 * (qx * qx + qz * qz);
    r[6] = 2 * (qy * qz - qx * qw);

    r[8] = 2 * (qx * qz - qy * qw);
    r[9] = 2 * (qy * qz + qx * qw);
    r[10] = 1 - 2 * (qx * qx + qy * qy);
    r[15] = 1.0f;

    float tx = pose.position.x, ty = pose.position.y, tz = pose.position.z;
    r[12] = -(r[0] * tx + r[4] * ty + r[8] * tz);
    r[13] = -(r[1] * tx + r[5] * ty + r[9] * tz);
    r[14] = -(r[2] * tx + r[6] * ty + r[10] * tz);
    std::memcpy(m, r, sizeof(r));
}

void MulMat4(float* out, const float* a, const float* b) {
    float r[16];
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            r[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    std::memcpy(out, r, sizeof(r));
}

} // namespace

void android_main(struct android_app* app) {
    AppState appState{};
    app->userData = &appState;
    app->onAppCmd = HandleAppCmd;

    // Initialize OpenXR loader
    PFN_xrInitializeLoaderKHR xrInitializeLoaderKHR = nullptr;
    xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&xrInitializeLoaderKHR));
    if (xrInitializeLoaderKHR) {
        XrLoaderInitInfoAndroidKHR initInfo{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        initInfo.applicationVM = app->activity->vm;
        initInfo.applicationContext = app->activity->clazz;
        xrInitializeLoaderKHR(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&initInfo));
    }

    // Initialize EGL
    EGLDisplay eglDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(eglDisplay, nullptr, nullptr);
    const EGLint configAttribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24,
        EGL_NONE
    };
    EGLConfig eglConfig;
    EGLint numConfigs;
    eglChooseConfig(eglDisplay, configAttribs, &eglConfig, 1, &numConfigs);
    const EGLint ctxAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext eglContext = eglCreateContext(eglDisplay, eglConfig, EGL_NO_CONTEXT, ctxAttribs);
    const EGLint surfAttribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLSurface eglSurface = eglCreatePbufferSurface(eglDisplay, eglConfig, surfAttribs);
    eglMakeCurrent(eglDisplay, eglSurface, eglSurface, eglContext);

    // Create OpenXR Instance
    const char* extensions[] = {
        XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
        XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
        XR_FB_PASSTHROUGH_EXTENSION_NAME,
        XR_EXT_HAND_TRACKING_EXTENSION_NAME
    };

    XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    androidInfo.applicationVM = app->activity->vm;
    androidInfo.applicationActivity = app->activity->clazz;

    XrInstanceCreateInfo instInfo{XR_TYPE_INSTANCE_CREATE_INFO};
    instInfo.next = &androidInfo;
    std::strcpy(instInfo.applicationInfo.applicationName, "SolarSystemAR");
    instInfo.applicationInfo.applicationVersion = 1;
    std::strcpy(instInfo.applicationInfo.engineName, "AntigravityXR");
    instInfo.applicationInfo.engineVersion = 1;
    instInfo.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
    instInfo.enabledExtensionCount = sizeof(extensions) / sizeof(extensions[0]);
    instInfo.enabledExtensionNames = extensions;

    XrInstance instance = XR_NULL_HANDLE;
    if (XR_FAILED(xrCreateInstance(&instInfo, &instance))) {
        LOGE("Failed to create XrInstance");
        return;
    }

    XrSystemGetInfo sysInfo{XR_TYPE_SYSTEM_GET_INFO};
    sysInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId systemId = XR_NULL_SYSTEM_ID;
    xrGetSystem(instance, &sysInfo, &systemId);

    // Query OpenGL ES graphics requirements
    PFN_xrGetOpenGLESGraphicsRequirementsKHR pfnGetGlesReq = nullptr;
    xrGetInstanceProcAddr(instance, "xrGetOpenGLESGraphicsRequirementsKHR",
                          reinterpret_cast<PFN_xrVoidFunction*>(&pfnGetGlesReq));
    XrGraphicsRequirementsOpenGLESKHR glesReq{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    pfnGetGlesReq(instance, systemId, &glesReq);

    // Create Session
    XrGraphicsBindingOpenGLESAndroidKHR glesBinding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    glesBinding.display = eglDisplay;
    glesBinding.config = eglConfig;
    glesBinding.context = eglContext;

    XrSessionCreateInfo sessInfo{XR_TYPE_SESSION_CREATE_INFO};
    sessInfo.next = &glesBinding;
    sessInfo.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    xrCreateSession(instance, &sessInfo, &session);

    // Reference Space (Local Floor / Stage)
    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace = {{0, 0, 0, 1}, {0, 0, 0}};
    XrSpace appSpace = XR_NULL_HANDLE;
    xrCreateReferenceSpace(session, &spaceInfo, &appSpace);

    // Passthrough setup
    PFN_xrCreatePassthroughFB pfnCreatePassthrough = nullptr;
    PFN_xrPassthroughStartFB pfnPassthroughStart = nullptr;
    PFN_xrCreatePassthroughLayerFB pfnCreatePassthroughLayer = nullptr;
    PFN_xrPassthroughLayerResumeFB pfnPassthroughLayerResume = nullptr;
    xrGetInstanceProcAddr(instance, "xrCreatePassthroughFB", reinterpret_cast<PFN_xrVoidFunction*>(&pfnCreatePassthrough));
    xrGetInstanceProcAddr(instance, "xrPassthroughStartFB", reinterpret_cast<PFN_xrVoidFunction*>(&pfnPassthroughStart));
    xrGetInstanceProcAddr(instance, "xrCreatePassthroughLayerFB", reinterpret_cast<PFN_xrVoidFunction*>(&pfnCreatePassthroughLayer));
    xrGetInstanceProcAddr(instance, "xrPassthroughLayerResumeFB", reinterpret_cast<PFN_xrVoidFunction*>(&pfnPassthroughLayerResume));

    XrPassthroughFB passthrough = XR_NULL_HANDLE;
    XrPassthroughLayerFB passthroughLayer = XR_NULL_HANDLE;
    if (pfnCreatePassthrough && pfnCreatePassthroughLayer) {
        XrPassthroughCreateInfoFB ptci{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
        if (XR_SUCCEEDED(pfnCreatePassthrough(session, &ptci, &passthrough))) {
            pfnPassthroughStart(passthrough);
            XrPassthroughLayerCreateInfoFB lci{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
            lci.passthrough = passthrough;
            lci.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
            if (XR_SUCCEEDED(pfnCreatePassthroughLayer(session, &lci, &passthroughLayer))) {
                pfnPassthroughLayerResume(passthroughLayer);
            }
        }
    }

    // Hand Tracking setup
    PFN_xrCreateHandTrackerEXT pfnCreateHandTracker = nullptr;
    PFN_xrLocateHandJointsEXT pfnLocateHandJoints = nullptr;
    xrGetInstanceProcAddr(instance, "xrCreateHandTrackerEXT", reinterpret_cast<PFN_xrVoidFunction*>(&pfnCreateHandTracker));
    xrGetInstanceProcAddr(instance, "xrLocateHandJointsEXT", reinterpret_cast<PFN_xrVoidFunction*>(&pfnLocateHandJoints));

    std::array<XrHandTrackerEXT, 2> handTrackers{XR_NULL_HANDLE, XR_NULL_HANDLE};
    if (pfnCreateHandTracker) {
        for (int i = 0; i < 2; ++i) {
            XrHandTrackerCreateInfoEXT htci{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
            htci.hand = (i == 0) ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT;
            htci.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
            pfnCreateHandTracker(session, &htci, &handTrackers[i]);
        }
    }

    // Controller Actions
    XrActionSetCreateInfo asci{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(asci.actionSetName, "solar_actions");
    std::strcpy(asci.localizedActionSetName, "Solar Actions");
    XrActionSet actionSet = XR_NULL_HANDLE;
    xrCreateActionSet(instance, &asci, &actionSet);

    XrPath handPaths[2];
    xrStringToPath(instance, "/user/hand/left", &handPaths[0]);
    xrStringToPath(instance, "/user/hand/right", &handPaths[1]);

    auto createAction = [&](const char* name, XrActionType type, uint32_t count, XrPath* paths) {
        XrActionCreateInfo aci{XR_TYPE_ACTION_CREATE_INFO};
        aci.actionType = type;
        std::strcpy(aci.actionName, name);
        std::strcpy(aci.localizedActionName, name);
        aci.countSubactionPaths = count;
        aci.subactionPaths = paths;
        XrAction act = XR_NULL_HANDLE;
        xrCreateAction(actionSet, &aci, &act);
        return act;
    };

    XrAction poseAction = createAction("hand_pose", XR_ACTION_TYPE_POSE_INPUT, 2, handPaths);
    XrAction grabAction = createAction("grab", XR_ACTION_TYPE_FLOAT_INPUT, 2, handPaths);
    XrAction pauseAction = createAction("pause", XR_ACTION_TYPE_BOOLEAN_INPUT, 0, nullptr);
    XrAction speedAction = createAction("speed", XR_ACTION_TYPE_BOOLEAN_INPUT, 0, nullptr);

    XrPath oculusProfile;
    xrStringToPath(instance, "/interaction_profiles/oculus/touch_controller", &oculusProfile);
    auto toPath = [&](const char* s) {
        XrPath p;
        xrStringToPath(instance, s, &p);
        return p;
    };

    std::vector<XrActionSuggestedBinding> bindings = {
        {poseAction, toPath("/user/hand/left/input/aim/pose")},
        {poseAction, toPath("/user/hand/right/input/aim/pose")},
        {grabAction, toPath("/user/hand/left/input/squeeze/value")},
        {grabAction, toPath("/user/hand/right/input/squeeze/value")},
        {grabAction, toPath("/user/hand/left/input/trigger/value")},
        {grabAction, toPath("/user/hand/right/input/trigger/value")},
        {pauseAction, toPath("/user/hand/right/input/a/click")},
        {speedAction, toPath("/user/hand/right/input/b/click")},
    };
    XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested.interactionProfile = oculusProfile;
    suggested.suggestedBindings = bindings.data();
    suggested.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
    xrSuggestInteractionProfileBindings(instance, &suggested);

    XrSessionActionSetsAttachInfo attachInfo{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attachInfo.countActionSets = 1;
    attachInfo.actionSets = &actionSet;
    xrAttachSessionActionSets(session, &attachInfo);

    std::array<XrSpace, 2> handSpaces{XR_NULL_HANDLE, XR_NULL_HANDLE};
    for (int i = 0; i < 2; ++i) {
        XrActionSpaceCreateInfo spaceCi{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        spaceCi.action = poseAction;
        spaceCi.subactionPath = handPaths[i];
        spaceCi.poseInActionSpace = {{0, 0, 0, 1}, {0, 0, 0}};
        xrCreateActionSpace(session, &spaceCi, &handSpaces[i]);
    }

    // Views & Swapchains
    uint32_t viewCount = 0;
    xrEnumerateViewConfigurationViews(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &viewCount, nullptr);
    std::vector<XrViewConfigurationView> configViews(viewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    xrEnumerateViewConfigurationViews(instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, viewCount, &viewCount, configViews.data());

    std::vector<SwapchainInfo> swapchains(viewCount);
    for (uint32_t i = 0; i < viewCount; ++i) {
        XrSwapchainCreateInfo sci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sci.format = GL_RGBA8;
        sci.sampleCount = 1;
        sci.width = configViews[i].recommendedImageRectWidth;
        sci.height = configViews[i].recommendedImageRectHeight;
        sci.faceCount = 1;
        sci.arraySize = 1;
        sci.mipCount = 1;
        xrCreateSwapchain(session, &sci, &swapchains[i].handle);
        swapchains[i].width = sci.width;
        swapchains[i].height = sci.height;

        uint32_t imgCount = 0;
        xrEnumerateSwapchainImages(swapchains[i].handle, 0, &imgCount, nullptr);
        swapchains[i].images.resize(imgCount, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        xrEnumerateSwapchainImages(swapchains[i].handle, imgCount, &imgCount,
                                   reinterpret_cast<XrSwapchainImageBaseHeader*>(swapchains[i].images.data()));

        swapchains[i].fbos.resize(imgCount);
        swapchains[i].depthBuffers.resize(imgCount);
        glGenFramebuffers(imgCount, swapchains[i].fbos.data());
        glGenRenderbuffers(imgCount, swapchains[i].depthBuffers.data());
        for (uint32_t j = 0; j < imgCount; ++j) {
            glBindRenderbuffer(GL_RENDERBUFFER, swapchains[i].depthBuffers[j]);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, sci.width, sci.height);
            glBindFramebuffer(GL_FRAMEBUFFER, swapchains[i].fbos[j]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, swapchains[i].images[j].image, 0);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, swapchains[i].depthBuffers[j]);
        }
    }

    SolarSystem solar;
    solar.InitGL();

    bool sessionRunning = false;
    std::array<bool, 2> prevGrab{false, false};
    auto lastTime = std::chrono::steady_clock::now();

    while (app->destroyRequested == 0) {
        int events;
        struct android_poll_source* source;
        while (ALooper_pollAll(sessionRunning ? 0 : -1, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
            if (source) source->process(app, source);
        }

        // Poll OpenXR events
        XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(instance, &ev) == XR_SUCCESS) {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                auto* sc = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
                if (sc->state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo sbi{XR_TYPE_SESSION_BEGIN_INFO};
                    sbi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    xrBeginSession(session, &sbi);
                    sessionRunning = true;
                } else if (sc->state == XR_SESSION_STATE_STOPPING) {
                    xrEndSession(session);
                    sessionRunning = false;
                }
            }
            ev = {XR_TYPE_EVENT_DATA_BUFFER};
        }

        if (!sessionRunning) continue;

        XrFrameWaitInfo fwi{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState fs{XR_TYPE_FRAME_STATE};
        xrWaitFrame(session, &fwi, &fs);

        XrFrameBeginInfo fbi{XR_TYPE_FRAME_BEGIN_INFO};
        xrBeginFrame(session, &fbi);

        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - lastTime).count();
        lastTime = now;
        if (dt > 0.05f) dt = 0.05f;

        // Sync Actions
        XrActiveActionSet activeSet{actionSet, XR_NULL_PATH};
        XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
        syncInfo.countActiveActionSets = 1;
        syncInfo.activeActionSets = &activeSet;
        xrSyncActions(session, &syncInfo);

        std::array<HandInput, 2> hands{};
        for (int i = 0; i < 2; ++i) {
            XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
            xrLocateSpace(handSpaces[i], appSpace, fs.predictedDisplayTime, &loc);
            if ((loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0) {
                hands[i].active = true;
                hands[i].pos = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
                hands[i].rot = {loc.pose.orientation.x, loc.pose.orientation.y, loc.pose.orientation.z, loc.pose.orientation.w};
            }

            XrActionStateFloat grabState{XR_TYPE_ACTION_STATE_FLOAT};
            XrActionStateGetInfo getGrab{XR_TYPE_ACTION_STATE_GET_INFO};
            getGrab.action = grabAction;
            getGrab.subactionPath = handPaths[i];
            xrGetActionStateFloat(session, &getGrab, &grabState);
            bool pressed = grabState.currentState > 0.5f;

            // Hand tracking pinch fallback
            if (pfnLocateHandJoints && handTrackers[i] != XR_NULL_HANDLE) {
                XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT];
                XrHandJointLocationsEXT locs{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
                locs.jointCount = XR_HAND_JOINT_COUNT_EXT;
                locs.jointLocations = joints;
                XrHandJointsLocateInfoEXT locateInfo{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
                locateInfo.baseSpace = appSpace;
                locateInfo.time = fs.predictedDisplayTime;
                if (XR_SUCCEEDED(pfnLocateHandJoints(handTrackers[i], &locateInfo, &locs)) && locs.isActive) {
                    const auto& thumb = joints[XR_HAND_JOINT_THUMB_TIP_EXT].pose.position;
                    const auto& index = joints[XR_HAND_JOINT_INDEX_TIP_EXT].pose.position;
                    float dx = thumb.x - index.x, dy = thumb.y - index.y, dz = thumb.z - index.z;
                    float pinchDist = std::sqrt(dx * dx + dy * dy + dz * dz);
                    hands[i].active = true;
                    hands[i].pos = {index.x, index.y, index.z};
                    hands[i].rot = {
                        joints[XR_HAND_JOINT_PALM_EXT].pose.orientation.x,
                        joints[XR_HAND_JOINT_PALM_EXT].pose.orientation.y,
                        joints[XR_HAND_JOINT_PALM_EXT].pose.orientation.z,
                        joints[XR_HAND_JOINT_PALM_EXT].pose.orientation.w
                    };
                    if (pinchDist < 0.028f) pressed = true;
                }
            }

            hands[i].grabPressed = pressed;
            hands[i].grabJustPressed = pressed && !prevGrab[i];
            hands[i].grabJustReleased = !pressed && prevGrab[i];
            prevGrab[i] = pressed;
        }

        XrActionStateBoolean pauseState{XR_TYPE_ACTION_STATE_BOOLEAN};
        XrActionStateGetInfo getPause{XR_TYPE_ACTION_STATE_GET_INFO};
        getPause.action = pauseAction;
        xrGetActionStateBoolean(session, &getPause, &pauseState);
        bool togglePause = pauseState.changedSinceLastSync && pauseState.currentState;

        XrActionStateBoolean speedState{XR_TYPE_ACTION_STATE_BOOLEAN};
        XrActionStateGetInfo getSpeed{XR_TYPE_ACTION_STATE_GET_INFO};
        getSpeed.action = speedAction;
        xrGetActionStateBoolean(session, &getSpeed, &speedState);
        bool cycleSpeed = speedState.changedSinceLastSync && speedState.currentState;

        solar.Update(dt, hands, togglePause, cycleSpeed);

        // Locate Views
        XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
        vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        vli.displayTime = fs.predictedDisplayTime;
        vli.space = appSpace;
        XrViewState vs{XR_TYPE_VIEW_STATE};
        std::vector<XrView> views(viewCount, {XR_TYPE_VIEW});
        uint32_t locatedCount = 0;
        xrLocateViews(session, &vli, &vs, viewCount, &locatedCount, views.data());

        std::vector<XrCompositionLayerProjectionView> projViews(viewCount, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});
        if (fs.shouldRender) {
            for (uint32_t i = 0; i < viewCount; ++i) {
                uint32_t imgIdx = 0;
                XrSwapchainImageAcquireInfo acq{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                xrAcquireSwapchainImage(swapchains[i].handle, &acq, &imgIdx);
                XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                waitInfo.timeout = XR_INFINITE_DURATION;
                xrWaitSwapchainImage(swapchains[i].handle, &waitInfo);

                glBindFramebuffer(GL_FRAMEBUFFER, swapchains[i].fbos[imgIdx]);
                glViewport(0, 0, swapchains[i].width, swapchains[i].height);
                glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

                float proj[16], view[16], vp[16];
                CreateProjectionMatrix(proj, views[i].fov, 0.05f, 100.0f);
                CreateViewMatrix(view, views[i].pose);
                MulMat4(vp, proj, view);

                solar.Render(vp, hands);

                XrSwapchainImageReleaseInfo rel{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(swapchains[i].handle, &rel);

                projViews[i].pose = views[i].pose;
                projViews[i].fov = views[i].fov;
                projViews[i].subImage.swapchain = swapchains[i].handle;
                projViews[i].subImage.imageRect = {{0, 0}, {swapchains[i].width, swapchains[i].height}};
            }
        }

        std::vector<const XrCompositionLayerBaseHeader*> layers;
        XrCompositionLayerPassthroughFB ptLayer{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
        if (passthroughLayer != XR_NULL_HANDLE) {
            ptLayer.layerHandle = passthroughLayer;
            ptLayer.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            ptLayer.space = XR_NULL_HANDLE;
            layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&ptLayer));
        }

        XrCompositionLayerProjection projLayer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        if (fs.shouldRender) {
            projLayer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            projLayer.space = appSpace;
            projLayer.viewCount = viewCount;
            projLayer.views = projViews.data();
            layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projLayer));
        }

        XrFrameEndInfo fei{XR_TYPE_FRAME_END_INFO};
        fei.displayTime = fs.predictedDisplayTime;
        fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        fei.layerCount = static_cast<uint32_t>(layers.size());
        fei.layers = layers.data();
        xrEndFrame(session, &fei);
    }

    solar.ShutdownGL();
}
