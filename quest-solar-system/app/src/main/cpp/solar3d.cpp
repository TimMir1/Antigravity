#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES

#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "cosmos_data.h"

#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "SolarSystem3D", __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "SolarSystem3D", __VA_ARGS__)

#define CHECK_XR(x)                               \
  do {                                            \
    XrResult r_ = (x);                            \
    if (XR_FAILED(r_)) {                          \
      LOGE("OpenXR error %s -> %d", #x, (int)r_); \
      return false;                               \
    }                                             \
  } while (0)

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

typedef void (*PFN_glFramebufferTexture2DMultisampleEXT)(GLenum target, GLenum attachment, GLenum textarget,
                                                         GLuint texture, GLint level, GLsizei samples);
typedef void (*PFN_glRenderbufferStorageMultisampleEXT)(GLenum target, GLsizei samples, GLenum internalformat,
                                                        GLsizei width, GLsizei height);

namespace {

#include "motion.h"
// OpenXR & JNI globals
JNIEnv* gEnv = nullptr;
jobject gActivity = nullptr;
jmethodID gTexMethod = nullptr, gSoundMethod = nullptr, gPrefsMethod = nullptr;
jmethodID gLayoutMethod = nullptr, gSfxMethod = nullptr;

XrInstance gInstance = XR_NULL_HANDLE;
XrSession gSession = XR_NULL_HANDLE;
XrSpace gSpace = XR_NULL_HANDLE;
XrPassthroughFB gPassthrough = XR_NULL_HANDLE;
XrPassthroughLayerFB gPassthroughLayer = XR_NULL_HANDLE;
bool gHasHandTrackingExt = false;

#define DECL_PFN(f) PFN_##f f##Fn = nullptr
DECL_PFN(xrCreateHandTrackerEXT);
DECL_PFN(xrLocateHandJointsEXT);
DECL_PFN(xrDestroyHandTrackerEXT);
DECL_PFN(xrCreatePassthroughFB);
DECL_PFN(xrCreatePassthroughLayerFB);
DECL_PFN(xrDestroyPassthroughFB);
DECL_PFN(xrDestroyPassthroughLayerFB);
#define LOAD_PFN(f) xrGetInstanceProcAddr(gInstance, #f, (PFN_xrVoidFunction*)&f##Fn)

PFN_glFramebufferTexture2DMultisampleEXT glFramebufferTexture2DMultisampleEXTFn = nullptr;
PFN_glRenderbufferStorageMultisampleEXT glRenderbufferStorageMultisampleEXTFn = nullptr;
bool gUseMsaa = false;

XrPath toXrPath(const char* s) {
  XrPath p = XR_NULL_PATH;
  xrStringToPath(gInstance, s, &p);
  return p;
}

XrActionSet gActionSet = XR_NULL_HANDLE;
enum ActionId {
  kActAim,
  kActGrab,
  kActTrigger,
  kActPalm,
  kActPrimary,
  kActSecondary,
  kActStick,
  kActBuzz,
  kActCount
};
XrAction gActions[kActCount]{};

struct HandState {
  XrPath userPath = XR_NULL_PATH;
  XrSpace aimSpace = XR_NULL_HANDLE;
  XrSpace palmSpace = XR_NULL_HANDLE;
  XrHandTrackerEXT tracker = XR_NULL_HANDLE;
  GripState sysGrip;

  V pos{}, smoothPos{}, prevPos{}, vel{}, rayDir{};
  Q rot = kId, smoothRot = kId;
  XrVector2f stick{0, 0};

  bool hasJoints = false;
  V joints[XR_HAND_JOINT_COUNT_EXT]{};
  V pinchPos{}, indexTip{};
  float pinchAmount = 0.0f;
  float releaseGrace = 0.0f;

  bool active = false;
  bool smoothInit = false;
  bool pinchOrTriggerDown = false;
  bool justPressed = false;
  bool primaryClick = false;
  bool secondaryClick = false;
  bool fingerPokeLatch = false;

  float rayLen = 2.8f;
  int hoverBody = -1;
  int heldBody = -1;
  bool grabIsDirect = false;
  float grabRayDist = 0.6f;
  V grabAnchorHand{};
  V grabStartOffset{};
  Q grabStartHandRot = kId;
  Q grabStartBodyRot = kId;
} gHands[2];

float gTwoHandPlanetSpan = 0.0f;
float gTwoHandPlanetStartZoom = 1.0f;
int gTwoHandPlanetIdx = -1;

// View modes: 0 = 3D Orbits, 1 = Side-by-side True Scale Parade, 2 = Black Hole & 3D Galaxies
int gViewMode = 0;
int gInspectedIdx = -1;  // Planet summoned close-up right in front of user ("Крупно ко мне")

V gEye{}, gForward{0, 0, -1}, gDockPos{};
Q gFacing = kId, gDockRot = kId;
bool gDockInitialized = false;
bool gDockVisible = true;
Scene gScene;
SystemNav gNav;

bool gReady = false;
bool gPaused = false;
bool gPassthroughOn = true;
bool gShowLabels = true;
bool gShowOrbits = true;
bool gAutoReturn = true;
bool gSoundOn = true;

bool gPrevPalmGesture = false;

int gSelected = 3;  // Default highlight Earth so info & quick-summon work immediately!
int gSpeedIdx = 2;
float gClock = 0.0f;
float gIntroUntil = 0.0f;
float gTrackerRetryTimer = 0.0f;
float gGalaxyTime = 0.0f;
double gSimDays = 0.0;

const float kSpeedRates[5] = {1.0f / 86400.0f, 0.22f, 1.5f, 12.0f, 80.0f};
const char* kSpeedNames[5] = {"@Реальное время (1x)", "@Плавно  •  0,22 сут/с", "@Наглядно  •  1,5 сут/с",
                              "@Быстро  •  12 сут/с", "@Космо-турбо  •  80 сут/с"};

// 14 Ergonomic Console Buttons
constexpr int kConsoleBtnCount = 14;
const char* kConsoleBtnLabels[kConsoleBtnCount] = {
    "Орбиты 3D",      "Парад размеров",      "Чёрная дыра и Галактики",
    "◀  Пред. мир",   "Крупно ко мне",       "След. мир  ▶",
    "Режимы",         "Пауза / Пуск",        "Медленнее",
    "Быстрее",        "Комната AR / Космос", "Авто-возврат",
    "Орбиты и метки", "Сброс перед собой"};

void playSfx(int kind) {
  if (gSoundOn && gSfxMethod) gEnv->CallVoidMethod(gActivity, gSfxMethod, kind);
}

#include "gravity.h"
GravityLab lab;
V flightGoal{};
float flightRemaining = 0;
int activeItemCount() {
  if (gViewMode == 3) return lab.count;
  return (gViewMode == 2) ? kDeepCount : kBodyCount;
}

float itemRadius(int i) {
  if (gViewMode == 2) {
    return gDeepObjs[i].size * gDeepState[i].zoom * gScene.scale;
  }
  float base = (gViewMode == 1) ? gBodies[i].trueScaleRadius : gBodies[i].radius;
  return base * gBodies[i].zoom * gScene.scale;
}

V itemPos(int i) { return (gViewMode == 2) ? gDeepState[i].p : gBodies[i].p; }

V paradeLocalPos(int i) {
  // Clean ergonomic curved arc right in front of the user showing true relative proportions!
  const int order[kBodyCount] = {0, 1, 2, 3, 11, 4, 5, 6, 7, 8, 9, 10, 12};
  int rank = 0;
  for (int k = 0; k < kBodyCount; k++)
    if (order[k] == i) rank = k;
  float x = -0.92f + rank * 0.158f;
  if (i == 0) x = -1.16f;
  if (i == 6) x += 0.04f;
  if (i == 7) x += 0.09f;
  float z = -0.18f * cosf(x * 0.9f);
  return {x, 0.14f, z};
}

void placeDockInFront() {
  gDockPos = gEye + gForward * 0.62f - kUp * 0.35f;
  // Tilt dock 28 degrees upward toward the user's eyes like an ergonomic sci-fi desk console!
  gDockRot = gFacing * axisAngle(kRight, -28.0f * kPi / 180.0f);
  gDockInitialized = true;
}

void updateAllPositions() {
  if (gViewMode == 3) {
    for (int i = 0; i < lab.count; i++) {
      auto& b = gBodies[i];
      b.p = gScene.world(b.offset);
      b.hot = false;
    }
    return;
  }
  if (gViewMode == 2) {
    for (int i = 0; i < kDeepCount; i++) {
      V local = gDeepObjs[i].baseLocal + gDeepState[i].offset;
      gDeepState[i].p = gScene.world(local);
      gDeepState[i].hot = false;
    }
    return;
  }

  for (int i = 0; i < kBodyCount; i++) {
    V baseLocal = (gViewMode == 1) ? paradeLocalPos(i) : calcNaturalOrbit(gBodies[i], gSimDays);
    V local = baseLocal + gBodies[i].offset;
    if (i == 11 && gViewMode == 0 && gInspectedIdx != 11) {
      // Moon orbits Earth!
      gBodies[i].p = gBodies[3].p + gScene.turn * (local * (gScene.scale * gBodies[3].zoom));
    } else {
      gBodies[i].p = gScene.world(local);
    }
    gBodies[i].hot = false;
  }
}

void releaseAllGrabs() {
  gNav.active = false;
  gTwoHandPlanetIdx = -1;
  for (auto& h : gHands) {
    h.heldBody = -1;
    h.hoverBody = -1;
    h.rayLen = 2.8f;
  }
}

void resetScene() {
  releaseAllGrabs();
  gInspectedIdx = -1;
  gScene = {gEye + gForward * 1.38f - kUp * 0.22f, kId, 1.0f};
  placeDockInFront();
  for (auto& b : gBodies) {
    b.offset = {};
    b.userRot = kId;
    b.angVel = {};
    b.zoom = 1.0f;
  }
  for (auto& d : gDeepState) {
    d.offset = {};
    d.userRot = kId;
    d.angVel = {};
    d.zoom = 1.0f;
  }
  updateAllPositions();
}

#include "universe.h"
void summonSelectedCloseUp(bool toggleIfSame) {
  if (gViewMode == 3) return;
  int cnt = activeItemCount();
  if (gSelected < 0 || gSelected >= cnt) gSelected = (gViewMode == 2) ? 0 : 3;

  if (toggleIfSame && gInspectedIdx == gSelected) {
    if (!gAutoReturn) {
      if (gViewMode == 2) {
        gDeepState[gSelected].offset = {};
        gDeepState[gSelected].zoom = 1;
      } else {
        gBodies[gSelected].offset = {};
        gBodies[gSelected].zoom = 1;
      }
    }
    gInspectedIdx = -1;
    playSfx(2);
    return;
  }
  gInspectedIdx = gSelected;
  playSfx(1);
}

void selectBody(int idx, bool bringClose) {
  int cnt = activeItemCount();
  if (idx < 0) idx = cnt - 1;
  if (idx >= cnt) idx = 0;
  gSelected = idx;
  playSfx(1);

  if (bringClose || gInspectedIdx >= 0) {
    gInspectedIdx = gSelected;
  }
}

void savePrefs() {
  int bits = (gPassthroughOn ? 1 : 0) | (gShowLabels ? 2 : 0) | (gShowOrbits ? 4 : 0) |
             (gAutoReturn ? 8 : 0) | (gSoundOn ? 16 : 0);
  gEnv->CallIntMethod(gActivity, gPrefsMethod, bits);
}

// Ergonomic 3-row console button layout in dock-local space
void consoleBtnGeom(int i, V& localCenter, float& halfW, float& halfH) {
  if (i < 3) {
    // Row 0 (Top Mode Tabs): 3 buttons across
    localCenter = {(i - 1) * 0.235f, 0.105f, 0.0f};
    halfW = 0.110f;
    halfH = 0.028f;
  } else if (i < 7) {
    // Row 1 (Hero Planet Controls: Prev, Summon Close-up, Next, Voice): 4 buttons
    int c = i - 3;
    localCenter = {(c - 1.5f) * 0.178f, 0.032f, 0.0f};
    halfW = 0.083f;
    halfH = 0.030f;
  } else {
    // Row 2 & Row 3 (7 Quick Settings): 4 on row 2, 3 on row 3
    int c = i - 7;
    if (c < 4) {
      localCenter = {(c - 1.5f) * 0.178f, -0.040f, 0.0f};
      halfW = 0.083f;
      halfH = 0.026f;
    } else {
      localCenter = {(c - 5.0f) * 0.235f, -0.106f, 0.0f};
      halfW = 0.110f;
      halfH = 0.026f;
    }
  }
}

V consoleBtnWorldPos(int i) {
  V lc;
  float hw, hh;
  consoleBtnGeom(i, lc, hw, hh);
  return gDockPos + gDockRot * lc;
}

int hitConsoleRay(const HandState& h, float& hitDistOut) {
  if (!gDockVisible || !h.active) return -1;
  V p = inv(gDockRot) * (h.pos - gDockPos);
  V d = inv(gDockRot) * h.rayDir;
  if (d.z >= -0.02f || p.z < -0.02f) return -1;
  float t = -p.z / d.z;
  if (t < 0.02f || t > 2.4f) return -1;
  V hit = p + d * t;
  for (int i = 0; i < kConsoleBtnCount; i++) {
    V lc;
    float hw, hh;
    consoleBtnGeom(i, lc, hw, hh);
    if (fabsf(hit.x - lc.x) < hw && fabsf(hit.y - lc.y) < hh) {
      hitDistOut = t;
      return i;
    }
  }
  return -1;
}

int hitConsoleFingerPoke(const HandState& h) {
  if (!gDockVisible || !h.active || !h.hasJoints) return -1;
  V tip = inv(gDockRot) * (h.indexTip - gDockPos);
  if (fabsf(tip.z) > 0.034f) return -1;
  for (int i = 0; i < kConsoleBtnCount; i++) {
    V lc;
    float hw, hh;
    consoleBtnGeom(i, lc, hw, hh);
    if (fabsf(tip.x - lc.x) < hw && fabsf(tip.y - lc.y) < hh) {
      return i;
    }
  }
  return -1;
}

void executeConsoleButton(int idx) {
  playSfx(2);
  if (toolsOpen) {
    tool(idx);
    savePrefs();
    return;
  }
  if (idx < 3 || idx == 13) {
    stopTravel();
    quiz = false;
    releaseAllGrabs();
    if (gViewMode == 3) {
      gViewMode = 0;
      resetScene();
      gPaused = false;
    }
  }
  switch (idx) {
    case 0:  // Орбиты 3D
      gViewMode = 0;
      gInspectedIdx = -1;
      if (gSelected >= kBodyCount) gSelected = 3;
      break;
    case 1:  // Парад размеров
      gViewMode = 1;
      gInspectedIdx = -1;
      if (gSelected >= kBodyCount) gSelected = 3;
      break;
    case 2:  // Чёрная дыра и Галактики
      gViewMode = 2;
      gInspectedIdx = -1;
      gSelected = 0;

      break;
    case 3:  // Пред. мир
      selectBody(gSelected - 1, gInspectedIdx >= 0);
      break;
    case 4:  // Крупно ко мне / На орбиту
      summonSelectedCloseUp(true);
      break;
    case 5:  // След. мир
      selectBody(gSelected + 1, gInspectedIdx >= 0);
      break;
    case 6:
      toolsOpen = true;
      break;
    case 7:  // Пауза / Пуск
      gPaused = !gPaused;
      break;
    case 8:  // Медленнее
      if (gSpeedIdx > 0) gSpeedIdx--;
      break;
    case 9:  // Быстрее
      if (gSpeedIdx < 4) gSpeedIdx++;
      break;
    case 10:  // Комната AR / Космос
      if (gPassthroughLayer != XR_NULL_HANDLE) gPassthroughOn = !gPassthroughOn;
      break;
    case 11:  // Авто-возврат
      gAutoReturn = !gAutoReturn;
      break;
    case 12:  // Орбиты и метки
      if (gShowOrbits && gShowLabels) {
        gShowLabels = false;
      } else if (gShowOrbits) {
        gShowOrbits = false;
      } else {
        gShowOrbits = true;
        gShowLabels = true;
      }
      break;
    case 13:  // Сброс перед собой
      resetScene();
      break;
  }
  savePrefs();
}

void hapticPulse(const HandState& h, float amp = 0.36f, int64_t ns = 28000000) {
  if (!h.active || h.hasJoints) return;
  XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
  hi.action = gActions[kActBuzz];
  hi.subactionPath = h.userPath;
  XrHapticVibration vib{XR_TYPE_HAPTIC_VIBRATION};
  vib.duration = ns;
  vib.amplitude = amp;
  xrApplyHapticFeedback(gSession, &hi, (XrHapticBaseHeader*)&vib);
}

void tryCreateHandTrackers() {
  if (!gHasHandTrackingExt || !xrCreateHandTrackerEXTFn) return;
  for (int j = 0; j < 2; j++) {
    if (gHands[j].tracker == XR_NULL_HANDLE) {
      XrHandTrackerCreateInfoEXT t{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
      t.hand = j ? XR_HAND_RIGHT_EXT : XR_HAND_LEFT_EXT;
      t.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
      if (XR_SUCCEEDED(xrCreateHandTrackerEXTFn(gSession, &t, &gHands[j].tracker))) {
        LOGI("Hand tracker %d initialized", j);
      }
    }
  }
}

bool setupInput() {
  XrActionSetCreateInfo ai{XR_TYPE_ACTION_SET_CREATE_INFO};
  strcpy(ai.actionSetName, "solar3d_v3");
  strcpy(ai.localizedActionSetName, "Solar 3D Ultimate");
  CHECK_XR(xrCreateActionSet(gInstance, &ai, &gActionSet));

  XrPath users[2] = {toXrPath("/user/hand/left"), toXrPath("/user/hand/right")};
  const char* names[kActCount] = {"aim",     "grab",      "trigger", "palm_pose",
                                  "primary", "secondary", "stick",   "buzz"};
  XrActionType types[kActCount] = {XR_ACTION_TYPE_POSE_INPUT,     XR_ACTION_TYPE_FLOAT_INPUT,
                                   XR_ACTION_TYPE_FLOAT_INPUT,    XR_ACTION_TYPE_POSE_INPUT,
                                   XR_ACTION_TYPE_BOOLEAN_INPUT,  XR_ACTION_TYPE_BOOLEAN_INPUT,
                                   XR_ACTION_TYPE_VECTOR2F_INPUT, XR_ACTION_TYPE_VIBRATION_OUTPUT};

  XrActionSuggestedBinding binds[2 * kActCount];
  for (int i = 0; i < kActCount; i++) {
    XrActionCreateInfo ac{XR_TYPE_ACTION_CREATE_INFO};
    ac.actionType = types[i];
    ac.countSubactionPaths = 2;
    ac.subactionPaths = users;
    strcpy(ac.actionName, names[i]);
    strcpy(ac.localizedActionName, names[i]);
    CHECK_XR(xrCreateAction(gActionSet, &ac, &gActions[i]));
    for (int j = 0; j < 2; j++) {
      const char* suffix[] = {"input/aim/pose",
                              "input/squeeze/value",
                              "input/trigger/value",
                              "input/grip/pose",
                              j ? "input/a/click" : "input/x/click",
                              j ? "input/b/click" : "input/y/click",
                              "input/thumbstick",
                              "output/haptic"};
      char buf[128];
      snprintf(buf, sizeof(buf), "/user/hand/%s/%s", j ? "right" : "left", suffix[i]);
      binds[i * 2 + j] = {gActions[i], toXrPath(buf)};
    }
  }

  XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
  sb.interactionProfile = toXrPath("/interaction_profiles/oculus/touch_controller");
  sb.suggestedBindings = binds;
  sb.countSuggestedBindings = 2 * kActCount;
  CHECK_XR(xrSuggestInteractionProfileBindings(gInstance, &sb));

  XrSessionActionSetsAttachInfo att{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
  att.countActionSets = 1;
  att.actionSets = &gActionSet;
  CHECK_XR(xrAttachSessionActionSets(gSession, &att));

  if (gHasHandTrackingExt) {
    LOAD_PFN(xrCreateHandTrackerEXT);
    LOAD_PFN(xrLocateHandJointsEXT);
    LOAD_PFN(xrDestroyHandTrackerEXT);
  }

  for (int j = 0; j < 2; j++) {
    HandState& h = gHands[j];
    h.userPath = users[j];
    XrActionSpaceCreateInfo sci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    sci.action = gActions[kActAim];
    sci.poseInActionSpace.orientation = kId;
    sci.subactionPath = h.userPath;
    CHECK_XR(xrCreateActionSpace(gSession, &sci, &h.aimSpace));
    sci.action = gActions[kActPalm];
    CHECK_XR(xrCreateActionSpace(gSession, &sci, &h.palmSpace));
  }
  tryCreateHandTrackers();
  return true;
}

void pollHand(HandState& h, XrTime time, float dt) {
  XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
  gi.subactionPath = h.userPath;

  auto getFloat = [&](int id) {
    gi.action = gActions[id];
    XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT};
    xrGetActionStateFloat(gSession, &gi, &s);
    return s.isActive ? s.currentState : 0.0f;
  };
  auto getClick = [&](int id) {
    gi.action = gActions[id];
    XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
    xrGetActionStateBoolean(gSession, &gi, &s);
    return s.isActive && s.changedSinceLastSync && s.currentState;
  };

  h.primaryClick = getClick(kActPrimary);
  h.secondaryClick = getClick(kActSecondary);

  gi.action = gActions[kActStick];
  XrActionStateVector2f stickState{XR_TYPE_ACTION_STATE_VECTOR2F};
  xrGetActionStateVector2f(gSession, &gi, &stickState);
  h.stick = stickState.isActive ? stickState.currentState : XrVector2f{0, 0};

  constexpr XrSpaceLocationFlags kTracked =
      XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;

  XrSpaceLocation palmLoc{XR_TYPE_SPACE_LOCATION};
  gi.action = gActions[kActPalm];
  XrActionStatePose gripPose{XR_TYPE_ACTION_STATE_POSE};
  xrGetActionStatePose(gSession, &gi, &gripPose);
  bool gripValid = gripPose.isActive && XR_SUCCEEDED(xrLocateSpace(h.palmSpace, gSpace, time, &palmLoc)) &&
                   (palmLoc.locationFlags & kTracked) == kTracked;
  float squeezeVal = getFloat(kActGrab);
  bool gripDown = gripValid && squeezeVal > (h.sysGrip.down ? 0.35f : 0.58f);
  h.sysGrip = {palmLoc.pose.position, palmLoc.pose.orientation, gripDown};

  XrSpaceLocation aimLoc{XR_TYPE_SPACE_LOCATION};
  xrLocateSpace(h.aimSpace, gSpace, time, &aimLoc);
  gi.action = gActions[kActAim];
  XrActionStatePose aimPose{XR_TYPE_ACTION_STATE_POSE};
  xrGetActionStatePose(gSession, &gi, &aimPose);

  bool ctrlActive = aimPose.isActive && (aimLoc.locationFlags & kTracked) == kTracked;
  h.hasJoints = false;
  bool rawDown = false;
  V rawPos = h.pos;
  Q rawRot = h.rot;

  if (!ctrlActive && h.tracker != XR_NULL_HANDLE && xrLocateHandJointsEXTFn) {
    XrHandJointLocationEXT jlocs[XR_HAND_JOINT_COUNT_EXT]{};
    XrHandJointLocationsEXT out{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
    out.jointCount = XR_HAND_JOINT_COUNT_EXT;
    out.jointLocations = jlocs;
    XrHandJointsLocateInfoEXT li{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
    li.baseSpace = gSpace;
    li.time = time;
    if (XR_SUCCEEDED(xrLocateHandJointsEXTFn(h.tracker, &li, &out)) && out.isActive &&
        (jlocs[XR_HAND_JOINT_INDEX_TIP_EXT].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
        (jlocs[XR_HAND_JOINT_THUMB_TIP_EXT].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) {
      h.active = true;
      h.hasJoints = true;
      for (int k = 0; k < XR_HAND_JOINT_COUNT_EXT; k++) {
        h.joints[k] = jlocs[k].pose.position;
      }
      V idxTip = jlocs[XR_HAND_JOINT_INDEX_TIP_EXT].pose.position;
      V thmTip = jlocs[XR_HAND_JOINT_THUMB_TIP_EXT].pose.position;
      h.indexTip = idxTip;
      h.pinchPos = (idxTip + thmTip) * 0.5f;
      rawPos = h.pinchPos;
      rawRot = jlocs[XR_HAND_JOINT_PALM_EXT].pose.orientation;
      float pinchDist = len(idxTip - thmTip);
      h.pinchAmount = clampf((0.068f - pinchDist) / 0.044f, 0.0f, 1.0f);
      rawDown = pinchDist < (h.pinchOrTriggerDown ? 0.046f : 0.026f);
      h.sysGrip = {h.pinchPos, rawRot, false};
    } else {
      h.active = false;
    }
  } else if (ctrlActive) {
    h.active = true;
    rawPos = aimLoc.pose.position;
    rawRot = aimLoc.pose.orientation;
    h.indexTip = rawPos + (rawRot * kFront) * 0.045f;
    h.pinchPos = rawPos;
    float trig = getFloat(kActTrigger);
    float grabCombined = trig;
    h.pinchAmount = grabCombined;
    rawDown = grabCombined > (h.pinchOrTriggerDown ? 0.34f : 0.55f);
  } else {
    h.active = false;
  }

  // Anti-jitter velocity-adaptive hand smoothing + pinch release grace window!
  if (h.active) {
    if (!h.smoothInit) {
      h.smoothPos = rawPos;
      h.smoothRot = rawRot;
      h.prevPos = rawPos;
      h.smoothInit = true;
    } else {
      float speed = len(rawPos - h.smoothPos) / fmaxf(0.001f, dt);
      float rate = h.hasJoints ? (18.0f + clampf(speed * 24.0f, 0.0f, 32.0f)) : 55.0f;
      float alpha = 1.0f - expf(-dt * rate);
      h.smoothPos = h.smoothPos + (rawPos - h.smoothPos) * alpha;
      h.smoothRot = blendQ(h.smoothRot, rawRot, alpha);
    }
    h.vel = (dt > 1e-4f) ? (h.smoothPos - h.prevPos) * (1.0f / dt) : V{};
    if (len(h.vel) > 6.0f) h.vel = norm(h.vel) * 6.0f;
    h.prevPos = h.smoothPos;
    h.pos = h.smoothPos;
    h.rot = h.smoothRot;
    h.rayDir = h.hasJoints ? norm(h.pos - gEye + kUp * 0.14f) : (h.rot * kFront);
  } else {
    h.smoothInit = false;
    h.vel = {};
  }

  // 85ms pinch-release hysteresis in Hand Tracking prevents accidental drops!
  bool effectiveDown = rawDown;
  if (rawDown) {
    h.releaseGrace = h.hasJoints ? 0.085f : 0.02f;
  } else if (h.pinchOrTriggerDown && h.releaseGrace > 0.0f) {
    h.releaseGrace -= dt;
    effectiveDown = (h.releaseGrace > 0.0f);
  }

  h.justPressed = effectiveDown && !h.pinchOrTriggerDown;
  h.pinchOrTriggerDown = effectiveDown;
}

// Generous magnetic proximity check (even tiny Mercury/Moon/Comet gets at least 5cm grab halo!)
int findDirectTouchItem(V handPos, float extraReach) {
  int cnt = activeItemCount();
  int bestIdx = -1;
  float bestScore = 1e9f;
  for (int i = 0; i < cnt; i++) {
    float r = fmaxf(0.036f, itemRadius(i));
    float d = len(handPos - itemPos(i)) - r;
    if (d < extraReach && d < bestScore) {
      bestScore = d;
      bestIdx = i;
    }
  }
  return bestIdx;
}

// Smart magnetic ray assist: hits exact sphere OR snaps gently within 4.5-degree magnetic cone!
int findMagneticRayItem(V origin, V dir, float& distOut) {
  int cnt = activeItemCount();
  int bestExact = -1;
  float bestT = 30.0f;
  for (int i = 0; i < cnt; i++) {
    float r = fmaxf(0.032f, itemRadius(i) + 0.020f);
    float t = rayHitSphere(origin, dir, itemPos(i), r);
    if (t < bestT) {
      bestT = t;
      bestExact = i;
    }
  }
  if (bestExact >= 0) {
    distOut = bestT;
    return bestExact;
  }
  // Soft magnetic cone snap (cos 5.2 deg = 0.9958) so small moving planets are effortless to point at!
  int bestCone = -1;
  float bestCos = 0.9955f;
  float coneDist = 2.6f;
  for (int i = 0; i < cnt; i++) {
    V toObj = itemPos(i) - origin;
    float d = len(toObj);
    if (d < 0.08f || d > 5.0f) continue;
    float c = dot(toObj * (1.0f / d), dir);
    if (c > bestCos) {
      bestCos = c;
      bestCone = i;
      coneDist = d;
    }
  }
  if (bestCone >= 0) {
    distOut = coneDist;
  }
  return bestCone;
}

void keepOutside() {
  for (int i = 0; i < activeItemCount(); i++) {
    float& z = gViewMode == 2 ? gDeepState[i].zoom : gBodies[i].zoom;
    float r = itemRadius(i);
    if (r > 2.5f) z *= 2.5f / r;
    if (z > 1.01f || gInspectedIdx == i || r > .16f) {
      V& off = gViewMode == 2 ? gDeepState[i].offset : gBodies[i].offset;
      float factor =
          gScene.scale * ((gViewMode == 0 && i == 11 && gInspectedIdx != 11) ? gBodies[3].zoom : 1.f);
      off = off + inv(gScene.turn) * (exterior(itemPos(i), itemRadius(i), gEye, gForward) - itemPos(i)) *
                      (1 / factor);
    }
  }
  updateAllPositions();
}

void updateSimulation(XrTime time, float dt, Q headRot, bool focused) {
  gClock += dt;
  gTrackerRetryTimer += dt;
  if (gTrackerRetryTimer > 2.0f) {
    gTrackerRetryTimer = 0.0f;
    tryCreateHandTrackers();
  }

  V look = headRot * kFront;
  if (len({look.x, 0.0f, look.z}) > 0.02f) {
    gForward = norm({look.x, 0.0f, look.z});
  } else if (!gReady) {
    gForward = kFront;
  }
  gFacing = axisAngle(kUp, atan2f(-gForward.x, -gForward.z));

  if (!gReady) {
    stopTravel();
    if (gViewMode == 3) gViewMode = 0;
    resetScene();
    gReady = true;
    gIntroUntil = gClock + 10.0f;
  }

  if (!gPaused && focused) {
    gSimDays += (double)(dt * kSpeedRates[gSpeedIdx]);
    gGalaxyTime += dt * clampf(sqrtf(kSpeedRates[gSpeedIdx] / 0.22f), 0.15f, 4.0f);
  }

  if (gViewMode == 3 && !gPaused && focused)
    lab.evolve(dt * clampf(sqrtf(kSpeedRates[gSpeedIdx] / 1.5f), .03f, 2), gHands[0].heldBody,
               gHands[1].heldBody);
  // Integrate spin inertia, close-up summon ("Крупно ко мне"), and smooth return-to-orbit!
  int cnt = activeItemCount();
  for (int i = 0; i < cnt; i++) {
    bool isHeld = (gHands[0].heldBody == i) || (gHands[1].heldBody == i);
    V& offset = (gViewMode == 2) ? gDeepState[i].offset : gBodies[i].offset;
    Q& userRot = (gViewMode == 2) ? gDeepState[i].userRot : gBodies[i].userRot;
    V& angVel = (gViewMode == 2) ? gDeepState[i].angVel : gBodies[i].angVel;
    float& zoom = (gViewMode == 2) ? gDeepState[i].zoom : gBodies[i].zoom;

    float w = len(angVel);
    if (!isHeld && !gPaused && w > 0.001f) {
      userRot = axisAngle(angVel, w * dt) * userRot;
      angVel = angVel * expf(-dt * 1.55f);
    }

    if (!isHeld) {
      if (gInspectedIdx == i) {
        // Smoothly glide the summoned planet right in front of the user's chest at large globe scale!
        V desiredWorld = gEye + gForward * 0.56f - kUp * 0.05f;
        V baseLocal = (gViewMode == 2)
                          ? gDeepObjs[i].baseLocal
                          : ((gViewMode == 1) ? paradeLocalPos(i) : calcNaturalOrbit(gBodies[i], gSimDays));
        V desiredLocal = inv(gScene.turn) * ((desiredWorld - gScene.center) * (1.0f / gScene.scale));
        V targetOffset = desiredLocal - baseLocal;
        float baseR = (gViewMode == 2) ? gDeepObjs[i].size
                                       : ((gViewMode == 1) ? gBodies[i].trueScaleRadius : gBodies[i].radius);
        float targetZoom = clampf(0.19f / fmaxf(0.002f, baseR * gScene.scale), .1f, 48.f);
        float alpha = 1.0f - expf(-dt * 5.2f);
        offset = offset + (targetOffset - offset) * alpha;
        zoom += (targetZoom - zoom) * alpha;
      } else if (gAutoReturn && gViewMode != 3 && !flight && tour < 0) {
        float spring = 1.0f - expf(-dt * 2.8f);
        offset = (len(offset) > 0.0004f) ? (offset * (1.0f - spring)) : V{};
        zoom = (fabsf(zoom - 1.0f) > 0.002f) ? (zoom + (1.0f - zoom) * spring) : 1.0f;
      }
    }
  }

  if (!focused) {
    gEnv->CallVoidMethod(gActivity, gSoundMethod, 2.0f);
    releaseAllGrabs();
    for (auto& h : gHands) h.active = h.sysGrip.down = false;
    updateAllPositions();
    return;
  }

  XrActiveActionSet activeSet{gActionSet, XR_NULL_PATH};
  XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
  sync.countActiveActionSets = 1;
  sync.activeActionSets = &activeSet;
  if (xrSyncActions(gSession, &sync) != XR_SUCCESS) {
    releaseAllGrabs();
    return;
  }

  for (int j = 0; j < 2; j++) pollHand(gHands[j], time, dt);

  if (tour >= 0) {
    if (gHands[1].secondaryClick || gHands[0].secondaryClick ||
        (gHands[0].hasJoints && gHands[1].hasJoints && gHands[0].pinchOrTriggerDown &&
         gHands[1].pinchOrTriggerDown)) {
      stopTravel();
      gDockVisible = true;
      placeDockInFront();
      return;
    }
    if (gHands[1].primaryClick) gPaused = !gPaused;
    if (gHands[0].primaryClick || gHands[1].justPressed) stepTour(1);
    if (gHands[0].justPressed) stepTour(-1);
    if (!gPaused) stageTime += dt;
    return;
  }
  if (flight) {
    if (gHands[1].secondaryClick || gHands[0].secondaryClick ||
        (gHands[0].hasJoints && gHands[1].hasJoints && gHands[0].pinchOrTriggerDown &&
         gHands[1].pinchOrTriggerDown)) {
      stopTravel();
      gDockVisible = true;
      placeDockInFront();
      updateAllPositions();
      return;
    }
    auto l = gHands[0].stick, r = gHands[1].stick;
    auto dead = [](float x) { return fabsf(x) < .16f ? 0.f : x; };
    V move = (headRot * kFront) * dead(l.y) + (gFacing * kRight) * dead(l.x) + kUp * dead(r.y);
    if (len(move) > .01f) flightRemaining = 0;
    if (flightRemaining > 0) {
      float a = clampf(dt / flightRemaining, 0, 1);
      gScene.center = gScene.center + (flightGoal - gScene.center) * a;
      flightRemaining -= dt;
    } else
      gScene.center = gScene.center - move * (dt * .72f);
    if (dead(r.x) != 0) {
      Q q = axisAngle(kUp, dt * dead(r.x));
      gScene.center = gEye + q * (gScene.center - gEye);
      gScene.turn = q * gScene.turn;
    }
    updateAllPositions();
    for (int i = 0; i < activeItemCount(); i++) {
      V p = itemPos(i);
      V safe = exterior(p, itemRadius(i), gEye, gForward);
      gScene.center = gScene.center + (safe - p);
    }
    updateAllPositions();
    if (gHands[1].primaryClick) gPaused = !gPaused;
    return;
  }
  // Left upturned palm gesture OR Left Y button summons/toggles the ergonomic 3D console right in front!
  bool palmUp = gHands[0].hasJoints && gHands[0].active && dot(gHands[0].rot * V{0, -1, 0}, kUp) > 0.78f &&
                gHands[0].heldBody < 0;
  if (gHands[0].secondaryClick || (palmUp && !gPrevPalmGesture)) {
    playSfx(2);
    if (!gDockVisible) {
      gDockVisible = true;
      placeDockInFront();
    } else if (!wrist && len((gEye + gForward * 0.62f - kUp * 0.35f) - gDockPos) > 0.42f) {
      // If user turned or walked away, bring the console right in front of them!
      placeDockInFront();
    } else {
      gDockVisible = false;
    }
    gIntroUntil = 0.0f;
  }
  gPrevPalmGesture = palmUp;
  if (wrist && gDockVisible && gHands[0].active) {
    auto& left = gHands[0];
    V anchor = left.hasJoints ? left.joints[XR_HAND_JOINT_WRIST_EXT] : left.pos;
    V target = anchor + gFacing * V{.16f, .12f, -.15f};
    gDockPos = gDockPos + (target - gDockPos) * (1 - expf(-dt * 15));
    gDockRot = between(V{0, 0, 1}, norm(gEye - gDockPos));
  }

  // Quick ergonomic controller shortcuts:
  // Right A = Pause/Play | Right B = Summon/Return Close-Up ("Крупно ко мне") | Left X = Next Planet!
  if (gHands[1].primaryClick) {
    gPaused = !gPaused;
    playSfx(2);
  }
  if (gHands[1].secondaryClick) {
    if (quiz) {
      quiz = false;
      gDockVisible = true;
      placeDockInFront();
    } else if (gViewMode == 3) {
      resetScene();
      lab.start(false);
      gSelected = 0;
    } else
      summonSelectedCloseUp(true);
  }
  if (gHands[0].primaryClick && !quiz) {
    selectBody(gSelected + 1, gInspectedIdx >= 0);
  }

  // Ergonomic Thumbstick Controls (Left & Right sticks)!
  bool anyHeld = (gHands[0].heldBody >= 0) || (gHands[1].heldBody >= 0);
  XrVector2f lStick = gHands[0].stick;
  XrVector2f rStick = gHands[1].stick;

  if (!anyHeld) {
    // Left Stick: X = slide left/right, Y = adjust table height up/down!
    if (fabsf(lStick.x) > 0.15f || fabsf(lStick.y) > 0.15f) {
      V rightHorizontal = norm(cross(gForward, kUp));
      gScene.center =
          gScene.center + rightHorizontal * (lStick.x * dt * 0.85f) + kUp * (lStick.y * dt * 0.65f);
    }
    // Right Stick: Y = smooth system scale zoom, X = rotate whole Solar System around center!
    if (fabsf(rStick.y) > 0.15f) {
      gScene.scale = clampf(gScene.scale * (1.0f + rStick.y * dt * 1.15f), 0.22f, 4.2f);
    }
    if (fabsf(rStick.x) > 0.15f) {
      gScene.turn = axisAngle(kUp, -rStick.x * dt * 1.45f) * gScene.turn;
    }
  } else {
    // While holding a planet: Right Stick Y = Tractor-Beam pull closer / push away, X = spin planet!
    int heldIdx = (gHands[1].heldBody >= 0) ? gHands[1].heldBody : gHands[0].heldBody;
    HandState& holder = (gHands[1].heldBody >= 0) ? gHands[1] : gHands[0];
    if (fabsf(lStick.y) > .15f) {
      float& z = gViewMode == 2 ? gDeepState[heldIdx].zoom : gBodies[heldIdx].zoom;
      z = safeZoom(z * expf(1.7f * lStick.y * dt), itemRadius(heldIdx) / z);
    }
    if (!holder.grabIsDirect && fabsf(rStick.y) > 0.15f) {
      holder.grabRayDist = clampf(holder.grabRayDist - rStick.y * dt * 1.35f, 0.18f, 3.5f);
    }
    if (fabsf(rStick.x) > 0.15f) {
      Q& uRot = (gViewMode == 2) ? gDeepState[heldIdx].userRot : gBodies[heldIdx].userRot;
      holder.grabStartBodyRot = axisAngle(kUp, rStick.x * dt * 2.4f) * holder.grabStartBodyRot;
      uRot = axisAngle(kUp, rStick.x * dt * 2.4f) * uRot;
    }
  }

  updateAllPositions();

  // Two-hand whole-system grip (both controller Grips, OR both bare hands pinching empty air)
  bool bothCtrlGrips = gHands[0].sysGrip.down && gHands[1].sysGrip.down;
  bool bothHandEmptyPinch = gHands[0].hasJoints && gHands[1].hasJoints && gHands[0].pinchOrTriggerDown &&
                            gHands[1].pinchOrTriggerDown && gHands[0].heldBody < 0 &&
                            gHands[1].heldBody < 0 && findDirectTouchItem(gHands[0].pos, 0.07f) < 0 &&
                            findDirectTouchItem(gHands[1].pos, 0.07f) < 0;

  if (bothCtrlGrips || bothHandEmptyPinch) {
    gHands[0].heldBody = gHands[1].heldBody = -1;
    GripState g0 = bothHandEmptyPinch ? GripState{gHands[0].pos, gHands[0].rot, true} : gHands[0].sysGrip;
    GripState g1 = bothHandEmptyPinch ? GripState{gHands[1].pos, gHands[1].rot, true} : gHands[1].sysGrip;
    if (gNav.step(gScene, g0, g1, dt)) {
      hapticPulse(gHands[0], 0.4f);
      hapticPulse(gHands[1], 0.4f);
      gIntroUntil = 0.0f;
    }
    updateAllPositions();
    keepOutside();
    return;
  } else {
    gNav.active = false;
  }

  // Two-hand single-planet zoom!
  if (gHands[0].heldBody >= 0 && gHands[0].heldBody == gHands[1].heldBody) {
    int idx = gHands[0].heldBody;
    float span = fmaxf(0.03f, len(gHands[1].pos - gHands[0].pos));
    float& zoom = (gViewMode == 2) ? gDeepState[idx].zoom : gBodies[idx].zoom;
    if (gTwoHandPlanetIdx != idx) {
      gTwoHandPlanetIdx = idx;
      gTwoHandPlanetSpan = span;
      gTwoHandPlanetStartZoom = zoom;
    } else {
      zoom = safeZoom(gTwoHandPlanetStartZoom * (span / gTwoHandPlanetSpan), itemRadius(idx) / zoom);
    }
  } else {
    gTwoHandPlanetIdx = -1;
  }

  // Per-hand interaction: Console Poke/Click -> Held Item Move/Rotate -> Direct Touch-Spin -> Magnetic Grab!
  for (int hi = 0; hi < 2; hi++) {
    HandState& h = gHands[hi];
    HandState& other = gHands[1 - hi];
    h.hoverBody = -1;
    h.rayLen = 2.8f;

    if (!h.active) {
      h.heldBody = -1;
      h.fingerPokeLatch = false;
      continue;
    }

    // 0. Check Direct Physical Finger-Poke on the 3D Holographic Console!
    if (h.heldBody < 0) {
      int pokedBtn = hitConsoleFingerPoke(h);
      if (pokedBtn >= 0) {
        if (!h.fingerPokeLatch) {
          h.fingerPokeLatch = true;
          hapticPulse(h, 0.42f, 25000000);
          executeConsoleButton(pokedBtn);
          return;
        }
        continue;
      } else {
        h.fingerPokeLatch = false;
      }

      // Check Ray Click on 3D Holographic Console!
      float btnDist = 0.0f;
      int rayBtn = hitConsoleRay(h, btnDist);
      if (rayBtn >= 0) {
        h.rayLen = btnDist;
        if (h.justPressed) {
          hapticPulse(h, 0.42f, 25000000);
          executeConsoleButton(rayBtn);
          return;
        }
        continue;
      }
    }

    if (gViewMode == 3 && h.heldBody >= 0 && h.pinchOrTriggerDown) {
      V flick = inv(gScene.turn) * h.vel * (1 / gScene.scale);
      lab.v[h.heldBody] = lab.v[h.heldBody] * .55f + flick * .45f;
    }
    // Release check
    if (h.heldBody >= 0 && !h.pinchOrTriggerDown) {
      h.heldBody = -1;
    }

    // Update currently held planet / black hole / galaxy
    if (h.heldBody >= 0) {
      int idx = h.heldBody;
      V& offset = (gViewMode == 2) ? gDeepState[idx].offset : gBodies[idx].offset;
      Q& userRot = (gViewMode == 2) ? gDeepState[idx].userRot : gBodies[idx].userRot;
      bool& hot = (gViewMode == 2) ? gDeepState[idx].hot : gBodies[idx].hot;
      float parentZoom = (gViewMode == 0 && idx == 11) ? gBodies[3].zoom : 1.0f;
      float invScale = 1.0f / fmaxf(0.05f, gScene.scale * parentZoom);

      if (other.heldBody == idx) {
        if (hi == 0) {
          V midMove =
              ((gHands[0].pos - gHands[0].grabAnchorHand) + (gHands[1].pos - gHands[1].grabAnchorHand)) *
              0.5f;
          offset = h.grabStartOffset + inv(gScene.turn) * (midMove * invScale);
        }
      } else if (h.grabIsDirect) {
        V deltaWorld = h.pos - h.grabAnchorHand;
        offset = h.grabStartOffset + inv(gScene.turn) * (deltaWorld * invScale);
        Q deltaRot = inv(gScene.turn) * h.rot * inv(h.grabStartHandRot) * gScene.turn;
        userRot = deltaRot * h.grabStartBodyRot;
      } else {
        // Tractor-beam ray hold: swings naturally with your ray + Right Stick Y pulls it right to you!
        V targetWorld = h.pos + h.rayDir * h.grabRayDist;
        V baseLocal = (gViewMode == 2) ? gDeepObjs[idx].baseLocal
                                       : ((gViewMode == 1) ? paradeLocalPos(idx)
                                                           : calcNaturalOrbit(gBodies[idx], gSimDays));
        if (gViewMode == 3) baseLocal = {};
        V targetLocal = (gViewMode == 0 && idx == 11 && gInspectedIdx != 11)
                            ? inv(gScene.turn) * ((targetWorld - gBodies[3].p) * invScale)
                            : inv(gScene.turn) * ((targetWorld - gScene.center) * invScale);
        offset = offset + (targetLocal - baseLocal - offset) * (1.0f - expf(-dt * 18.0f));
        Q deltaRot = inv(gScene.turn) * h.rot * inv(h.grabStartHandRot) * gScene.turn;
        userRot = deltaRot * h.grabStartBodyRot;
      }
      updateAllPositions();
      V delta = exterior(itemPos(idx), itemRadius(idx), gEye, gForward) - itemPos(idx);
      offset = offset + inv(gScene.turn) * delta * invScale;
      hot = true;
      h.hoverBody = idx;
      h.rayLen = h.grabIsDirect ? 0.03f : fmaxf(0.05f, len(itemPos(idx) - h.pos));
      updateAllPositions();
      continue;
    }

    // 1. Direct 3D Touch / Brush-Spin / Near Pinch Grab!
    int nearIdx = findDirectTouchItem(h.indexTip, 0.075f);
    if (nearIdx < 0) nearIdx = findDirectTouchItem(h.pos, 0.085f);

    if (nearIdx >= 0) {
      V& offset = (gViewMode == 2) ? gDeepState[nearIdx].offset : gBodies[nearIdx].offset;
      Q& userRot = (gViewMode == 2) ? gDeepState[nearIdx].userRot : gBodies[nearIdx].userRot;
      V& angVel = (gViewMode == 2) ? gDeepState[nearIdx].angVel : gBodies[nearIdx].angVel;
      bool& hot = (gViewMode == 2) ? gDeepState[nearIdx].hot : gBodies[nearIdx].hot;
      V objP = itemPos(nearIdx);
      float r = itemRadius(nearIdx);

      hot = true;
      h.hoverBody = nearIdx;
      h.rayLen = fmaxf(0.02f, len(objP - h.pos));

      // Brush surface with finger -> real 3D globe angular momentum!
      if (!h.pinchOrTriggerDown && len(h.indexTip - objP) < r + 0.036f && len(h.vel) > 0.04f) {
        V localRadial = inv(gScene.turn) * norm(h.indexTip - objP);
        V localVel = inv(gScene.turn) * h.vel;
        V torque = cross(localRadial, localVel) * (1.20f / fmaxf(0.025f, r));
        if (len(torque) > 12.0f) torque = norm(torque) * 12.0f;
        angVel = angVel * 0.7f + torque * 0.3f;
        hapticPulse(h, 0.14f, 10000000);
      }

      if (h.justPressed) {
        gIntroUntil = 0.0f;
        if (gInspectedIdx == nearIdx) gInspectedIdx = -1;  // Hand takes direct control
        quizPick(nearIdx);
        if (gSelected != nearIdx) {
          gSelected = nearIdx;
          playSfx(1);
        }
        h.heldBody = nearIdx;
        h.grabIsDirect = true;
        h.grabAnchorHand = h.pos;
        h.grabStartOffset = offset;
        h.grabStartHandRot = h.rot;
        h.grabStartBodyRot = userRot;
        angVel = {};
        hapticPulse(h, 0.55f, 40000000);
        continue;
      }
    }

    // 2. Smart Magnetic Ray Hover & Tractor-Beam Grab!
    float hitDist = 2.8f;
    int rayIdx = findMagneticRayItem(h.pos, h.rayDir, hitDist);
    if (rayIdx >= 0) {
      V& offset = (gViewMode == 2) ? gDeepState[rayIdx].offset : gBodies[rayIdx].offset;
      Q& userRot = (gViewMode == 2) ? gDeepState[rayIdx].userRot : gBodies[rayIdx].userRot;
      V& angVel = (gViewMode == 2) ? gDeepState[rayIdx].angVel : gBodies[rayIdx].angVel;
      bool& hot = (gViewMode == 2) ? gDeepState[rayIdx].hot : gBodies[rayIdx].hot;

      hot = true;
      h.hoverBody = rayIdx;
      h.rayLen = hitDist;

      if (h.justPressed) {
        gIntroUntil = 0.0f;
        if (gInspectedIdx == rayIdx) gInspectedIdx = -1;
        quizPick(rayIdx);
        if (gSelected != rayIdx) {
          gSelected = rayIdx;
          playSfx(1);
        }
        h.heldBody = rayIdx;
        h.grabIsDirect = false;
        h.grabRayDist = len(itemPos(rayIdx) - h.pos);
        h.grabAnchorHand = h.pos;
        h.grabStartOffset = offset;
        h.grabStartHandRot = h.rot;
        h.grabStartBodyRot = userRot;
        angVel = {};
        hapticPulse(h, 0.45f, 32000000);
      }
    }
  }

  keepOutside();
  static int sAudioTick = 0;
  if (++sAudioTick % 12 == 0) {
    float pan = gSoundOn ? dot(norm(gScene.center - gEye), headRot * kRight) : 2.0f;
    gEnv->CallVoidMethod(gActivity, gSoundMethod, pan);
  }
}

// ============================================================================
// Photorealistic GLSL ES 3.0 Shaders with ACES HDR, Aurora, Dual Ring Shadows,
// Eclipse Umbra, Halley's Comet Dual Tails, 3D ISS & Black Hole Lensing
// ============================================================================

const char* kVS = R"(#version 300 es
precision highp float;
precision highp int;

layout(location = 0) in vec3 aStarPos;
layout(location = 1) in vec4 aStarTint;

uniform vec3 eye, pos, scale;
uniform vec4 view, rot, proj;
uniform int kind;
uniform float ecc, param;
uniform sampler2D lunarHeight;

out vec3 vNormal;
out vec3 vLocal;
out vec3 vWorld;
out vec2 vUv;

vec3 qrot(vec4 q, vec3 p) {
  return p + 2.0 * cross(q.xyz, cross(q.xyz, p) + q.w * p);
}

void main() {
  int i = gl_VertexID;
  // 128 x 64 ultra-smooth sphere mesh!
  vUv = vec2(float(i % 129) / 128.0, float(i / 129) / 64.0);
  float u = 6.2831853 * vUv.x;
  float v = 3.14159265 * vUv.y;
  vec3 p = vec3(-sin(u) * sin(v), cos(v), -cos(u) * sin(v));

  if(kind==304){
    vec2 grid=(vUv-.5)*36.;
    vec2 z=fract(grid*.31)-.5;
    float bowl=length(z);
    float height=.08*sin(grid.x*2.)*cos(grid.y*1.42)+.06*sin(grid.x+grid.y*3.);
    height+=.14*exp(-48.*abs(bowl-.32))-.22*(1.-smoothstep(.0,.32,bowl));
    p=vec3(grid.x,height-dot(grid,grid)*.009,grid.y);
  }else if(kind==301){
    float j=float(i);
    float r=1.15+1.21*fract(j*.618034);
    float a=j*2.39996+param*.54/pow(r,1.5);
    p=vec3(cos(a)*r,.014*sin(j*77.1),sin(a)*r);
    vUv=vec2((r-1.15)/1.21,.5);
  }else if(kind==302){
    float j=float(i/128),f=float(i%128)/127.;
    float h=sin(f*3.141593)*(.09+.12*sin(j*3.4+param*.63)*.5);
    float a=j*2.4+.22*f;
    p=normalize(vec3(cos(a),.75*sin(j*7.13)+.14*f,sin(a)))*(1.+h);
    vUv=vec2(f,j);
  }else if (kind == 100) {
    // Saturn / Uranus 3D ring disc
    float rIn = param > 0.1 ? param : 1.15;
    float rOut = param > 1.3 ? 1.84 : 2.36;
    p = vec3(cos(u), 0.0, sin(u)) * mix(rIn, rOut, vUv.y);
  } else if (kind == 110 || kind == 140 || kind == 210 || kind == 280) {
    // Quad billboard (UI, Solar Corona, Reticle, Black Hole Lensing Volume)
    vUv = vec2(float(i % 2), float(i / 2));
    p = vec3(vUv.x - 0.5, 0.5 - vUv.y, 0.0);
  } else if (kind == 120) {
    // Keplerian ellipse + wake
    u = float(i) * (6.2831853 / 192.0);
    vUv = vec2(u, 0.0);
    p = vec3(cos(u) - ecc, 0.0, -sin(u) * sqrt(max(0.01, 1.0 - ecc * ecc)));
  } else if (kind == 130) {
    // Line segment
    p = vec3(float(i));
  } else if (kind == 160) {
    // Main Asteroid Belt (1600 rocky bodies)
    float j = float(i);
    float r = 0.90 + 0.18 * fract(j * 0.381966);
    float ang = j * 1.7113;
    float y = 0.055 * sin(j * 9.173) * fract(j * 0.618);
    p = vec3(cos(ang) * r, y, sin(ang) * r);
  } else if (kind == 290) {
    // Kuiper Belt (1200 outer icy bodies beyond Neptune!)
    float j = float(i);
    float r = 2.55 + 0.42 * fract(j * 0.27639);
    float ang = j * 2.39996;
    float y = 0.14 * sin(j * 7.31) * fract(j * 0.4142);
    p = vec3(cos(ang) * r, y, sin(ang) * r);
  } else if (kind == 260) {
    // Comet 3D volumetric tail cone extending along +Z in comet-tail frame
    float lenT = vUv.y;
    float spread = (0.08 + 0.92 * pow(lenT, 0.85)) * (param > 0.5 ? 0.26 : 0.11);
    float bend = (param > 0.5) ? (-0.28 * lenT * lenT) : 0.0; // Dust tail curves, Ion tail straight!
    p = vec3(cos(u) * spread + bend, sin(u) * spread, lenT * (param > 0.5 ? 3.2 : 4.4));
  }

  if(kind==11&&param>=0.)p*=1.+.025*(textureLod(lunarHeight,vUv,1.).r-.5);
  vLocal = p;
  vNormal = qrot(rot, p);
  vWorld = (kind == 130) ? (pos + scale * float(i)) : (pos + qrot(rot, p * scale));
  vec3 c = qrot(view, vWorld - eye);

  if (kind >= 170 && kind <= 205) {
    // 40,000-Star 3D Volumetric Galaxies
    vNormal = aStarTint.rgb;
    vWorld = pos + qrot(rot, aStarPos * scale);
    c = qrot(view, vWorld - eye);
    gl_PointSize = clamp(aStarTint.a * scale.x * 4.4 / max(0.08, -c.z), 1.4, 54.0);
  } else if (kind == 160 || kind == 290) {
    gl_PointSize = clamp(2.5 * scale.x / max(0.12, -c.z), 1.5, 6.5);
  }

  if(kind==301||kind==302) gl_PointSize=clamp(scale.x*4./max(.06,-c.z),1.2,9.);
  // 1.5 cm near plane so planets never clip even right in front of your eyes!
  gl_Position = vec4(c.xy * proj.xy + c.z * proj.zw, -1.0002 * c.z - 0.03, -c.z);
}
)";

const char* kFS = R"(#version 300 es
precision highp float;
precision highp int;

in vec3 vNormal;
in vec3 vLocal;
in vec3 vWorld;
in vec2 vUv;

uniform vec3 eye, sun, pos, tint, auxVec;
uniform vec4 rot;
uniform sampler2D tex, clouds, night, ringTex,lunarHeight;
uniform int kind;
uniform float hot, t, param;

out vec4 color;

vec3 acesToneMap(vec3 x) {
  const float a = 2.51;
  const float b = 0.03;
  const float c = 2.43;
  const float d = 0.59;
  const float e = 0.14;
  return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 qrotInv(vec4 q, vec3 p) {
  vec3 qi = -q.xyz;
  return p + 2.0 * cross(qi, cross(qi, p) + q.w * p);
}

float hash21(vec2 p) {
  p = fract(p * vec2(123.34, 456.21));
  p += dot(p, p + 45.32);
  return fract(p.x * p.y);
}

float noise2(vec2 p) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(hash21(i), hash21(i + vec2(1, 0)), f.x),
             mix(hash21(i + vec2(0, 1)), hash21(i + vec2(1, 1)), f.x), f.y);
}

void main() {
  if(kind==304){
    vec3 n=normalize(cross(dFdx(vWorld),dFdy(vWorld)));
    if(n.y<0.)n=-n;
    vec3 rock=texture(tex,vUv).rgb;
    float light=.27+.85*max(0.,dot(n,normalize(vec3(-.72,.38,.28))));
    color=vec4(rock*light,1.);return;
  }
  if(kind==301||kind==302){
    float alpha=1.-smoothstep(.16,.5,length(gl_PointCoord-.5));
    if(kind==301)color=vec4(vec3(.94,.88,.77),alpha*texture(tex,vUv).a);
    else color=vec4(1.,.26,.025,alpha*.55);
    return;
  }

  // 3D Star Galaxies
  if (kind >= 170 && kind <= 205) {
    vec2 pc = gl_PointCoord * 2.0 - 1.0;
    float fall = max(0.0, 1.0 - dot(pc, pc));
    color = vec4(vNormal * (1.0 + 0.25 * hot), 0.52 * fall * fall);
    return;
  }

  // Asteroid Belt & Kuiper Belt
  if (kind == 160 || kind == 290) {
    vec2 pc = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(pc, pc);
    if (r2 > 1.0) discard;
    float shade = 0.42 + 0.58 * max(0.0, -pc.x * 0.6 + pc.y * 0.6);
    vec3 col = (kind == 290) ? vec3(0.66, 0.84, 0.96) : vec3(0.78, 0.70, 0.60);
    color = vec4(col * shade, 0.86 * (1.0 - r2));
    return;
  }

  // Supermassive Black Hole (Gargantua) with Real-Time 3D Gravitational Lensing & Doppler Disk!
  if (kind == 280) {
    vec2 p = (vUv - 0.5) * 2.0;
    float r = length(p);
    if (r > 1.0) discard;

    // auxVec = disk up-normal in billboard view space; tilt produces authentic Gargantua double-arch!
    float tiltY = clamp(auxVec.y, -0.85, 0.85);
    float tiltX = clamp(auxVec.x, -0.5, 0.5);
    vec2 pr = vec2(p.x - p.y * tiltX * 0.35, p.y);

    float rs = 0.215; // Event Horizon shadow radius
    float photonR = 0.232;

    // Primary front disk projection + Gravitationally lensed over-the-top & under-bottom disk!
    float diskSlope = mix(0.16, 0.46, abs(tiltY));
    float yFront = pr.y / max(0.08, diskSlope);
    float rDiskFront = length(vec2(pr.x, yFront));

    // Einstein gravitational deflection bends rear disk light around photon sphere (r ~ photonR)
    float lensWarp = (rs * rs * 1.38) / max(0.008, abs(r - photonR) + 0.025);
    float rLensed = r + lensWarp;

    // Relativistic Doppler beaming (left side approaching = intense blue-white-gold, right = fiery crimson)
    float doppler = clamp(1.0 - pr.x * 1.15, 0.28, 2.35);
    float swirl1 = noise2(vec2(rDiskFront * 16.0 - t * 0.8, atan(yFront, pr.x + 1e-5) * 3.0 + t * 2.4));
    float swirl2 = noise2(vec2(rLensed * 18.0, atan(pr.y, pr.x + 1e-5) * 4.0 - t * 2.1));

    // Front accretion band (occludes front of black hole!)
    float frontMask = smoothstep(0.25, 0.33, rDiskFront) * (1.0 - smoothstep(0.72, 0.98, rDiskFront));
    // Front half vs back half
    float inFrontOfHole = smoothstep(-0.04, 0.04, pr.y * sign(tiltY + 0.001));
    if (r < rs) {
      frontMask *= inFrontOfHole;
    }

    // Lensed Einstein halo arches over top & bottom of event horizon!
    float archMask = exp(-pow(abs((r - 0.265) / 0.068), 2.0)) * (0.55 + 0.45 * swirl2) * smoothstep(rs * 0.96, rs * 1.03, r);
    float photonRing = exp(-pow(abs((r - photonR) / 0.011), 2.0)) * 1.65;

    vec3 hotCore = vec3(0.85, 0.94, 1.0) * 1.5;
    vec3 warmGold = vec3(1.0, 0.62, 0.18);
    vec3 deepRed = vec3(0.82, 0.16, 0.03);
    vec3 diskCol = mix(deepRed, warmGold, clamp(doppler * 0.6, 0.0, 1.0));
    diskCol = mix(diskCol, hotCore, clamp((doppler - 1.25) * 0.8, 0.0, 1.0));

    float diskIntensity = frontMask * (0.62 + 0.55 * swirl1) * pow(doppler, 1.15);
    vec3 total = diskCol * (diskIntensity * 1.45 + archMask * pow(doppler, 0.85) * 1.25)
               + vec3(1.0, 0.84, 0.55) * photonRing;
    total = acesToneMap(total * (1.0 + 0.2 * hot));

    float holeOpaque = 1.0 - smoothstep(rs * 0.94, rs * 1.02, r);
    float alpha = clamp(holeOpaque + diskIntensity * 1.2 + archMask * 1.1 + photonRing, 0.0, 1.0);
    if (alpha < 0.015) discard;
    color = vec4(total * (r < rs ? inFrontOfHole : 1.0), alpha);
    return;
  }

  // Halley's Comet Dual 3D Tails (Ion cyan tail + Dust golden tail)
  if (kind == 260) {
    vec3 n = normalize(vNormal);
    vec3 e = normalize(eye - vWorld);
    float edge = pow(abs(dot(n, e)), 1.35);
    float fade = pow(max(0.0, 1.0 - vUv.y), 1.75) * smoothstep(0.0, 0.08, vUv.y);
    float streak = 0.78 + 0.22 * sin(vUv.x * 25.13 + t * 4.0);
    vec3 col = (param > 0.5) ? vec3(1.0, 0.84, 0.52) : vec3(0.24, 0.82, 1.0);
    float a = edge * fade * streak * (param > 0.5 ? 0.46 : 0.62);
    if (a < 0.008) discard;
    color = vec4(col, a);
    return;
  }

  // Holographic Target Reticle
  if (kind == 210) {
    vec2 a = (vUv - 0.5) * 2.0;
    float rad = length(a);
    float ring1 = max(0.0, 1.0 - abs(rad - 0.90) / 0.038);
    float ring2 = max(0.0, 1.0 - abs(rad - 0.76) / 0.018) * 0.55;
    float dash = 0.30 + 0.70 * smoothstep(-0.2, 0.3, cos(atan(a.y, a.x + 1e-5) * 4.0 + t * 1.8));
    vec3 col = mix(vec3(0.28, 0.92, 1.0), vec3(1.0, 0.78, 0.28), hot);
    color = vec4(col, ring1 * dash + ring2);
    return;
  }

  // Glowing 3D Hand Joints / ISS Metallic Parts
  if (kind == 220) {
    vec3 n = normalize(vNormal);
    vec3 e = normalize(eye - vWorld);
    float fres = pow(1.0 - abs(dot(n, e)), 2.0);
    vec3 base = (param > 0.5) ? tint : mix(vec3(0.22, 0.88, 1.0), vec3(1.0, 0.78, 0.25), hot);
    color = vec4(base + vec3(0.35) * fres, param > 0.5 ? 1.0 : mix(0.76, 0.95, fres));
    return;
  }

  // Volumetric 3D Atmosphere Fresnel Shell & Solar 3D Prominences
  if (kind == 230) {
    vec3 n = normalize(vNormal);
    vec3 e = normalize(eye - vWorld);
    vec3 l = normalize(sun - vWorld);
    float ndote = abs(dot(n, e));
    float rim = pow(clamp(1.0 - ndote, 0.0, 1.0), 2.9);
    if (param > 0.5) {
      // Sun 3D erupting plasma chromosphere prominences!
      float prom = noise2(vec2(atan(vLocal.y, vLocal.x + 1e-5) * 7.0 + t * 0.7, vLocal.z * 6.0 - t * 0.5));
      float flare = pow(clamp(1.0 - ndote, 0.0, 1.0), 2.1) * (0.55 + 0.95 * pow(prom, 2.2));
      color = vec4(mix(vec3(1.0, 0.30, 0.03), vec3(1.0, 0.82, 0.32), prom), flare * 0.85);
      return;
    }
    float sunFacing = smoothstep(-0.32, 0.68, dot(n, l));
    vec3 c = tint;
    if (param < -0.5) {
      // Earth sunset/sunrise crimson-gold scattering along terminator!
      float twilight = exp(-pow(abs(dot(n, l) * 3.4), 2.0));
      c = mix(tint, vec3(1.0, 0.44, 0.14), twilight * 0.65);
    }
    color = vec4(c * (1.15 + 0.30 * hot), rim * sunFacing * 0.78);
    return;
  }

  // Raised 3D Earth Cloud Sphere
  if (kind == 240) {
    vec3 n = normalize(vNormal);
    vec3 l = normalize(sun - vWorld);
    float cl = texture(clouds, vec2(fract(vUv.x + 0.0024 * t), vUv.y)).r;
    float alpha = smoothstep(0.16, 0.80, cl) * 0.80;
    if (alpha < 0.02) discard;
    float d = dot(n, l);
    float lit = 0.04 + 0.98 * smoothstep(-0.10, 0.65, d);
    vec3 sunset = vec3(1.0, 0.50, 0.22) * exp(-pow(abs(d * 4.6), 2.0)) * 0.42;
    vec2 cell=floor(vUv*vec2(32.,16.));
    float flash=step(.994,hash21(cell+floor(t*2.)))*pow(1.-fract(t*2.),5.);
    vec2 storm=fract(vUv*vec2(32.,16.))-.5;
    vec3 lightning=vec3(.39,.61,1.)*flash*exp(-22.*dot(storm,storm))*cl;
    color = vec4(acesToneMap(vec3(lit) + sunset + lightning), alpha);
    return;
  }

  // Keplerian Orbit + Glowing Comet Motion Wake
  if (kind == 120) {
    float delta = mod(param - vUv.x + 6.2831853, 6.2831853);
    float trail = exp(-delta * 2.5);
    vec4 base = mix(vec4(0.32, 0.70, 1.0, 0.18), vec4(1.0, 0.78, 0.30, 0.85), hot);
    vec4 wake = mix(vec4(0.30, 0.92, 1.0, 0.88), vec4(1.0, 0.86, 0.42, 1.0), hot);
    color = mix(base, wake, trail * 0.84);
    return;
  }

  // 3D Beam / Finger Bone
  if (kind == 130) {
    color = mix(vec4(0.28, 0.90, 1.0, 0.56), vec4(1.0, 0.80, 0.30, 0.92), hot);
    return;
  }

  // Multi-layer Solar Corona
  if (kind == 140) {
    vec2 p = (vUv - 0.5) * 2.0;
    float d = length(p);
    float ang = atan(p.y, p.x);
    float rays = 0.86 + 0.14 * sin(ang * 12.0 + t * 0.8) * cos(ang * 7.0 - t * 0.55);
    float glow = pow(max(0.0, 1.0 - d), 3.2) * rays;
    vec3 col = mix(vec3(1.0, 0.34, 0.03), vec3(1.0, 0.88, 0.46), pow(max(0.0, 1.0 - d), 1.5));
    color = vec4(col, 0.80 * glow);
    return;
  }

  // UI Card / Console Button
  if (kind == 110) {
    color = texture(tex, vUv);
    if (color.a < 0.02) discard;
    color.rgb += hot * vec3(0.14, 0.30, 0.32);
    return;
  }

  // Saturn & Uranus 3D Rings with Planet-on-Ring 3D Shadow + Cassini Forward Scattering!
  if (kind == 100) {
    vec4 rc = texture(ringTex, vec2(vUv.y, 0.5));
    if (rc.a < 0.03) discard;
    vec3 ringRgb = (param > 1.3) ? (rc.rgb * vec3(0.60, 0.92, 1.05) * 0.92) : (rc.rgb * 1.22);
    float ringAlpha = (param > 1.3) ? (rc.a * 0.50) : (rc.a * 0.94);

    vec3 toSun = normalize(sun - vWorld);
    vec3 rel = vWorld - pos;
    float projSun = dot(rel, toSun);
    float shadow = 1.0;
    if (projSun < 0.0) {
      float perp2 = dot(rel, rel) - projSun * projSun;
      float pr = tint.x;
      shadow = smoothstep(pr * 0.93, pr * 1.04, sqrt(max(0.0, perp2)));
    }
    vec3 e = normalize(eye - vWorld);
    float backlit = pow(max(0.0, dot(-toSun, e)), 3.2);
    vec3 finalRgb = ringRgb * (0.04 + 0.96 * shadow) * (1.0 + 0.45 * backlit);
    color = vec4(acesToneMap(finalRgb), ringAlpha);
    return;
  }

  // Milky Way Deep-Space Skybox
  vec3 c = texture(tex, vUv).rgb;
  if (kind == 150) {
    color = vec4(pow(c, vec3(1.12)) * 0.92, 1.0);
    return;
  }

  vec3 n = normalize(vNormal);
  vec3 e = normalize(eye - vWorld);
  float ndote = clamp(abs(dot(n, e)), 0.0, 1.0);
  float rim = pow(1.0 - ndote, 3.2);

  // Photorealistic Living 3D Sun (Convection Granulation + Astrophysical Limb Darkening!)
  if (kind == 0) {
    vec3 c2 = texture(tex, fract(vUv * 2.1 + vec2(0.016 * t, -0.008 * t))).rgb;
    vec3 c3 = texture(tex, fract(vUv * 3.4 - vec2(0.011 * t, 0.013 * t))).rgb;
    float limbDark = pow(ndote, 0.38);
    vec3 plasma = (c * 1.25 + c2 * 0.38 + c3 * 0.24) * (0.42 + 0.85 * limbDark);
    plasma += rim * vec3(1.0, 0.45, 0.06) * 0.85;
    color = vec4(acesToneMap(plasma * 1.15), 1.0);
    return;
  }

  // Jupiter subtle zonal wind shear animation
  if (kind == 6) {
    float shear = sin(vLocal.y * 14.0) * .007 * sin(t*.16);
    vec2 wind=vec2(fract(vUv.x+.5-.73)-.5,vUv.y-.61);
    float spiral=exp(-dot(wind,wind)*330.)*.84*sin(.43*t);
    shear+=wind.y*spiral;
    c = texture(tex, vec2(fract(vUv.x+shear),vUv.y-wind.x*spiral)).rgb;
  }

  // 2K Tangent-Space Micro-Relief Normal Perturbation!
  vec3 l = normalize(sun - vWorld);
  vec2 texStep = 1.0/vec2(textureSize(tex,0));
  float h0 = dot(c, vec3(0.3333));
  float hx = dot(texture(tex, vUv + vec2(texStep.x, 0.0)).rgb, vec3(0.3333));
  float hy = dot(texture(tex, vUv + vec2(0.0, texStep.y)).rgb, vec3(0.3333));
  if(kind==11){
    vec2 hStep=1./vec2(textureSize(lunarHeight,0));
    h0=texture(lunarHeight,vUv).r;
    hx=texture(lunarHeight,vUv+vec2(hStep.x,0.)).r;
    hy=texture(lunarHeight,vUv+vec2(0.,hStep.y)).r;
  }
  vec3 upAxis = abs(n.y) < 0.95 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
  vec3 tang = normalize(cross(upAxis, n));
  vec3 bitang = cross(n, tang);
  float bumpScale = (kind == 1 || kind == 4 || kind == 5 || kind == 10 || kind == 11 || kind == 12) ? 3.2 : 1.25;
  vec3 nBump = normalize(n + (tang * (h0 - hx) + bitang * (h0 - hy)) * bumpScale);

  c *= tint;

  // Pluto iconic Tombaugh Regio bright nitrogen-ice heart enhancement
  if (kind == 10) {
    vec2 hp = vec2((vUv.x - 0.52) * 3.4, (vUv.y - 0.48) * 2.6);
    hp.y -= sqrt(abs(hp.x)) * 0.32;
    float heart = 1.0 - smoothstep(0.24, 0.48, length(hp));
    c = mix(c, vec3(0.97, 0.92, 0.85), heart * 0.65);
  }

  float d = dot(nBump, l);
  float dSmooth = dot(n, l);

  // Realistic deep-space contrast (dark night shadows, Oren-Nayar dusty regolith wrap on rocky worlds)
  float diff = smoothstep(-0.05, 0.95, d);
  vec3 light = vec3(0.018 + 1.18 * pow(max(0.0, diff), 0.86));

  // Ring-on-Planet 3D Shadow for Saturn (kind == 7) & Uranus (kind == 8)!
  if (kind == 7 || kind == 8) {
    vec3 lLocal = qrotInv(rot, l);
    if (abs(lLocal.y) > 0.005) {
      float tHit = -vLocal.y / lLocal.y;
      if (tHit > 0.0) {
        vec3 hitRing = vLocal + lLocal * tHit;
        float rHit = length(hitRing.xz);
        float rIn = (kind == 8) ? 1.44 : 1.15;
        float rOut = (kind == 8) ? 1.84 : 2.36;
        if (rHit > rIn && rHit < rOut) {
          float uRing = (rHit - rIn) / (rOut - rIn);
          float ringDens = texture(ringTex, vec2(uRing, 0.5)).a * (kind == 8 ? 0.35 : 0.78);
          light *= (1.0 - ringDens * 0.82);
        }
      }
    }
  }

  // Real Blood-Moon Lunar Eclipse when Moon (kind == 11) enters Earth's umbra (auxVec = Earth pos, param = Earth rad)
  if (kind == 11 && param > 0.001) {
    vec3 toEarth = auxVec - vWorld;
    float projE = dot(toEarth, l);
    if (projE > 0.0) {
      float perpE = sqrt(max(0.0, dot(toEarth, toEarth) - projE * projE));
      float umbra = 1.0 - smoothstep(param * 0.75, param * 1.12, perpE);
      light = mix(light, vec3(0.34, 0.05, 0.015), umbra * 0.92);
    }
  }

  if (kind == 3) {
    // Photorealistic Earth: Solar Eclipse check + Fresnel Ocean Sun-Glint + Cloud Shadows + Cities + Aurora!
    float eclipse = 1.0;
    if (param > 0.001) {
      vec3 toMoon = auxVec - vWorld;
      float projM = dot(toMoon, l);
      if (projM > 0.0) {
        float perpM = sqrt(max(0.0, dot(toMoon, toMoon) - projM * projM));
        eclipse = 0.15 + 0.85 * smoothstep(param * 0.65, param * 1.35, perpM);
      }
    }

    float clShadow = texture(clouds, vec2(fract(vUv.x + 0.0024 * t - 0.0045), vUv.y + 0.003)).r;
    float isOcean = smoothstep(0.03, 0.15, c.b - max(c.r, c.g * 0.88));
    vec3 halfVec = normalize(l + e);
    float specSharp = pow(max(0.0, dot(nBump, halfVec)), 64.0);
    float specBroad = pow(max(0.0, dot(n, halfVec)), 14.0) * 0.22;
    float oceanGlint = (specSharp + specBroad) * isOcean * max(0.0, dSmooth) * eclipse;

    vec3 dayCol = c * light * eclipse * (1.0 - 0.44 * clShadow)
                + vec3(1.0, 0.92, 0.78) * oceanGlint * 0.95;

    float nightMask = 1.0 - smoothstep(-0.20, 0.05, dSmooth);
    vec3 cities = pow(texture(night, vUv).rgb, vec3(1.25)) * vec3(1.25, 0.95, 0.62) * nightMask * 1.35;

    // Animated 3D Aurora Borealis & Aurora Australis around magnetic polar ovals!
    float absLat = abs(vLocal.y);
    float polarOval = exp(-pow(abs((absLat - 0.90) / 0.048), 2.0));
    float lon = atan(vLocal.z, vLocal.x + 1e-5);
    float curtain = noise2(vec2(lon * 6.5 + t * 0.55, absLat * 24.0 - t * 0.9))
                  * noise2(vec2(lon * 13.0 - t * 0.8, t * 0.4));
    vec3 auroraCol = mix(vec3(0.08, 1.0, 0.46), vec3(0.58, 0.22, 1.0), smoothstep(0.89, 0.95, absLat));
    vec3 aurora = auroraCol * polarOval * smoothstep(0.14, 0.58, curtain) * (0.25 + 0.75 * nightMask) * 1.15;

    float twilight = exp(-pow(abs(dSmooth * 4.2), 2.0)) * rim;
    vec3 atmo = vec3(0.18, 0.56, 1.0) * rim * (0.22 + 0.82 * max(0.0, dSmooth))
              + vec3(1.0, 0.42, 0.12) * twilight * 0.65;
    c = dayCol + cities + aurora + atmo;
  } else {
    // Jupiter faint polar aurora
    vec3 extra = vec3(0.0);
    if (kind == 6) {
      float jAur = exp(-pow(abs((abs(vLocal.y) - 0.95) / 0.032), 2.0));
      extra = vec3(0.22, 0.62, 1.0) * jAur * 0.45;
    }
    c = c * light + extra;
  }

  c += hot * rim * vec3(0.30, 0.92, 1.0) * 0.85;
  color = vec4(acesToneMap(c), 1.0);
}
)";

GLuint gProg = 0, gVao = 0, gIbo = 0, gStarVbo = 0;
GLuint gTextures[132]{};
GLfloat gMaxAniso = 1.0f;

GLint uni(const char* n) { return glGetUniformLocation(gProg, n); }
void setVec3(const char* n, V v) { glUniform3f(uni(n), v.x, v.y, v.z); }
void setQuat(const char* n, Q q) { glUniform4f(uni(n), q.x, q.y, q.z, q.w); }

void loadTex(int slot, const char* spec) {
  glBindTexture(GL_TEXTURE_2D, gTextures[slot]);
  jstring jstr = gEnv->NewStringUTF(spec);
  gEnv->CallVoidMethod(gActivity, gTexMethod, jstr);
  gEnv->DeleteLocalRef(jstr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, spec[0] == '@' ? GL_CLAMP_TO_EDGE : GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  if (gMaxAniso > 1.0f) {
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, gMaxAniso);
  }
  glGenerateMipmap(GL_TEXTURE_2D);
}

bool initGraphics() {
  const char* glExts = (const char*)glGetString(GL_EXTENSIONS);
  if (glExts && strstr(glExts, "GL_EXT_texture_filter_anisotropic")) {
    GLfloat maxA = 1.0f;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxA);
    gMaxAniso = clampf(maxA, 1.0f, 8.0f);
    LOGI("Enabled %.1fx Anisotropic Filtering", gMaxAniso);
  }

  gProg = glCreateProgram();
  char logBuf[2048];
  GLint ok = 0;
  for (int k = 0; k < 2; k++) {
    GLuint s = glCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
    const char* src = k ? kFS : kVS;
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      glGetShaderInfoLog(s, sizeof(logBuf), nullptr, logBuf);
      LOGE("Shader compile error (%d): %s", k, logBuf);
      return false;
    }
    glAttachShader(gProg, s);
    glDeleteShader(s);
  }
  glLinkProgram(gProg);
  glGetProgramiv(gProg, GL_LINK_STATUS, &ok);
  if (!ok) {
    glGetProgramInfoLog(gProg, sizeof(logBuf), nullptr, logBuf);
    LOGE("Program link error: %s", logBuf);
    return false;
  }
  glUseProgram(gProg);

  glGenVertexArrays(1, &gVao);
  glBindVertexArray(gVao);

  // 128 x 64 ultra-round sphere index buffer
  static unsigned short sIndices[128 * 64 * 6];
  int idx = 0;
  for (int j = 0; j < 64; j++) {
    for (int i = 0; i < 128; i++) {
      int a = j * 129 + i;
      sIndices[idx++] = (unsigned short)a;
      sIndices[idx++] = (unsigned short)(a + 129);
      sIndices[idx++] = (unsigned short)(a + 1);
      sIndices[idx++] = (unsigned short)(a + 1);
      sIndices[idx++] = (unsigned short)(a + 129);
      sIndices[idx++] = (unsigned short)(a + 130);
    }
  }
  // Same UV coordinates, taking every second vertex for distant bodies.
  static unsigned short coarse[64 * 32 * 6];
  int cursor = 0;
  for (int y = 0; y < 64; y += 2)
    for (int x = 0; x < 128; x += 2) {
      int a = y * 129 + x;
      coarse[cursor++] = a;
      coarse[cursor++] = a + 258;
      coarse[cursor++] = a + 2;
      coarse[cursor++] = a + 2;
      coarse[cursor++] = a + 258;
      coarse[cursor++] = a + 260;
    }
  glGenBuffers(1, &gIbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gIbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(sIndices) + sizeof(coarse), nullptr, GL_STATIC_DRAW);
  glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(sIndices), sIndices);
  glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, sizeof(sIndices), sizeof(coarse), coarse);

  // 40,000-star 3D Galaxy VBO
  glGenBuffers(1, &gStarVbo);
  glBindBuffer(GL_ARRAY_BUFFER, gStarVbo);
  static GalaxyStar sStars[kStarsPerGalaxy];
  glBufferData(GL_ARRAY_BUFFER, 4 * sizeof(sStars), nullptr, GL_STATIC_DRAW);
  for (int g = 0; g < 4; g++) {
    generateGalaxyStars(sStars, g);
    glBufferSubData(GL_ARRAY_BUFFER, g * sizeof(sStars), sizeof(sStars), sStars);
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  glGenTextures(132, gTextures);
  char buf[768];
  for (int i = 0; i < kBodyCount; i++) {
    snprintf(buf, sizeof(buf), "%s.jpg", gBodies[i].texFile);
    if (i == 5 || i == 10 || i == 12)
      gTextures[i] = gTextures[11];
    else
      loadTex(i, buf);
    snprintf(buf, sizeof(buf), "@%s", gBodies[i].title);
    loadTex(20 + i, buf);
    snprintf(buf, sizeof(buf), "@%s|%s|%s|%s", gBodies[i].title, gBodies[i].statsLine, gBodies[i].factLine1,
             gBodies[i].factLine2);
    loadTex(35 + i, buf);
  }

  loadTex(17, "ldem.jpg");
  loadTex(13, "ring.png");
  loadTex(14, "earth_clouds.jpg");
  loadTex(15, "earth_nightmap.jpg");
  loadTex(16, "stars_milky_way.jpg");

  for (int i = 0; i < kDeepCount; i++) {
    snprintf(buf, sizeof(buf), "@!%s", gDeepObjs[i].name);
    loadTex(50 + i, buf);
    snprintf(buf, sizeof(buf), "@!%s|%s|%s|%s", gDeepObjs[i].name, gDeepObjs[i].stats, gDeepObjs[i].fact1,
             gDeepObjs[i].fact2);
    loadTex(55 + i, buf);
  }

  for (int i = 0; i < kConsoleBtnCount; i++) {
    snprintf(buf, sizeof(buf), (i == 4) ? "@!%s" : "@%s", kConsoleBtnLabels[i]);
    loadTex(60 + i, buf);
  }
  for (int i = 0; i < 14; i++) {
    snprintf(buf, sizeof buf, "@%s", toolsPage[i]);
    loadTex(82 + i, buf);
  }
  for (int i = 0; i < stops; i++) loadTex(100 + i, tourText[i]);
  loadTex(108, "@Курки  ‹  назад  /  вперёд  ›      A  пауза     B  выход");
  loadTex(109, "@Левый стик  движение    Правый  высота и поворот    B  выход");
  for (int i = 1; i <= 9; i++) {
    snprintf(buf, sizeof buf, "@Найди планету   •   %s", gBodies[i].title);
    loadTex(110 + i, buf);
  }
  loadTex(121, "@Расстановка сохранена");
  loadTex(122, "@Расстановка загружена  •  A для запуска");
  loadTex(123, "@Сначала сохраните расстановку");
  loadTex(124, "@Верно!  Следующая планета");
  loadTex(125, "@Попробуйте ещё раз");
  loadTex(126, "@Сначала выберите «Орбиты 3D»");
  loadTex(127, "@Откройте «Гравитацию»");
  loadTex(128, "@Все 13 тел уже в системе");
  loadTex(130, "@Масса");
  loadTex(74, "@!Вернуть на орбиту");

  for (int i = 0; i < 5; i++) loadTex(75 + i, kSpeedNames[i]);
  loadTex(80, "@!Пауза");
  loadTex(81,
          "@!Курок  •  взять планету     Левый стик  •  размер|Y  •  меню      Режимы  •  полёт и экскурсия");

  glActiveTexture(GL_TEXTURE4);
  glBindTexture(GL_TEXTURE_2D, gTextures[17]);
  glUniform1i(uni("lunarHeight"), 4);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, gTextures[14]);
  glUniform1i(uni("clouds"), 1);

  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, gTextures[15]);
  glUniform1i(uni("night"), 2);

  glActiveTexture(GL_TEXTURE3);
  glBindTexture(GL_TEXTURE_2D, gTextures[13]);
  glUniform1i(uni("ringTex"), 3);

  glActiveTexture(GL_TEXTURE0);
  glUniform1i(uni("tex"), 0);

  glEnable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

  return !gEnv->ExceptionCheck() && glGetError() == GL_NO_ERROR;
}

V vecAll(float s) { return {s, s, s}; }

void drawItem(int kind, int texSlot, V p, V sc, Q q = kId, float hot = 0.0f, float param = 0.0f,
              V tint = {1, 1, 1}, V aux = {0, 0, 0}) {
  glUniform1i(uni("kind"), kind);
  glUniform1f(uni("hot"), hot);
  glUniform1f(uni("param"), param);
  setVec3("pos", p);
  setVec3("scale", sc);
  setVec3("tint", tint);
  setVec3("auxVec", aux);
  setQuat("rot", q);
  glBindTexture(GL_TEXTURE_2D, gTextures[texSlot]);

  if (kind == 301 || kind == 302)
    glDrawArrays(GL_POINTS, 0, kind == 301 ? (lowDetail ? 3000 : 14000) : 2048);
  else if (kind >= 170 && kind <= 205)
    glDrawArrays(GL_POINTS, (kind - 170) * kStarsPerGalaxy, lowDetail ? 3500 : kStarsPerGalaxy);
  else if (kind == 110 || kind == 140 || kind == 210 || kind == 280)
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  else if (kind == 120)
    glDrawArrays(GL_LINE_LOOP, 0, 192);
  else if (kind == 160)
    glDrawArrays(GL_POINTS, 0, 1600);
  else if (kind == 290)
    glDrawArrays(GL_POINTS, 0, 1200);
  else if (kind == 130)
    glDrawArrays(GL_LINES, 0, 2);
  else {
    bool coarse = kind != 304 && (lowDetail || sc.x < .065f * len(p - gEye));
    glDrawElements(GL_TRIANGLES, coarse ? 64 * 32 * 6 : 128 * 64 * 6, GL_UNSIGNED_SHORT,
                   coarse ? (const void*)(128 * 64 * 6 * sizeof(unsigned short)) : nullptr);
  }
}

void renderArticulatedHand(const HandState& h) {
  if (!h.active || !h.hasJoints) return;
  float pinchGlow = h.pinchOrTriggerDown ? 1.0f : h.pinchAmount * 0.75f;
  const int chains[5][5] = {
      {1, 2, 3, 4, 5}, {6, 7, 8, 9, 10}, {11, 12, 13, 14, 15}, {16, 17, 18, 19, 20}, {21, 22, 23, 24, 25}};
  for (int f = 0; f < 5; f++) {
    if (f > 0) {
      V a = h.joints[XR_HAND_JOINT_WRIST_EXT];
      V b = h.joints[chains[f][0]];
      drawItem(130, 0, a, b - a, kId, pinchGlow * 0.45f);
    }
    for (int s = 0; s < 4; s++) {
      V a = h.joints[chains[f][s]];
      V b = h.joints[chains[f][s + 1]];
      drawItem(130, 0, a, b - a, kId, (f <= 1 && s >= 2) ? pinchGlow : pinchGlow * 0.35f);
    }
  }
  for (int k = 1; k < XR_HAND_JOINT_COUNT_EXT; k++) {
    bool isTip = (k == 5 || k == 10 || k == 15 || k == 20 || k == 25);
    drawItem(220, 0, h.joints[k], vecAll(isTip ? 0.0064f : 0.0044f), kId,
             (k == 5 || k == 10) ? pinchGlow : 0.15f);
  }
}

void renderISS(V earthPos, float earthRad, Q earthFrame) {
  // ISS orbiting low at 1.16x Earth radius on 51.6-deg inclined orbit!
  float issAng = fmodf((float)(gSimDays * kTau * 15.5), kTau);
  Q issPlane = earthFrame * axisAngle(kFront, 51.6f * kPi / 180.0f);
  V issPos = earthPos + issPlane * (V{cosf(issAng), 0.0f, -sinf(issAng)} * (earthRad * 1.18f));
  Q issOri = issPlane * axisAngle(kUp, issAng);
  float s = fmaxf(0.0025f, earthRad * 0.048f);
  // Central habitable module + truss + 2 golden solar panel wings
  drawItem(220, 0, issPos, {s * 1.6f, s * 0.45f, s * 0.45f}, issOri, 0.0f, 1.0f, {0.88f, 0.90f, 0.95f});
  drawItem(220, 0, issPos + issOri * V{0, 0, s * 1.3f}, {s * 0.65f, s * 0.08f, s * 1.1f}, issOri, 0.0f, 1.0f,
           {0.95f, 0.72f, 0.22f});
  drawItem(220, 0, issPos - issOri * V{0, 0, s * 1.3f}, {s * 0.65f, s * 0.08f, s * 1.1f}, issOri, 0.0f, 1.0f,
           {0.95f, 0.72f, 0.22f});
}

void renderDeepSpaceMode(const XrView& v) {
  // 1. 40,000-Star 3D Volumetric Galaxies (indices 1..4)
  glDepthMask(GL_FALSE);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glBindBuffer(GL_ARRAY_BUFFER, gStarVbo);
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GalaxyStar), nullptr);
  glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(GalaxyStar), (void*)sizeof(V));
  for (int i = 1; i < kDeepCount; i++) {
    const auto& g = gDeepObjs[i];
    Q q = gScene.turn * gDeepState[i].userRot * axisAngle(kFront, g.bank) * axisAngle(kRight, g.tilt) *
          axisAngle(kUp, gGalaxyTime * (0.042f + 0.01f * i));
    float hot = (gDeepState[i].hot || gSelected == i) ? 1.0f : 0.0f;
    drawItem(170 + (i - 1), 0, gDeepState[i].p, vecAll(itemRadius(i)), q, hot);
  }
  glDisableVertexAttribArray(0);
  glDisableVertexAttribArray(1);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  // 2. Supermassive Black Hole Gargantua (index 0) with 3D View-Dependent Gravitational Lensing!
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  V bhPos = gDeepState[0].p;
  float bhSize = itemRadius(0) * 2.5f;
  Q bill = between(V{0, 0, 1}, norm(v.pose.position - bhPos));
  Q bhFrame = gScene.turn * gDeepState[0].userRot * axisAngle(kRight, gDeepObjs[0].tilt) *
              axisAngle(kFront, gDeepObjs[0].bank);
  V diskUpWorld = bhFrame * kUp;
  V diskUpBill = inv(bill) * diskUpWorld;
  float hotBh = (gDeepState[0].hot || gSelected == 0) ? 1.0f : 0.0f;
  drawItem(280, 0, bhPos, vecAll(bhSize), bill, hotBh, 0.0f, {1, 1, 1}, diskUpBill);
  glDepthMask(GL_TRUE);
}

#include "journey.h"
void renderEye(const XrView& v) {
  glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glBindVertexArray(gVao);

  setVec3("eye", v.pose.position);
  V sunWorld = (gViewMode == 1) ? (gScene.center + kUp * 1.4f + kFront * 0.6f) : gBodies[0].p;
  setVec3("sun", sunWorld);
  setQuat("view", inv(v.pose.orientation));

  const auto& f = v.fov;
  float l = tanf(f.angleLeft), r = tanf(f.angleRight), u = tanf(f.angleUp), d = tanf(f.angleDown);
  glUniform4f(uni("proj"), 2.0f / (r - l), 2.0f / (u - d), (r + l) / (r - l), (u + d) / (u - d));
  glUniform1f(uni("t"), (float)fmod(gSimDays, 1000.0) + gGalaxyTime * 0.12f);

  if (!gPassthroughOn) {
    glDepthMask(GL_FALSE);
    drawItem(150, 16, gEye, vecAll(52.0f));
    glDepthMask(GL_TRUE);
  }

  if (tour >= 0) {
    journey();
    return;
  }
  if (gViewMode == 3) {
    for (int i = 0; i < lab.count; i++) {
      auto& b = gBodies[i];
      Q rot = gScene.turn * b.userRot * axisAngle(kFront, b.tiltDeg * kPi / 180) *
              axisAngle(kUp, fmod(gSimDays * kTau / b.dayDays, kTau));
      drawItem(i, i, b.p, vecAll(itemRadius(i)), rot, b.hot ? 1 : 0, 0, b.surfaceTint);
      if (i == 7) drawItem(100, 13, b.p, vecAll(itemRadius(i)), rot, 0, 1.15, {itemRadius(i), 0, 0});
    }
  } else if (gViewMode == 2) {
    renderDeepSpaceMode(v);
  } else {
    // 1. Opaque 3D Sun, 8 Planets, Dwarf Planets, Moon & Comet Nucleus
    Q bodyRots[kBodyCount];
    for (int i = 0; i < kBodyCount; i++) {
      CosmicBody& b = gBodies[i];
      float spinAng = fmodf((float)(gSimDays * kTau / b.dayDays), kTau);
      Q tiltQ = axisAngle(kFront, b.tiltDeg * kPi / 180.0f);
      Q q = gScene.turn * b.userRot * tiltQ * axisAngle(kUp, spinAng);
      bodyRots[i] = q;
      float hot = (b.hot || gSelected == i) ? 1.0f : 0.0f;

      // Pass eclipse occluder info for Earth (Moon shadow) and Moon (Earth Blood-Moon umbra)
      float ecRad = 0.0f;
      V ecPos{0, 0, 0};
      if (i == 3 && gViewMode == 0) {
        ecPos = gBodies[11].p;
        ecRad = itemRadius(11);
      }
      if (i == 11 && gViewMode == 0) {
        ecPos = gBodies[3].p;
        ecRad = itemRadius(3);
      }

      drawItem(i, i, b.p, vecAll(itemRadius(i)), q, hot, ecRad, b.surfaceTint, ecPos);
    }

    // 2. 8 Major Moons (Io, Europa, Ganymede, Callisto, Enceladus, Titan, Triton, Charon)
    if (gViewMode == 0) {
      for (int m = 0; m < kSubMoonCount; m++) {
        const SubMoon& sm = gSubMoons[m];
        const CosmicBody& parent = gBodies[sm.parentIdx];
        float ang = fmodf((float)(gSimDays * kTau / sm.periodDays) + sm.phase, kTau);
        Q pPlane =
            gScene.turn * parent.userRot * axisAngle(kFront, (parent.tiltDeg + sm.inclDeg) * kPi / 180.0f);
        V localP = V{cosf(ang), 0.0f, -sinf(ang)} * (sm.orbit * parent.zoom * gScene.scale);
        float mr = sm.radius * parent.zoom * gScene.scale;
        drawItem(11, 11, parent.p + pPlane * localP, vecAll(mr), pPlane * axisAngle(kUp, ang), 0.0f, 0.0f,
                 sm.tint);
      }
    }

    // 3. International Space Station (МКС) orbiting Earth!
    renderISS(gBodies[3].p, itemRadius(3),
              gScene.turn * gBodies[3].userRot * axisAngle(kFront, 23.44f * kPi / 180.0f));

    // 4. Transparent Layers: Raised 3D Earth Clouds, Belts, Shadowed Rings, Orbits, Comet Tails &
    // Atmospheres!
    glDepthMask(GL_FALSE);
    drawItem(240, 0, gBodies[3].p, vecAll(itemRadius(3) * 1.016f), bodyRots[3]);

    if (gViewMode == 0) {
      Q beltRot = gScene.turn * axisAngle(kUp, fmodf((float)(gSimDays * kTau / 1680.0), kTau));
      drawItem(160, 0, gScene.center, vecAll(gScene.scale), beltRot);
      drawItem(290, 0, gScene.center, vecAll(gScene.scale), beltRot);
    }

    // Saturn (7) & Uranus (8) 3D Rings with Real Planet Shadow & Backlit Scattering!
    drawItem(100, 13, gBodies[7].p, vecAll(itemRadius(7)), bodyRots[7], 0.0f, 1.15f, {itemRadius(7), 0, 0});
    if (itemRadius(7) > .09f)
      drawItem(301, 13, gBodies[7].p, vecAll(itemRadius(7)), bodyRots[7], 0, gGalaxyTime);
    drawItem(100, 13, gBodies[8].p, vecAll(itemRadius(8)), bodyRots[8], 0.0f, 1.44f, {itemRadius(8), 0, 0});

    if (gShowOrbits && gViewMode == 0) {
      for (int i = 1; i < kBodyCount; i++) {
        glUniform1f(uni("ecc"), gBodies[i].ecc);
        V center = (i == 11) ? gBodies[3].p : gScene.center;
        float sc = gBodies[i].orbit * gScene.scale * (i == 11 ? gBodies[3].zoom : 1.0f);
        Q planeQ = gScene.turn * orbitPlaneRot(gBodies[i]);
        float hot = (gSelected == i || gBodies[i].hot) ? 1.0f : 0.0f;
        drawItem(120, 0, center, vecAll(sc), planeQ, hot, gBodies[i].curAngle);
      }
    }

    // Additive Volumetric Atmospheres, Solar Prominences & Halley's Comet Dual 3D Tails!
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    // Sun 3D erupting plasma chromosphere + corona
    drawItem(230, 0, gBodies[0].p, vecAll(itemRadius(0) * 1.085f), bodyRots[0], 0.0f, 1.0f,
             gBodies[0].atmoColor);
    if (!lowDetail) drawItem(302, 0, gBodies[0].p, vecAll(itemRadius(0)), bodyRots[0], 0, gGalaxyTime);
    drawItem(140, 0, gBodies[0].p, vecAll(itemRadius(0) * 4.5f), gFacing);

    // Halley's Comet (12) glowing coma + Ion & Dust tails pointing strictly AWAY from the Sun!
    {
      V awaySun = norm(gBodies[12].p - gBodies[0].p);
      float sunDist = len(gBodies[12].p - gBodies[0].p) / fmaxf(0.15f, gScene.scale);
      float activity = clampf(1.35f / fmaxf(0.35f, sunDist), 0.35f, 2.4f);
      Q tailRot = between(V{0, 0, 1}, awaySun);
      float cr = itemRadius(12);
      // Coma halo
      drawItem(230, 0, gBodies[12].p, vecAll(cr * (1.8f + 0.5f * activity)), kId, 0.0f, 0.0f,
               gBodies[12].atmoColor);
      // Straight Blue Ion Tail (param=0) & Curved Golden Dust Tail (param=1)
      drawItem(260, 0, gBodies[12].p, vecAll(cr * 3.8f * activity), tailRot, 0.0f, 0.0f);
      drawItem(260, 0, gBodies[12].p, vecAll(cr * 3.2f * activity), tailRot, 0.0f, 1.0f);
    }

    // Planetary 3D Fresnel Atmosphere Shells
    for (int i = 2; i <= 10; i++) {
      if (i == 5) continue;
      float shellScale = (i == 3) ? 1.066f : (i == 2 ? 1.055f : 1.044f);
      float mode = (i == 3) ? -1.0f : 0.0f;
      float hot = (gBodies[i].hot || gSelected == i) ? 1.0f : 0.0f;
      drawItem(230, 0, gBodies[i].p, vecAll(itemRadius(i) * shellScale), bodyRots[i], hot, mode,
               gBodies[i].atmoColor * gBodies[i].atmoStrength);
    }

    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_TRUE);
  }

  if (flight) {
    drawItem(110, 109, gEye + gFacing * V{0, -.43f, -1.12f}, {.68f, .08f, 1}, gFacing);
    return;
  }
  // Labels & Selection Target Reticles
  int cnt = activeItemCount();
  for (int i = 0; i < cnt; i++) {
    V p = itemPos(i);
    float dist = len(gEye - p);
    float rad = itemRadius(i);
    if (dist < rad + 0.02f) continue;
    bool isHot = (gViewMode == 2) ? gDeepState[i].hot : gBodies[i].hot;
    Q bill = between(V{0, 0, 1}, norm(gEye - p));

    if (isHot || gSelected == i) {
      glDepthMask(GL_FALSE);
      drawItem(210, 0, p, vecAll(rad * 2.4f + 0.015f), bill, gSelected == i ? 1.0f : 0.0f);
      glDepthMask(GL_TRUE);
    }
    if (!quiz && ((gShowLabels && !(gViewMode == 0 && i == 11)) || gSelected == i || isHot)) {
      if (gNav.active && gSelected != i) continue;
      float w = clampf(dist * 0.145f, 0.068f, 0.48f);
      int labelTex = (gViewMode == 2) ? (50 + i) : (20 + i);
      drawItem(110, labelTex, p + kUp * (rad * 1.18f + w * 0.15f), {w, w / 6.2f, 1.0f}, bill,
               gSelected == i ? 1.0f : 0.0f);
    }
  }

  // ========================================================================
  // Ergonomic Slanted 3D Holographic Console + Encyclopedia Info Card
  // ========================================================================
  glDisable(GL_DEPTH_TEST);
  if (gDockVisible) {
    // Rich 4-line Encyclopedia Card floating right above the console (or below inspected planet)
    if (!quiz && gSelected >= 0 && gSelected < cnt) {
      int cardTex = (gViewMode == 2) ? (55 + gSelected) : (35 + gSelected);
      V cardPos = gDockPos + gDockRot * V{0.0f, 0.245f, -0.02f};
      drawItem(110, cardTex, cardPos, {0.58f, 0.245f, 1.0f}, gDockRot);
    }
    // Speed / Pause badge
    drawItem(110, gPaused ? 80 : (75 + gSpeedIdx), gDockPos + gDockRot * V{0.0f, -0.162f, 0.0f},
             {0.26f, 0.044f, 1.0f}, gDockRot);

    // 14 physical-poke & ray-clickable buttons!
    for (int i = 0; i < kConsoleBtnCount; i++) {
      V lc;
      float hw, hh;
      consoleBtnGeom(i, lc, hw, hh);
      bool activeToggle = (i == 0 && gViewMode == 0) || (i == 1 && gViewMode == 1) ||
                          (i == 2 && gViewMode == 2) || (i == 4 && gInspectedIdx >= 0) ||
                          (i == 6 && toolsOpen) || (i == 7 && gPaused) || (i == 10 && !gPassthroughOn) ||
                          (i == 11 && gAutoReturn) || (i == 12 && gShowOrbits);

      float dummyT = 0;
      bool hovered = (hitConsoleFingerPoke(gHands[0]) == i) || (hitConsoleFingerPoke(gHands[1]) == i) ||
                     (hitConsoleRay(gHands[0], dummyT) == i) || (hitConsoleRay(gHands[1], dummyT) == i);

      int texSlot = (i == 4 && gInspectedIdx == gSelected && gInspectedIdx >= 0) ? 74 : (60 + i);
      if (toolsOpen) {
        texSlot = 82 + i;
        activeToggle =
            (i == 1 && gViewMode == 3) || (i == 9 && wrist) || (i == 10 && quiz) || (i == 11 && gSoundOn);
      }
      V zLift = hovered ? V{0, 0, 0.008f} : V{0, 0, 0};
      drawItem(110, texSlot, gDockPos + gDockRot * (lc + zLift), {hw * 1.94f, hh * 1.88f, 1.0f}, gDockRot,
               (activeToggle || hovered) ? 1.0f : 0.0f);
    }
  } else if (!quiz && gSelected >= 0 && gSelected < cnt && gInspectedIdx >= 0) {
    // Minimal floating card when dock is hidden
    int cardTex = (gViewMode == 2) ? (55 + gSelected) : (35 + gSelected);
    drawItem(110, cardTex, gEye + gFacing * V{0.0f, -0.44f, -1.05f}, {0.56f, 0.24f, 1.0f}, gFacing);
  }

  if (quiz) drawItem(110, 110 + challenge, gEye + gFacing * V{0, .32f, -1.1f}, {.51f, .083f, 1}, gFacing);
  if (noticeUntil > gClock)
    drawItem(110, notice, gEye + gFacing * V{0, .18f, -1.1f}, {.47f, .08f, 1}, gFacing);
  if (gViewMode == 3 && gDockVisible)
    drawItem(110, 130, gDockPos + gDockRot * V{0, .412f, 0}, {.43f, .07f, 1}, gDockRot);
  glEnable(GL_DEPTH_TEST);
  if (gClock < gIntroUntil && !quiz && !toolsOpen) {
    glDisable(GL_DEPTH_TEST);
    drawItem(110, 81, gEye + gFacing * V{0.0f, 0.42f, -1.08f}, {0.68f, 0.16f, 1.0f}, gFacing);
    glEnable(GL_DEPTH_TEST);
  }

  if (gNav.active) {
    V p0 = gHands[0].hasJoints ? gHands[0].pos : gHands[0].sysGrip.p;
    V p1 = gHands[1].hasJoints ? gHands[1].pos : gHands[1].sysGrip.p;
    drawItem(130, 0, p0, p1 - p0, kId, 1.0f);
  }

  // 3D Articulated Holographic Hands + Magnetic Laser Beams
  for (int j = 0; j < 2; j++) {
    const HandState& h = gHands[j];
    if (!h.active) continue;
    if (h.hasJoints) renderArticulatedHand(h);

    float dummyT = 0;
    bool onDock = hitConsoleRay(h, dummyT) >= 0;
    bool showRay = !h.hasJoints || onDock || (h.hoverBody >= 0 && !h.grabIsDirect && h.rayLen > 0.22f);
    if (showRay && !gNav.active) {
      float hot = h.pinchOrTriggerDown ? 1.0f : 0.0f;
      drawItem(130, 0, h.pos, h.rayDir * h.rayLen, kId, hot);
      drawItem(220, 0, h.pos, vecAll(h.pinchOrTriggerDown ? 0.014f : 0.0085f), kId, hot);
      if (h.hoverBody >= 0 || onDock) {
        drawItem(220, 0, h.pos + h.rayDir * h.rayLen, vecAll(clampf(h.rayLen * 0.0045f, 0.004f, 0.020f)), kId,
                 1.0f);
      }
    }
  }
}

// ============================================================================
// OpenXR + 4x Hardware Tiled MSAA EGL Session Management
// ============================================================================

EGLDisplay gDisplay = EGL_NO_DISPLAY;
EGLContext gContext = EGL_NO_CONTEXT;
EGLSurface gSurface = EGL_NO_SURFACE;

struct EyeTarget {
  XrSwapchain chain = XR_NULL_HANDLE;
  XrSwapchainImageOpenGLESKHR images[16]{};
  GLuint fb = 0, depth = 0;
  int w = 0, h = 0;
} gTargets[2];

bool setupXR() {
  JavaVM* vm = nullptr;
  gEnv->GetJavaVM(&vm);

  PFN_xrInitializeLoaderKHR initLoader = nullptr;
  CHECK_XR(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction*)&initLoader));
  XrLoaderInitInfoAndroidKHR loaderInfo{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
  loaderInfo.applicationVM = vm;
  loaderInfo.applicationContext = gActivity;
  CHECK_XR(initLoader((XrLoaderInitInfoBaseHeaderKHR*)&loaderInfo));

  XrExtensionProperties exts[256]{};
  uint32_t extCount = 0;
  for (auto& e : exts) e.type = XR_TYPE_EXTENSION_PROPERTIES;
  CHECK_XR(xrEnumerateInstanceExtensionProperties(nullptr, 256, &extCount, exts));

  auto hasExt = [&](const char* name) {
    for (uint32_t i = 0; i < extCount; i++)
      if (strcmp(exts[i].extensionName, name) == 0) return true;
    return false;
  };

  const char* enabledExts[6] = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                                XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME};
  uint32_t enabledCount = 2;
  bool hasPassthroughExt = hasExt(XR_FB_PASSTHROUGH_EXTENSION_NAME);
  gHasHandTrackingExt = hasExt(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
  if (hasPassthroughExt) enabledExts[enabledCount++] = XR_FB_PASSTHROUGH_EXTENSION_NAME;
  if (gHasHandTrackingExt) enabledExts[enabledCount++] = XR_EXT_HAND_TRACKING_EXTENSION_NAME;

  XrInstanceCreateInfoAndroidKHR aci{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
  aci.applicationVM = vm;
  aci.applicationActivity = gActivity;

  XrInstanceCreateInfo ici{XR_TYPE_INSTANCE_CREATE_INFO};
  ici.next = &aci;
  ici.enabledExtensionCount = enabledCount;
  ici.enabledExtensionNames = enabledExts;
  strcpy(ici.applicationInfo.applicationName, "SolarSystem3D");
  strcpy(ici.applicationInfo.engineName, "Antigravity3D_v3");
  ici.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
  ici.applicationInfo.applicationVersion = 3;
  CHECK_XR(xrCreateInstance(&ici, &gInstance));

  XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
  sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  XrSystemId sysId = XR_NULL_SYSTEM_ID;
  CHECK_XR(xrGetSystem(gInstance, &sgi, &sysId));

  DECL_PFN(xrGetOpenGLESGraphicsRequirementsKHR);
  CHECK_XR(LOAD_PFN(xrGetOpenGLESGraphicsRequirementsKHR));
  XrGraphicsRequirementsOpenGLESKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
  CHECK_XR(xrGetOpenGLESGraphicsRequirementsKHRFn(gInstance, sysId, &req));

  gDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(gDisplay, nullptr, nullptr)) return false;
  EGLConfig cfg = nullptr;
  EGLint numCfg = 0;
  const EGLint cfgAttr[] = {EGL_RENDERABLE_TYPE,
                            0x40,
                            EGL_SURFACE_TYPE,
                            EGL_PBUFFER_BIT,
                            EGL_RED_SIZE,
                            8,
                            EGL_GREEN_SIZE,
                            8,
                            EGL_BLUE_SIZE,
                            8,
                            EGL_ALPHA_SIZE,
                            8,
                            EGL_NONE};
  if (!eglChooseConfig(gDisplay, cfgAttr, &cfg, 1, &numCfg) || !numCfg) return false;
  const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  const EGLint surfAttr[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  gContext = eglCreateContext(gDisplay, cfg, EGL_NO_CONTEXT, ctxAttr);
  gSurface = eglCreatePbufferSurface(gDisplay, cfg, surfAttr);
  if (!eglMakeCurrent(gDisplay, gSurface, gSurface, gContext)) return false;

  // Probe hardware 4x tiled MSAA on Adreno GPU!
  const char* glExts = (const char*)glGetString(GL_EXTENSIONS);
  if (glExts && strstr(glExts, "GL_EXT_multisampled_render_to_texture")) {
    glFramebufferTexture2DMultisampleEXTFn =
        (PFN_glFramebufferTexture2DMultisampleEXT)eglGetProcAddress("glFramebufferTexture2DMultisampleEXT");
    glRenderbufferStorageMultisampleEXTFn =
        (PFN_glRenderbufferStorageMultisampleEXT)eglGetProcAddress("glRenderbufferStorageMultisampleEXT");
    gUseMsaa = (glFramebufferTexture2DMultisampleEXTFn && glRenderbufferStorageMultisampleEXTFn);
    if (gUseMsaa) LOGI("Enabled 4x Hardware Tiled MSAA");
  }

  XrGraphicsBindingOpenGLESAndroidKHR bind{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
  bind.display = gDisplay;
  bind.config = cfg;
  bind.context = gContext;

  XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
  sci.systemId = sysId;
  sci.next = &bind;
  CHECK_XR(xrCreateSession(gInstance, &sci, &gSession));

  XrReferenceSpaceCreateInfo rci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
  rci.poseInReferenceSpace.orientation = kId;
  CHECK_XR(xrCreateReferenceSpace(gSession, &rci, &gSpace));

  if (!setupInput()) return false;

  if (hasPassthroughExt) {
    LOAD_PFN(xrCreatePassthroughFB);
    LOAD_PFN(xrCreatePassthroughLayerFB);
    LOAD_PFN(xrDestroyPassthroughLayerFB);
    LOAD_PFN(xrDestroyPassthroughFB);
    if (xrCreatePassthroughFBFn && xrCreatePassthroughLayerFBFn) {
      XrPassthroughCreateInfoFB pci{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
      pci.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
      if (XR_SUCCEEDED(xrCreatePassthroughFBFn(gSession, &pci, &gPassthrough))) {
        XrPassthroughLayerCreateInfoFB lci{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
        lci.passthrough = gPassthrough;
        lci.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
        lci.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
        xrCreatePassthroughLayerFBFn(gSession, &lci, &gPassthroughLayer);
      }
    }
  }

  int saved = gEnv->CallIntMethod(gActivity, gPrefsMethod, -1);
  gPassthroughOn = (gPassthroughLayer != XR_NULL_HANDLE) && ((saved & 1) != 0);
  gShowLabels = (saved & 2) != 0;
  gShowOrbits = (saved & 4) != 0;
  gAutoReturn = (saved & 8) != 0;
  gSoundOn = (saved & 16) != 0;

  XrViewConfigurationView views[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
  uint32_t count = 0;
  CHECK_XR(xrEnumerateViewConfigurationViews(gInstance, sysId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2,
                                             &count, views));

  int64_t formats[128]{};
  CHECK_XR(xrEnumerateSwapchainFormats(gSession, 128, &count, formats));
  int64_t chosenFmt = GL_SRGB8_ALPHA8;
  for (uint32_t i = 0; i < count; i++) {
    if (formats[i] == GL_RGBA8) chosenFmt = GL_RGBA8;
  }

  for (int i = 0; i < 2; i++) {
    EyeTarget& t = gTargets[i];
    XrSwapchainCreateInfo sw{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    sw.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    sw.format = chosenFmt;
    sw.sampleCount = sw.faceCount = sw.arraySize = sw.mipCount = 1;
    sw.width = t.w = views[i].recommendedImageRectWidth;
    sw.height = t.h = views[i].recommendedImageRectHeight;
    CHECK_XR(xrCreateSwapchain(gSession, &sw, &t.chain));
    for (auto& im : t.images) im.type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR;
    CHECK_XR(xrEnumerateSwapchainImages(t.chain, 16, &count, (XrSwapchainImageBaseHeader*)t.images));
    glGenFramebuffers(1, &t.fb);
    glGenRenderbuffers(1, &t.depth);
    glBindRenderbuffer(GL_RENDERBUFFER, t.depth);
    if (gUseMsaa) {
      glRenderbufferStorageMultisampleEXTFn(GL_RENDERBUFFER, 4, GL_DEPTH_COMPONENT24, t.w, t.h);
    } else {
      glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, t.w, t.h);
    }
  }

  LOGI("Antigravity Universe 4.0 initialized successfully");
  return initGraphics();
}

XrTime gLastFrameTime = 0;

bool renderFrame(bool focused) {
  XrFrameState state{XR_TYPE_FRAME_STATE};
  XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
  CHECK_XR(xrWaitFrame(gSession, &wait, &state));

  XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
  CHECK_XR(xrBeginFrame(gSession, &begin));

  XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
  end.displayTime = state.predictedDisplayTime;
  end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;

  XrCompositionLayerProjection proj{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  XrCompositionLayerPassthroughFB bg{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
  XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                            {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
  const XrCompositionLayerBaseHeader* layers[2];
  end.layers = layers;

  if (!state.shouldRender) {
    releaseAllGrabs();
  } else {
    XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
    li.space = gSpace;
    li.displayTime = end.displayTime;
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    XrViewState vs{XR_TYPE_VIEW_STATE};
    uint32_t count = 0;
    CHECK_XR(xrLocateViews(gSession, &li, &vs, 2, &count, views));
    if ((vs.viewStateFlags & 3) != 3 || count != 2) {
      releaseAllGrabs();
    } else {
      gEye = (views[0].pose.position + views[1].pose.position) * 0.5f;
      float dt = (gLastFrameTime == 0)
                     ? 0.014f
                     : clampf((float)((end.displayTime - gLastFrameTime) * 1e-9), 0.001f, 0.05f);
      gLastFrameTime = end.displayTime;
      float budget = state.predictedDisplayPeriod * 1e-9f;
      if (budget > 0) {
        qualityDebt = clampf(qualityDebt + (dt > 1.35f * budget ? 1.f : -.12f), 0, 24);
        if (qualityDebt > 14) lowDetail = true;
        if (qualityDebt < 1) lowDetail = false;
      }

      updateSimulation(end.displayTime, dt, views[0].pose.orientation, focused);
      static int oldMass = -1;
      if (gViewMode == 3 && gDockVisible) {
        int m = int(100 * lab.mass[gSelected] + .5f);
        if (m != oldMass) {
          char s[128];
          snprintf(s, sizeof s, "@Масса  %.2f усл. ед.", m * .01);
          loadTex(130, s);
          oldMass = m;
        }
      }
      static bool reduced = false;
      if (lowDetail != reduced) {
        reduced = lowDetail;
        for (int i = 0; i < 13; i++) {
          glBindTexture(GL_TEXTURE_2D, gTextures[i]);
          glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, reduced ? 1 : 0);
        }
      }

      for (int i = 0; i < 2; i++) {
        EyeTarget& t = gTargets[i];
        uint32_t idx = 0;
        XrSwapchainImageAcquireInfo ac{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        CHECK_XR(xrAcquireSwapchainImage(t.chain, &ac, &idx));
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        CHECK_XR(xrWaitSwapchainImage(t.chain, &wi));

        glBindFramebuffer(GL_FRAMEBUFFER, t.fb);
        if (gUseMsaa) {
          glFramebufferTexture2DMultisampleEXTFn(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                                 t.images[idx].image, 0, 4);
          glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
          if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            LOGE("4x MSAA FBO incomplete, falling back to standard FBO");
            gUseMsaa = false;
            glBindRenderbuffer(GL_RENDERBUFFER, gTargets[0].depth);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, gTargets[0].w, gTargets[0].h);
            glBindRenderbuffer(GL_RENDERBUFFER, gTargets[1].depth);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, gTargets[1].w, gTargets[1].h);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.images[idx].image,
                                   0);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
          }
        } else {
          glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.images[idx].image, 0);
          glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
        }
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;

        glViewport(0, 0, t.w, t.h);
        renderEye(views[i]);

        GLenum invAtt = GL_DEPTH_ATTACHMENT;
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &invAtt);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glFlush();

        XrSwapchainImageReleaseInfo re{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        CHECK_XR(xrReleaseSwapchainImage(t.chain, &re));

        pv[i].pose = views[i].pose;
        pv[i].fov = views[i].fov;
        pv[i].subImage.swapchain = t.chain;
        pv[i].subImage.imageRect.extent = {t.w, t.h};
      }

      if (gPassthroughOn && gPassthroughLayer != XR_NULL_HANDLE) {
        bg.layerHandle = gPassthroughLayer;
        layers[end.layerCount++] = (XrCompositionLayerBaseHeader*)&bg;
        proj.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
      }
      proj.space = gSpace;
      proj.viewCount = 2;
      proj.views = pv;
      layers[end.layerCount++] = (XrCompositionLayerBaseHeader*)&proj;
    }
  }

  CHECK_XR(xrEndFrame(gSession, &end));
  return true;
}

int gQuitFlag = 0;

}  // namespace

extern "C" JNIEXPORT void JNICALL Java_com_antigravity_solarsystem_MainActivity_stopXR(JNIEnv*, jobject) {
  __atomic_store_n(&gQuitFlag, 1, __ATOMIC_RELEASE);
}

extern "C" JNIEXPORT void JNICALL Java_com_antigravity_solarsystem_MainActivity_runXR(JNIEnv* e,
                                                                                      jobject act) {
  gEnv = e;
  gActivity = act;
  jclass cls = e->GetObjectClass(act);
  gTexMethod = e->GetMethodID(cls, "texture", "(Ljava/lang/String;)V");
  gSoundMethod = e->GetMethodID(cls, "sound", "(F)V");
  gPrefsMethod = e->GetMethodID(cls, "prefs", "(I)I");
  gLayoutMethod = e->GetMethodID(cls, "layout", "([FZ)Z");
  gSfxMethod = e->GetMethodID(cls, "sfx", "(I)V");

  __atomic_store_n(&gQuitFlag, 0, __ATOMIC_RELEASE);
  gLastFrameTime = 0;
  bool running = false, focused = false;
  bool ok = setupXR();
  if (!ok) {
    LOGE("setupXR failed: EGL=%x GL=%x", eglGetError(), glGetError());
  }

  while (ok && !__atomic_load_n(&gQuitFlag, __ATOMIC_ACQUIRE)) {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(gInstance, &ev) == XR_SUCCESS) {
      if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) ok = false;
      if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) gReady = false;
      if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
        auto s = ((XrEventDataSessionStateChanged*)&ev)->state;
        focused = (s == XR_SESSION_STATE_FOCUSED);
        if (focused) tryCreateHandTrackers();
        if (s == XR_SESSION_STATE_READY) {
          XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
          bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
          running = XR_SUCCEEDED(xrBeginSession(gSession, &bi));
          ok = running;
        }
        if (s == XR_SESSION_STATE_STOPPING) {
          xrEndSession(gSession);
          running = false;
        }
        if (s == XR_SESSION_STATE_EXITING || s == XR_SESSION_STATE_LOSS_PENDING) {
          ok = false;
        }
      }
      ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }

    if (running && ok) {
      ok = renderFrame(focused);
    } else {
      usleep(10000);
    }
  }

  if (gPassthroughLayer && xrDestroyPassthroughLayerFBFn) xrDestroyPassthroughLayerFBFn(gPassthroughLayer);
  if (gPassthrough && xrDestroyPassthroughFBFn) xrDestroyPassthroughFBFn(gPassthrough);
  for (auto& h : gHands) {
    if (h.tracker && xrDestroyHandTrackerEXTFn) xrDestroyHandTrackerEXTFn(h.tracker);
    h = HandState{};
  }
  if (gSession) xrDestroySession(gSession);
  if (gInstance) xrDestroyInstance(gInstance);
  if (gDisplay != EGL_NO_DISPLAY) {
    eglMakeCurrent(gDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(gDisplay, gSurface);
    eglDestroyContext(gDisplay, gContext);
    eglTerminate(gDisplay);
  }
  gSession = XR_NULL_HANDLE;
  gInstance = XR_NULL_HANDLE;
  gPassthrough = XR_NULL_HANDLE;
  gPassthroughLayer = XR_NULL_HANDLE;
  gDisplay = EGL_NO_DISPLAY;
  gReady = false;
}
