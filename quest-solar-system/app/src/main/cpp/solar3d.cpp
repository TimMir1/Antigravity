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

#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "SolarSystem3D", __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "SolarSystem3D", __VA_ARGS__)

#define CHECK_XR(x)                                    \
  do {                                                 \
    XrResult r_ = (x);                                 \
    if (XR_FAILED(r_)) {                               \
      LOGE("OpenXR error %s -> %d", #x, (int)r_);      \
      return false;                                    \
    }                                                  \
  } while (0)

namespace {

constexpr float kPi = 3.14159265359f;
constexpr float kTau = 6.28318530718f;

float clampf(float x, float a, float b) { return fminf(b, fmaxf(a, x)); }

using V = XrVector3f;
using Q = XrQuaternionf;

constexpr V kUp{0, 1, 0}, kRight{1, 0, 0}, kFront{0, 0, -1};
constexpr Q kId{0, 0, 0, 1};

V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, float b) { return {a.x * b, a.y * b, a.z * b}; }
float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float len(V a) { return sqrtf(dot(a, a)); }
V norm(V a) { return a * (1.0f / fmaxf(1e-6f, len(a))); }
V cross(V a, V b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
V xyz(Q q) { return {q.x, q.y, q.z}; }
Q inv(Q q) { return {-q.x, -q.y, -q.z, q.w}; }
Q axisAngle(V a, float t) {
  V n = norm(a);
  V v = n * sinf(t * 0.5f);
  return {v.x, v.y, v.z, cosf(t * 0.5f)};
}
Q operator*(Q a, Q b) {
  V v = xyz(a) * b.w + xyz(b) * a.w + cross(xyz(a), xyz(b));
  float w = a.w * b.w - dot(xyz(a), xyz(b));
  float k = 1.0f / fmaxf(1e-6f, sqrtf(dot(v, v) + w * w));
  return {v.x * k, v.y * k, v.z * k, w * k};
}
V operator*(Q q, V v) { return v + cross(xyz(q), v * q.w + cross(xyz(q), v)) * 2.0f; }

Q between(V a, V b) {
  float d = clampf(dot(a, b), -1.0f, 1.0f);
  if (d < -0.9999f) return axisAngle(norm(cross(a, fabsf(a.y) < 0.9f ? kUp : kRight)), kPi);
  V v = cross(a, b);
  float k = 1.0f / sqrtf(2.0f + 2.0f * d);
  return {v.x * k, v.y * k, v.z * k, (1.0f + d) * k};
}

Q blendQ(Q a, Q b, float t) {
  float u = (dot(xyz(a), xyz(b)) + a.w * b.w < 0.0f) ? -t : t;
  V v = xyz(a) * (1.0f - t) + xyz(b) * u;
  float w = a.w * (1.0f - t) + b.w * u;
  float k = 1.0f / fmaxf(1e-6f, sqrtf(dot(v, v) + w * w));
  return {v.x * k, v.y * k, v.z * k, w * k};
}

float rayHitSphere(V origin, V dir, V pos, float radius) {
  V offset = pos - origin;
  float t = dot(offset, dir);
  float disc = radius * radius - dot(offset, offset) + t * t;
  if (disc < 0.0f || t + sqrtf(disc) < 0.0f) return 1000.0f;
  return fmaxf(0.01f, t - sqrtf(disc));
}

struct Scene {
  V center{};
  Q turn = kId;
  float scale = 1.0f;
  V world(V p) const { return center + turn * (p * scale); }
};

struct GripState {
  V p{};
  Q q = kId;
  bool down = false;
};

struct SystemNav {
  bool active = false;
  Scene start;
  GripState left, right;
  bool step(Scene& s, GripState a, GripState b, float dt) {
    V edge = b.p - a.p;
    float span = len(edge);
    if (!a.down || !b.down || span < 0.09f) {
      active = false;
      return false;
    }
    if (!active) {
      start = s;
      left = a;
      right = b;
      active = true;
      return true;
    }
    V old = right.p - left.p;
    V dir = norm(edge);
    Q swing = between(norm(old), dir);
    Q wrists = blendQ(a.q * inv(left.q), b.q * inv(right.q), 0.5f) * inv(swing);
    float twist = 2.0f * atan2f(dot(xyz(wrists), dir), wrists.w);
    Q target = axisAngle(dir, twist) * swing * start.turn;
    float alpha = 1.0f - expf(-dt * 24.0f);
    s.turn = blendQ(s.turn, target, alpha);
    V travel = ((a.p - left.p) + (b.p - right.p)) * 0.5f;
    V goal = start.center + travel * 1.45f;
    s.center = s.center + (goal - s.center) * alpha;
    float ratio = span / fmaxf(0.05f, len(old));
    ratio = ratio > 1.03f ? ratio / 1.03f : (ratio < 0.97f ? ratio / 0.97f : 1.0f);
    float wanted = clampf(start.scale * ratio, 0.25f, 3.8f);
    s.scale += (wanted - s.scale) * alpha;
    return false;
  }
};

struct Body {
  const char* file;
  const char* title;
  const char* data;
  const char* fact;
  float radius;
  float orbit;
  float year;
  float day;
  float tilt;
  float ecc;
  float inclDeg;
  float phase;
  V atmoColor;
  float atmoStrength;

  // Dynamic 3D state
  V p{};
  V offset{};       // Local space displacement from natural orbit
  Q userRot = kId;  // Extra 3D rotation from user hands
  V angVel{};       // Free 3D angular velocity when brushed/flicked
  float zoom = 1.0f;
  float curAngle = 0.0f;
  bool hot = false;
};

constexpr int kMainCount = 10; // 0=Sun, 1..8=Planets, 9=Moon
Body gBodies[kMainCount] = {
    {"sun", "Солнце", "Звезда G2V  •  1 392 700 км", "99,86% массы всей Солнечной системы",
     0.145f, 0.0f, 1.0f, 25.4f, 7.25f, 0.0f, 0.0f, 0.0f, {1.0f, 0.45f, 0.08f}, 0.85f},
    {"mercury", "Меркурий", "4 879 км  •  Год 88 суток", "Днём +430°C, ночью -180°C, быстрейшая орбита",
     0.033f, 0.27f, 87.97f, 58.65f, 0.03f, 0.206f, 7.0f, 1.0f, {0.75f, 0.72f, 0.68f}, 0.12f},
    {"venus_atmosphere", "Венера", "12 104 км  •  Год 225 суток", "Вращается в обратную сторону, плотные облака",
     0.052f, 0.43f, 224.7f, -243.0f, 177.4f, 0.007f, 3.39f, 2.1f, {1.0f, 0.76f, 0.36f}, 0.68f},
    {"earth_daymap", "Земля", "12 742 км  •  Год 365,25 суток", "Океаны, живая атмосфера, облака и огни городов",
     0.062f, 0.63f, 365.256f, 0.997f, 23.44f, 0.0167f, 0.0f, 4.7f, {0.22f, 0.58f, 1.0f}, 0.82f},
    {"mars", "Марс", "6 779 км  •  Год 687 суток", "Вулкан Олимп (21 км) и полярные ледяные шапки",
     0.043f, 0.84f, 687.0f, 1.026f, 25.19f, 0.093f, 1.85f, 3.8f, {0.95f, 0.42f, 0.20f}, 0.42f},
    {"jupiter", "Юпитер", "139 820 км  •  Год 11,86 лет", "Газовый гигант, Большое красное пятно и 4 луны",
     0.112f, 1.18f, 4332.6f, 0.414f, 3.13f, 0.049f, 1.31f, 5.55f, {0.95f, 0.75f, 0.52f}, 0.46f},
    {"saturn", "Сатурн", "116 460 км  •  Год 29,46 лет", "Ледяные 3D-кольца с живой тенью и спутник Титан",
     0.096f, 1.60f, 10759.0f, 0.444f, 26.73f, 0.056f, 2.49f, 3.54f, {0.96f, 0.84f, 0.58f}, 0.44f},
    {"uranus", "Уран", "50 724 км  •  Год 84 года", "Ледяной гигант: вращается с кольцами лёжа на боку (98°)",
     0.074f, 2.00f, 30687.0f, -0.718f, 97.77f, 0.046f, 0.77f, 2.5f, {0.38f, 0.88f, 0.96f}, 0.65f},
    {"neptune", "Нептун", "49 244 км  •  Год 164,8 года", "Сверхзвуковые ветры до 2 100 км/ч в метановой дымке",
     0.072f, 2.36f, 60190.0f, 0.671f, 28.32f, 0.009f, 1.77f, 0.42f, {0.20f, 0.46f, 1.0f}, 0.72f},
    {"moon", "Луна", "3 475 км  •  Оборот 27,3 суток", "Естественный спутник Земли, синхронное вращение",
     0.017f, 0.118f, 27.32f, 27.32f, 6.68f, 0.055f, 5.14f, 0.0f, {0.75f, 0.78f, 0.85f}, 0.08f}
};

struct MiniMoon {
  int parent; // 5=Jupiter, 6=Saturn
  float radius;
  float orbit;
  float periodDays;
  float phase;
  V tint;
};

constexpr int kMiniMoonCount = 5;
const MiniMoon gMiniMoons[kMiniMoonCount] = {
    {5, 0.0085f, 0.155f, 1.769f, 0.4f, {1.0f, 0.86f, 0.35f}},  // Ио
    {5, 0.0078f, 0.190f, 3.551f, 2.1f, {0.88f, 0.94f, 1.0f}},  // Европа
    {5, 0.0105f, 0.232f, 7.155f, 4.0f, {0.78f, 0.73f, 0.66f}}, // Ганимед
    {5, 0.0095f, 0.280f, 16.69f, 1.2f, {0.58f, 0.56f, 0.54f}}, // Каллисто
    {6, 0.0115f, 0.255f, 15.95f, 2.8f, {0.96f, 0.68f, 0.28f}}  // Титан
};

Q orbitPlaneRot(const Body& a) {
  float inc = a.inclDeg * kPi / 180.0f;
  return axisAngle({cosf(a.phase), 0.0f, sinf(a.phase)}, inc);
}

V ellipsePoint(const Body& a, float u) {
  V flat = V{cosf(u) - a.ecc, 0.0f, -sinf(u) * sqrtf(1.0f - a.ecc * a.ecc)} * a.orbit;
  return orbitPlaneRot(a) * flat;
}

V calcNaturalOrbit(Body& a, double days) {
  if (a.orbit <= 0.0f) return {0, 0, 0};
  float m = fmodf((float)(days * kTau / a.year) + a.phase, kTau);
  if (m < 0.0f) m += kTau;
  float u = m;
  for (int k = 0; k < 6; k++) u = m + a.ecc * sinf(u);
  a.curAngle = u;
  return ellipsePoint(a, u);
}

// OpenXR & JNI globals
JNIEnv* gEnv = nullptr;
jobject gActivity = nullptr;
jmethodID gTexMethod = nullptr, gSoundMethod = nullptr, gPrefsMethod = nullptr;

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

XrPath toXrPath(const char* s) {
  XrPath p = XR_NULL_PATH;
  xrStringToPath(gInstance, s, &p);
  return p;
}

XrActionSet gActionSet = XR_NULL_HANDLE;
enum ActionId { kActAim, kActGrab, kActTrigger, kActPalm, kActPrimary, kActSecondary, kActBuzz, kActCount };
XrAction gActions[kActCount]{};

struct HandState {
  XrPath userPath = XR_NULL_PATH;
  XrSpace aimSpace = XR_NULL_HANDLE;
  XrSpace palmSpace = XR_NULL_HANDLE;
  XrHandTrackerEXT tracker = XR_NULL_HANDLE;
  GripState sysGrip;

  V pos{}, prevPos{}, vel{}, rayDir{};
  Q rot = kId;

  // Hand-tracking 26 3D joints for articulated holographic hand rendering
  bool hasJoints = false;
  V joints[XR_HAND_JOINT_COUNT_EXT]{};
  float jointRadii[XR_HAND_JOINT_COUNT_EXT]{};
  V pinchPos{}, indexTip{};
  float pinchAmount = 0.0f;

  bool active = false;
  bool pinchOrTriggerDown = false;
  bool justPressed = false;
  bool primaryClick = false;
  bool secondaryClick = false;

  float rayLen = 2.6f;
  int hoverBody = -1;
  int heldBody = -1;
  bool grabIsDirect = false;
  V grabAnchorHand{};
  V grabStartOffset{};
  Q grabStartHandRot = kId;
  Q grabStartBodyRot = kId;
} gHands[2];

float gTwoHandPlanetSpan = 0.0f;
float gTwoHandPlanetStartZoom = 1.0f;
int gTwoHandPlanetIdx = -1;

V gEye{}, gForward{0, 0, -1}, gMenuPos{};
Q gFacing = kId, gMenuRot = kId;
Scene gScene;
SystemNav gNav;

bool gReady = false;
bool gPaused = false;
bool gPassthroughOn = true;
bool gShowLabels = true;
bool gShowOrbits = true;
bool gAutoReturn = true;
bool gSoundOn = false;
bool gMenuOpen = false;
bool gPrevPalmGesture = false;

int gSelected = -1;
int gSpeedIdx = 2; // Default comfortable vivid orbital speed
float gClock = 0.0f;
float gIntroUntil = 0.0f;
float gTrackerRetryTimer = 0.0f;
double gSimDays = 0.0;

const float kSpeedRates[5] = {1.0f / 86400.0f, 0.25f, 1.6f, 12.0f, 85.0f};
const char* kSpeedNames[5] = {
    "@Реальное время (1x)",
    "@Плавно  •  0,25 сут/с",
    "@Наглядно  •  1,6 сут/с",
    "@Быстро  •  12 сут/с",
    "@Космо-турбо  •  85 сут/с"
};

const char* kMenuLabels[10] = {
    "Пауза  /  Пуск",
    "Медленнее",
    "Быстрее",
    "Орбиты и шлейфы",
    "Названия планет",
    "Комната AR  /  Космос",
    "Возврат на орбиту",
    "Космический звук",
    "Сбросить в центр",
    "Закрыть меню"
};

float bodyRadius(int i) {
  return gBodies[i].radius * gBodies[i].zoom * gScene.scale;
}

void updateBodyPositions() {
  for (int i = 0; i < kMainCount; i++) {
    V nat = calcNaturalOrbit(gBodies[i], gSimDays);
    V local = nat + gBodies[i].offset;
    if (i == 9) {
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
    h.rayLen = 2.6f;
  }
}

void resetScene() {
  releaseAllGrabs();
  gScene = {gEye + gForward * 1.32f - kUp * 0.26f, kId, 1.0f};
  gSelected = -1;
  for (auto& b : gBodies) {
    b.offset = {};
    b.userRot = kId;
    b.angVel = {};
    b.zoom = 1.0f;
  }
  updateBodyPositions();
}

void savePrefs() {
  int bits = (gPassthroughOn ? 1 : 0) | (gShowLabels ? 2 : 0) |
             (gShowOrbits ? 4 : 0) | (gAutoReturn ? 8 : 0) | (gSoundOn ? 16 : 0);
  gEnv->CallIntMethod(gActivity, gPrefsMethod, bits);
}

void runMenuCommand(int idx) {
  if (idx == 0) gPaused = !gPaused;
  if (idx == 1 && gSpeedIdx > 0) gSpeedIdx--;
  if (idx == 2 && gSpeedIdx < 4) gSpeedIdx++;
  if (idx == 3) gShowOrbits = !gShowOrbits;
  if (idx == 4) gShowLabels = !gShowLabels;
  if (idx == 5 && gPassthroughLayer != XR_NULL_HANDLE) gPassthroughOn = !gPassthroughOn;
  if (idx == 6) gAutoReturn = !gAutoReturn;
  if (idx == 7) gSoundOn = !gSoundOn;
  if (idx == 8) {
    resetScene();
    gMenuOpen = false;
  }
  if (idx == 9) gMenuOpen = false;
  savePrefs();
}

V menuButtonPos(int i) {
  return gMenuPos + gMenuRot * V{(i % 2 - 0.5f) * 0.28f, (2.0f - (i / 2)) * 0.076f, 0.0f};
}

int hitMenuButton(const HandState& h) {
  if (!gMenuOpen) return -1;
  V p = inv(gMenuRot) * (h.pos - gMenuPos);
  V d = inv(gMenuRot) * h.rayDir;
  if (d.z >= -0.03f || p.z < 0.0f) return -1;
  V hit = p + d * (-p.z / d.z);
  for (int i = 0; i < 10; i++) {
    V localBtn = inv(gMenuRot) * (menuButtonPos(i) - gMenuPos);
    V r = hit - localBtn;
    if (fabsf(r.x) < 0.135f && fabsf(r.y) < 0.036f) return i;
  }
  return -1;
}

void hapticPulse(const HandState& h, float amp = 0.38f, int64_t ns = 30000000) {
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
  strcpy(ai.actionSetName, "solar3d");
  strcpy(ai.localizedActionSetName, "Solar 3D");
  CHECK_XR(xrCreateActionSet(gInstance, &ai, &gActionSet));

  XrPath users[2] = {toXrPath("/user/hand/left"), toXrPath("/user/hand/right")};
  const char* names[kActCount] = {"aim", "grab", "trigger", "palm_pose", "primary", "secondary", "buzz"};
  XrActionType types[kActCount] = {
      XR_ACTION_TYPE_POSE_INPUT,    XR_ACTION_TYPE_FLOAT_INPUT,
      XR_ACTION_TYPE_FLOAT_INPUT,   XR_ACTION_TYPE_POSE_INPUT,
      XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
      XR_ACTION_TYPE_VIBRATION_OUTPUT};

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
      const char* suffix[] = {
          "input/aim/pose",
          "input/squeeze/value",
          "input/trigger/value",
          "input/grip/pose",
          j ? "input/a/click" : "input/x/click",
          j ? "input/b/click" : "input/y/click",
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

  constexpr XrSpaceLocationFlags kTracked =
      XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;

  XrSpaceLocation palmLoc{XR_TYPE_SPACE_LOCATION};
  gi.action = gActions[kActPalm];
  XrActionStatePose gripPose{XR_TYPE_ACTION_STATE_POSE};
  xrGetActionStatePose(gSession, &gi, &gripPose);
  bool gripValid = gripPose.isActive &&
                   XR_SUCCEEDED(xrLocateSpace(h.palmSpace, gSpace, time, &palmLoc)) &&
                   (palmLoc.locationFlags & kTracked) == kTracked;
  float squeezeVal = getFloat(kActGrab);
  bool gripDown = gripValid && squeezeVal > (h.sysGrip.down ? 0.35f : 0.60f);
  h.sysGrip = {palmLoc.pose.position, palmLoc.pose.orientation, gripDown};

  XrSpaceLocation aimLoc{XR_TYPE_SPACE_LOCATION};
  xrLocateSpace(h.aimSpace, gSpace, time, &aimLoc);
  gi.action = gActions[kActAim];
  XrActionStatePose aimPose{XR_TYPE_ACTION_STATE_POSE};
  xrGetActionStatePose(gSession, &gi, &aimPose);

  bool ctrlActive = aimPose.isActive && (aimLoc.locationFlags & kTracked) == kTracked;
  h.hasJoints = false;
  bool down = false;
  V newPos = h.pos;

  // Check Hand Tracking joints first / alongside controllers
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
        h.jointRadii[k] = fmaxf(0.004f, jlocs[k].radius * 0.72f);
      }
      V idxTip = jlocs[XR_HAND_JOINT_INDEX_TIP_EXT].pose.position;
      V thmTip = jlocs[XR_HAND_JOINT_THUMB_TIP_EXT].pose.position;
      h.indexTip = idxTip;
      h.pinchPos = (idxTip + thmTip) * 0.5f;
      newPos = h.pinchPos;
      h.rot = jlocs[XR_HAND_JOINT_PALM_EXT].pose.orientation;
      h.rayDir = norm(h.pinchPos - gEye + kUp * 0.14f);
      float pinchDist = len(idxTip - thmTip);
      h.pinchAmount = clampf((0.065f - pinchDist) / 0.042f, 0.0f, 1.0f);
      down = pinchDist < (h.pinchOrTriggerDown ? 0.044f : 0.026f);

      // Allow two-hand pinch in empty space to also act as system navigation grip
      h.sysGrip = {h.pinchPos, h.rot, false};
    } else {
      h.active = false;
    }
  } else if (ctrlActive) {
    h.active = true;
    newPos = aimLoc.pose.position;
    h.indexTip = newPos;
    h.pinchPos = newPos;
    h.rot = aimLoc.pose.orientation;
    h.rayDir = h.rot * kFront;
    float trig = getFloat(kActTrigger);
    // Allow EITHER trigger OR single-hand grip squeeze to grab individual planets!
    float grabCombined = fmaxf(trig, (!gHands[0].sysGrip.down || !gHands[1].sysGrip.down) ? squeezeVal : 0.0f);
    h.pinchAmount = grabCombined;
    down = grabCombined > (h.pinchOrTriggerDown ? 0.35f : 0.58f);
  } else {
    h.active = false;
  }

  if (h.active) {
    h.vel = (dt > 1e-4f) ? (newPos - h.prevPos) * (1.0f / dt) : V{};
    if (len(h.vel) > 6.0f) h.vel = norm(h.vel) * 6.0f;
    h.prevPos = h.pos;
    h.pos = newPos;
  } else {
    h.vel = {};
  }

  h.justPressed = down && !h.pinchOrTriggerDown;
  h.pinchOrTriggerDown = down;
}

int findDirectTouchPlanet(V handPos, float extraReach) {
  int bestIdx = -1;
  float bestScore = 1e9f;
  for (int i = 0; i < kMainCount; i++) {
    float r = bodyRadius(i);
    float d = len(handPos - gBodies[i].p) - r;
    if (d < extraReach && d < bestScore) {
      bestScore = d;
      bestIdx = i;
    }
  }
  return bestIdx;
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
    resetScene();
    gReady = true;
    gIntroUntil = gClock + 11.0f;
  }

  if (!gPaused) {
    gSimDays += (double)(dt * kSpeedRates[gSpeedIdx]);
  }

  // Integrate spin inertia & smooth return-to-orbit physics on all bodies
  for (int i = 0; i < kMainCount; i++) {
    Body& b = gBodies[i];
    bool isHeld = (gHands[0].heldBody == i) || (gHands[1].heldBody == i);

    // Apply flick/brush angular momentum
    float w = len(b.angVel);
    if (!isHeld && w > 0.001f) {
      b.userRot = axisAngle(b.angVel, w * dt) * b.userRot;
      b.angVel = b.angVel * expf(-dt * 1.65f);
    }

    // Smoothly return displaced planets (and zoom) back to natural orbit when released!
    if (!isHeld && gAutoReturn) {
      float spring = 1.0f - expf(-dt * 2.6f);
      if (len(b.offset) > 0.0004f) {
        b.offset = b.offset * (1.0f - spring);
      } else {
        b.offset = {};
      }
      if (fabsf(b.zoom - 1.0f) > 0.002f) {
        b.zoom += (1.0f - b.zoom) * spring;
      } else {
        b.zoom = 1.0f;
      }
    }
  }

  if (!focused) {
    gEnv->CallVoidMethod(gActivity, gSoundMethod, 2.0f);
    releaseAllGrabs();
    for (auto& h : gHands) h.active = h.sysGrip.down = false;
    updateBodyPositions();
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

  // Left upturned palm gesture OR Left Y button toggles floating 3D menu
  bool palmUp = gHands[0].hasJoints && gHands[0].active &&
                dot(gHands[0].rot * V{0, -1, 0}, kUp) > 0.78f &&
                gHands[0].heldBody < 0;
  if (gHands[0].secondaryClick || (palmUp && !gPrevPalmGesture && !gMenuOpen)) {
    releaseAllGrabs();
    gMenuOpen = !gMenuOpen;
    gMenuRot = gFacing;
    gMenuPos = gEye + gForward * 0.72f - kUp * 0.06f;
    gIntroUntil = 0.0f;
  }
  gPrevPalmGesture = palmUp;

  // Quick controller buttons: Right A = Pause/Play, Left X = Cycle Speed, Right B = Close Menu or Reset
  if (gHands[1].primaryClick) gPaused = !gPaused;
  if (gHands[0].primaryClick) gSpeedIdx = (gSpeedIdx + 1) % 5;
  if (gHands[1].secondaryClick) {
    if (gMenuOpen) gMenuOpen = false;
    else resetScene();
  }

  updateBodyPositions();

  // Check two-hand whole-system grip (either both controller Grips, or both hands pinching empty space)
  bool bothCtrlGrips = gHands[0].sysGrip.down && gHands[1].sysGrip.down;
  bool bothHandEmptyPinch = gHands[0].hasJoints && gHands[1].hasJoints &&
                            gHands[0].pinchOrTriggerDown && gHands[1].pinchOrTriggerDown &&
                            gHands[0].heldBody < 0 && gHands[1].heldBody < 0 &&
                            findDirectTouchPlanet(gHands[0].pos, 0.07f) < 0 &&
                            findDirectTouchPlanet(gHands[1].pos, 0.07f) < 0;

  if (!gMenuOpen && (bothCtrlGrips || bothHandEmptyPinch)) {
    gHands[0].heldBody = gHands[1].heldBody = -1;
    GripState g0 = bothHandEmptyPinch ? GripState{gHands[0].pos, gHands[0].rot, true} : gHands[0].sysGrip;
    GripState g1 = bothHandEmptyPinch ? GripState{gHands[1].pos, gHands[1].rot, true} : gHands[1].sysGrip;
    if (gNav.step(gScene, g0, g1, dt)) {
      hapticPulse(gHands[0], 0.4f);
      hapticPulse(gHands[1], 0.4f);
      gIntroUntil = 0.0f;
    }
    updateBodyPositions();
    return;
  } else {
    gNav.active = false;
  }

  // Two-hand zoom on the SAME grabbed planet!
  if (gHands[0].heldBody >= 0 && gHands[0].heldBody == gHands[1].heldBody) {
    int idx = gHands[0].heldBody;
    float span = fmaxf(0.03f, len(gHands[1].pos - gHands[0].pos));
    if (gTwoHandPlanetIdx != idx) {
      gTwoHandPlanetIdx = idx;
      gTwoHandPlanetSpan = span;
      gTwoHandPlanetStartZoom = gBodies[idx].zoom;
    } else {
      gBodies[idx].zoom = clampf(gTwoHandPlanetStartZoom * (span / gTwoHandPlanetSpan), 0.5f, 4.8f);
    }
  } else {
    gTwoHandPlanetIdx = -1;
  }

  // Per-hand interaction: Menu, Held Planet Move/Rotate, Direct Finger Touch-Spin, or New Grab!
  for (int hi = 0; hi < 2; hi++) {
    HandState& h = gHands[hi];
    HandState& other = gHands[1 - hi];
    h.hoverBody = -1;
    h.rayLen = 2.6f;

    if (!h.active) {
      h.heldBody = -1;
      continue;
    }

    if (gMenuOpen) {
      h.heldBody = -1;
      int btn = hitMenuButton(h);
      if (btn >= 0 && h.justPressed) {
        hapticPulse(h, 0.45f);
        runMenuCommand(btn);
        break;
      }
      continue;
    }

    // Release check
    if (h.heldBody >= 0 && !h.pinchOrTriggerDown) {
      // Transfer wrist/hand velocity into gentle spin inertia on release
      h.heldBody = -1;
    }

    // Active held planet update (move in 3D + rotate in 3D!)
    if (h.heldBody >= 0) {
      Body& body = gBodies[h.heldBody];
      // Primary holder moves position & rotates; if both hold same planet, midpoint moves it!
      if (other.heldBody == h.heldBody) {
        if (hi == 0) {
          V midMove = ((gHands[0].pos - gHands[0].grabAnchorHand) +
                       (gHands[1].pos - gHands[1].grabAnchorHand)) * 0.5f;
          float invScale = 1.0f / (gScene.scale * (h.heldBody == 9 ? gBodies[3].zoom : 1.0f));
          body.offset = h.grabStartOffset + inv(gScene.turn) * (midMove * invScale);
        }
      } else {
        V deltaWorld = h.pos - h.grabAnchorHand;
        float invScale = 1.0f / (gScene.scale * (h.heldBody == 9 ? gBodies[3].zoom : 1.0f));
        body.offset = h.grabStartOffset + inv(gScene.turn) * (deltaWorld * invScale);

        Q deltaRot = inv(gScene.turn) * h.rot * inv(h.grabStartHandRot) * gScene.turn;
        body.userRot = deltaRot * h.grabStartBodyRot;
      }
      body.hot = true;
      h.hoverBody = h.heldBody;
      h.rayLen = h.grabIsDirect ? 0.04f : fmaxf(0.05f, len(body.p - h.pos));
      updateBodyPositions();
      continue;
    }

    // 1. Check DIRECT 3D physical proximity/touch first!
    int nearIdx = findDirectTouchPlanet(h.indexTip, 0.075f);
    if (nearIdx < 0) nearIdx = findDirectTouchPlanet(h.pos, 0.085f);

    if (nearIdx >= 0) {
      Body& body = gBodies[nearIdx];
      body.hot = true;
      h.hoverBody = nearIdx;
      h.rayLen = fmaxf(0.02f, len(body.p - h.pos));

      // Physical finger/controller surface brush -> spin the planet like a real 3D globe!
      float r = bodyRadius(nearIdx);
      float surfDist = len(h.indexTip - body.p);
      if (!h.pinchOrTriggerDown && surfDist < r + 0.032f && len(h.vel) > 0.04f) {
        V radial = norm(h.indexTip - body.p);
        V localRadial = inv(gScene.turn) * radial;
        V localVel = inv(gScene.turn) * h.vel;
        V torque = cross(localRadial, localVel) * (1.15f / fmaxf(0.025f, r));
        if (len(torque) > 12.0f) torque = norm(torque) * 12.0f;
        body.angVel = body.angVel * 0.7f + torque * 0.3f;
        hapticPulse(h, 0.14f, 12000000);
      }

      if (h.justPressed) {
        gIntroUntil = 0.0f;
        gSelected = nearIdx;
        h.heldBody = nearIdx;
        h.grabIsDirect = true;
        h.grabAnchorHand = h.pos;
        h.grabStartOffset = body.offset;
        h.grabStartHandRot = h.rot;
        h.grabStartBodyRot = body.userRot;
        body.angVel = {};
        hapticPulse(h, 0.55f, 45000000);
        continue;
      }
    }

    // 2. Distant Ray Hover & Ray Grab
    if (h.hoverBody < 0) {
      float bestT = 30.0f;
      for (int i = 0; i < kMainCount; i++) {
        float r = bodyRadius(i);
        float t = rayHitSphere(h.pos, h.rayDir, gBodies[i].p, r + 0.018f);
        if (t < bestT) {
          bestT = t;
          h.hoverBody = i;
        }
      }
      if (h.hoverBody >= 0) {
        gBodies[h.hoverBody].hot = true;
        h.rayLen = bestT;
        if (h.justPressed) {
          gIntroUntil = 0.0f;
          gSelected = h.hoverBody;
          Body& body = gBodies[h.hoverBody];
          h.heldBody = h.hoverBody;
          h.grabIsDirect = false;
          h.grabAnchorHand = h.pos;
          h.grabStartOffset = body.offset;
          h.grabStartHandRot = h.rot;
          h.grabStartBodyRot = body.userRot;
          body.angVel = {};
          hapticPulse(h, 0.45f, 35000000);
        }
      } else if (h.justPressed) {
        gSelected = -1;
      }
    }
  }

  static int sAudioTick = 0;
  if (++sAudioTick % 12 == 0) {
    float pan = gSoundOn ? dot(norm(gScene.center - gEye), headRot * kRight) : 2.0f;
    gEnv->CallVoidMethod(gActivity, gSoundMethod, pan);
  }
}

// ============================================================================
// Shaders: 3D Relief Planets, 3D Cloud Shell, 3D Atmosphere Fresnel Halo,
// 3D Rings with Real Planet Shadow, Glowing Orbital Wake Trails & 3D Hands
// ============================================================================

const char* kVS = R"(#version 300 es
precision highp float;
precision highp int;

uniform vec3 eye, pos, scale;
uniform vec4 view, rot, proj;
uniform int kind;
uniform float ecc, param;

out vec3 vNormal;
out vec3 vLocal;
out vec3 vWorld;
out vec2 vUv;

vec3 qrot(vec4 q, vec3 p) {
  return p + 2.0 * cross(q.xyz, cross(q.xyz, p) + q.w * p);
}

void main() {
  int i = gl_VertexID;
  vUv = vec2(float(i % 97) / 96.0, float(i / 97) / 48.0);
  float u = 6.2831853 * vUv.x;
  float v = 3.14159265 * vUv.y;
  vec3 p = vec3(-sin(u) * sin(v), cos(v), -cos(u) * sin(v));

  if (kind == 10) {
    // Saturn / Uranus 3D ring disc (param = inner ratio, e.g. 1.16 or 1.42)
    float rIn = param > 0.1 ? param : 1.16;
    float rOut = param > 1.3 ? 1.82 : 2.34;
    p = vec3(cos(u), 0.0, sin(u)) * mix(rIn, rOut, vUv.y);
  } else if (kind == 11 || kind == 14 || kind == 21) {
    // Billboard quad
    vUv = vec2(float(i % 2), float(i / 2));
    p = vec3(vUv.x - 0.5, 0.5 - vUv.y, 0.0);
  } else if (kind == 12) {
    // Keplerian ellipse with wake angle in vUv.x
    u = float(i) * (6.2831853 / 192.0);
    vUv = vec2(u, 0.0);
    p = vec3(cos(u) - ecc, 0.0, -sin(u) * sqrt(max(0.0, 1.0 - ecc * ecc)));
  } else if (kind == 13) {
    // Line segment from pos to pos + scale
    p = vec3(float(i));
  } else if (kind == 16) {
    // 3D Asteroid Belt (1400 rocky bodies)
    float j = float(i);
    float r = 0.94 + 0.16 * fract(j * 0.381966);
    float ang = j * 1.7113;
    float y = 0.058 * sin(j * 9.173) * fract(j * 0.618);
    p = vec3(cos(ang) * r, y, sin(ang) * r);
  }

  vLocal = p;
  vNormal = qrot(rot, p);
  vWorld = (kind == 13) ? (pos + scale * float(i)) : (pos + qrot(rot, p * scale));
  vec3 c = qrot(view, vWorld - eye);

  if (kind == 16) {
    gl_PointSize = clamp(2.4 * scale.x / max(0.12, -c.z), 1.5, 6.5);
  }

  // Near clip = 0.015m (1.5 cm) for ultra-close 3D hand inspection!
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

uniform vec3 eye, sun, pos, tint;
uniform sampler2D tex, clouds, night;
uniform int kind;
uniform float hot, t, param;

out vec4 color;

void main() {
  // 3D Asteroid belt particles
  if (kind == 16) {
    vec2 pc = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(pc, pc);
    if (r2 > 1.0) discard;
    float shade = 0.45 + 0.55 * max(0.0, -pc.x * 0.6 + pc.y * 0.6);
    color = vec4(vec3(0.78, 0.70, 0.60) * shade, 0.88 * (1.0 - r2));
    return;
  }

  // Selection holographic target reticle
  if (kind == 21) {
    vec2 a = (vUv - 0.5) * 2.0;
    float rad = length(a);
    float ring1 = max(0.0, 1.0 - abs(rad - 0.90) / 0.038);
    float ring2 = max(0.0, 1.0 - abs(rad - 0.76) / 0.018) * 0.55;
    float ang = atan(a.y, a.x);
    float dash = 0.30 + 0.70 * smoothstep(-0.2, 0.3, cos(ang * 4.0 + t * 1.8));
    vec3 col = mix(vec3(0.28, 0.92, 1.0), vec3(1.0, 0.78, 0.28), hot);
    color = vec4(col, (ring1 * dash + ring2));
    return;
  }

  // Glowing 3D hand joints / finger bones / cursor spheres
  if (kind == 22) {
    vec3 n = normalize(vNormal);
    vec3 e = normalize(eye - vWorld);
    float fres = pow(1.0 - abs(dot(n, e)), 2.0);
    vec3 base = mix(vec3(0.22, 0.88, 1.0), vec3(1.0, 0.78, 0.25), hot);
    color = vec4(base + vec3(0.35) * fres, mix(0.78, 0.96, fres));
    return;
  }

  // 3D Volumetric Atmosphere Fresnel Shell (rendered around planets & Sun chromosphere)
  if (kind == 23) {
    vec3 n = normalize(vNormal);
    vec3 e = normalize(eye - vWorld);
    vec3 l = normalize(sun - vWorld);
    float ndote = abs(dot(n, e));
    float rim = pow(clamp(1.0 - ndote, 0.0, 1.0), 2.8);
    float sunFacing = (param > 0.5) ? 1.0 : smoothstep(-0.35, 0.65, dot(n, l));
    // Warm sunset scattering near terminator for Earth
    vec3 c = tint;
    if (param < -0.5) {
      float twilight = exp(-pow(dot(n, l) * 3.2, 2.0));
      c = mix(tint, vec3(1.0, 0.48, 0.16), twilight * 0.55);
    }
    color = vec4(c * (1.15 + 0.35 * hot), rim * sunFacing * abs(param > 0.5 ? 0.75 : 0.72));
    return;
  }

  // Raised 3D Earth Cloud Sphere (separate rotating shell!)
  if (kind == 24) {
    vec3 n = normalize(vNormal);
    vec3 l = normalize(sun - vWorld);
    float cl = texture(clouds, vec2(fract(vUv.x + 0.0025 * t), vUv.y)).r;
    float alpha = smoothstep(0.18, 0.82, cl) * 0.78;
    if (alpha < 0.02) discard;
    float d = dot(n, l);
    float lit = 0.12 + 0.95 * smoothstep(-0.12, 0.65, d);
    vec3 sunset = vec3(1.0, 0.55, 0.28) * exp(-pow(d * 4.5, 2.0)) * 0.35;
    color = vec4(vec3(lit) + sunset, alpha);
    return;
  }

  // Keplerian Orbit + Glowing Comet Wake Trail behind moving planet!
  if (kind == 12) {
    float delta = mod(param - vUv.x + 6.2831853, 6.2831853);
    float trail = exp(-delta * 2.6);
    vec4 base = mix(vec4(0.35, 0.72, 1.0, 0.20), vec4(1.0, 0.78, 0.30, 0.85), hot);
    vec4 wake = mix(vec4(0.32, 0.92, 1.0, 0.88), vec4(1.0, 0.86, 0.42, 1.0), hot);
    color = mix(base, wake, trail * 0.82);
    return;
  }

  // 3D Beam / Hand Finger Bone Line
  if (kind == 13) {
    color = mix(vec4(0.30, 0.90, 1.0, 0.58), vec4(1.0, 0.80, 0.30, 0.90), hot);
    return;
  }

  // 3D Multi-layer Solar Corona Halo
  if (kind == 14) {
    vec2 p = (vUv - 0.5) * 2.0;
    float d = length(p);
    float ang = atan(p.y, p.x);
    float rays = 0.88 + 0.12 * sin(ang * 12.0 + t * 0.9) * cos(ang * 7.0 - t * 0.6);
    float glow = pow(max(0.0, 1.0 - d), 3.1) * rays;
    vec3 col = mix(vec3(1.0, 0.36, 0.04), vec3(1.0, 0.86, 0.42), pow(max(0.0, 1.0 - d), 1.6));
    color = vec4(col, 0.78 * glow);
    return;
  }

  // UI Card / Russian Floating Label
  if (kind == 11) {
    color = texture(tex, vUv);
    if (color.a < 0.02) discard;
    color.rgb += hot * vec3(0.10, 0.26, 0.30);
    return;
  }

  // Saturn & Uranus 3D Rings with REAL 3D Planet Shadow!
  if (kind == 10) {
    vec4 rc = texture(tex, vec2(vUv.y, 0.5));
    if (rc.a < 0.03) discard;
    // Tint icy-cyan for Uranus (param > 1.3), golden-ice for Saturn
    vec3 ringRgb = (param > 1.3) ? (rc.rgb * vec3(0.62, 0.92, 1.05) * 0.95) : (rc.rgb * 1.26);
    float ringAlpha = (param > 1.3) ? (rc.a * 0.52) : (rc.a * 0.92);

    // Exact 3D shadow cast by parent planet sphere (center = pos, radius = tint.x)
    vec3 toSun = normalize(sun - vWorld);
    vec3 rel = vWorld - pos;
    float projSun = dot(rel, toSun);
    float shadow = 1.0;
    if (projSun < 0.0) {
      float perp2 = dot(rel, rel) - projSun * projSun;
      float pr = tint.x;
      shadow = smoothstep(pr * 0.92, pr * 1.05, sqrt(max(0.0, perp2)));
    }
    // Forward/back ice crystal scattering
    vec3 e = normalize(eye - vWorld);
    float scatter = 1.0 + 0.28 * pow(max(0.0, dot(-toSun, e)), 3.0);
    color = vec4(ringRgb * (0.10 + 0.90 * shadow) * scatter, ringAlpha);
    return;
  }

  // Milky Way Deep-Space Skybox
  vec3 c = texture(tex, vUv).rgb;
  if (kind == 15) {
    color = vec4(c, 1.0);
    return;
  }

  vec3 n = normalize(vNormal);
  vec3 e = normalize(eye - vWorld);
  float rim = pow(clamp(1.0 - abs(dot(n, e)), 0.0, 1.0), 3.0);

  // Dynamic 3D Sun Photosphere
  if (kind == 0) {
    vec3 c2 = texture(tex, fract(vUv * 1.8 + vec2(0.018 * t, -0.009 * t))).rgb;
    vec3 c3 = texture(tex, fract(vUv * 2.7 - vec2(0.013 * t, 0.014 * t))).rgb;
    vec3 fire = c * 1.18 + c2 * 0.30 + c3 * 0.18;
    color = vec4(fire + vec3(0.22, 0.08, 0.01) + rim * vec3(0.75, 0.42, 0.08), 1.0);
    return;
  }

  // 3D Micro-Relief Normal Perturbation from High-Res NASA Texture!
  vec3 l = normalize(sun - vWorld);
  vec2 texStep = vec2(1.0 / 1024.0, 1.0 / 512.0);
  float h0 = dot(c, vec3(0.333));
  float hx = dot(texture(tex, vUv + vec2(texStep.x, 0.0)).rgb, vec3(0.333));
  float hy = dot(texture(tex, vUv + vec2(0.0, texStep.y)).rgb, vec3(0.333));
  vec3 upAxis = abs(n.y) < 0.95 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
  vec3 tang = normalize(cross(upAxis, n));
  vec3 bitang = cross(n, tang);
  float bumpScale = (kind == 1 || kind == 4 || kind == 9) ? 2.4 : 1.15;
  vec3 nBump = normalize(n + (tang * (h0 - hx) + bitang * (h0 - hy)) * bumpScale);

  float d = dot(nBump, l);
  float dSmooth = dot(n, l);
  float diff = smoothstep(-0.08, 0.92, d);
  vec3 light = vec3(0.07 + 1.04 * pow(max(0.0, diff), 0.82));

  // Mini-moon custom tint (kind == 25)
  if (kind == 25) {
    c *= tint;
  }

  if (kind == 3) {
    // Earth: Ocean specular reflection + Ground cloud shadow + Night city lights + Rayleigh rim!
    float clShadow = texture(clouds, vec2(fract(vUv.x + 0.0025 * t - 0.004), vUv.y + 0.003)).r;
    float isOcean = smoothstep(0.04, 0.16, c.b - max(c.r, c.g * 0.88));
    vec3 halfVec = normalize(l + e);
    float spec = pow(max(0.0, dot(nBump, halfVec)), 42.0) * isOcean * max(0.0, dSmooth);
    vec3 dayCol = c * light * (1.0 - 0.38 * clShadow) + vec3(1.0, 0.94, 0.82) * spec * 0.72;
    vec3 nightCol = texture(night, vUv).rgb * (1.0 - smoothstep(-0.22, 0.06, dSmooth)) * 1.15;
    vec3 atmo = vec3(0.20, 0.56, 1.0) * rim * (0.32 + 0.75 * max(0.0, dSmooth));
    c = dayCol + nightCol + atmo;
  } else {
    c = c * light + tint * rim * (0.20 + 0.55 * max(0.0, dSmooth));
  }

  // Interactive hover/grab highlight rim
  c += hot * rim * vec3(0.32, 0.90, 1.0) * 0.85;
  color = vec4(c, 1.0);
}
)";

GLuint gProg = 0, gVao = 0, gIbo = 0;
GLuint gTextures[64]{};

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
  glGenerateMipmap(GL_TEXTURE_2D);
}

bool initGraphics() {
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

  static unsigned short sIndices[96 * 48 * 6];
  int idx = 0;
  for (int j = 0; j < 48; j++) {
    for (int i = 0; i < 96; i++) {
      int a = j * 97 + i;
      sIndices[idx++] = (unsigned short)a;
      sIndices[idx++] = (unsigned short)(a + 97);
      sIndices[idx++] = (unsigned short)(a + 1);
      sIndices[idx++] = (unsigned short)(a + 1);
      sIndices[idx++] = (unsigned short)(a + 97);
      sIndices[idx++] = (unsigned short)(a + 98);
    }
  }
  glGenBuffers(1, &gIbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gIbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(sIndices), sIndices, GL_STATIC_DRAW);

  glGenTextures(64, gTextures);
  char buf[512];
  for (int i = 0; i < kMainCount; i++) {
    snprintf(buf, sizeof(buf), "%s.jpg", gBodies[i].file);
    loadTex(i, buf);
    snprintf(buf, sizeof(buf), "@%s", gBodies[i].title);
    loadTex(16 + i, buf);
    snprintf(buf, sizeof(buf), "@%s|%s|%s", gBodies[i].title, gBodies[i].data, gBodies[i].fact);
    loadTex(26 + i, buf);
  }

  loadTex(10, "ring.png");
  loadTex(11, "earth_clouds.jpg");
  loadTex(12, "earth_nightmap.jpg");
  loadTex(15, "stars_milky_way.jpg");

  for (int i = 0; i < 10; i++) {
    snprintf(buf, sizeof(buf), "@%s", kMenuLabels[i]);
    loadTex(36 + i, buf);
  }

  loadTex(46, "@Трогай, крути и хватай планеты руками или курком!|Два захвата — масштаб всей системы   •   Ладонь / Y — Меню");
  for (int i = 0; i < 5; i++) {
    loadTex(47 + i, kSpeedNames[i]);
  }
  loadTex(52, "@Пауза");
  loadTex(53, "@Двумя руками за одну планету — 3D-зум планеты!");

  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, gTextures[11]);
  glUniform1i(uni("clouds"), 1);

  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, gTextures[12]);
  glUniform1i(uni("night"), 2);

  glActiveTexture(GL_TEXTURE0);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

  return !gEnv->ExceptionCheck() && glGetError() == GL_NO_ERROR;
}

V vecAll(float s) { return {s, s, s}; }

void drawItem(int kind, int texSlot, V p, V sc, Q q = kId, float hot = 0.0f, float param = 0.0f, V tint = {1, 1, 1}) {
  glUniform1i(uni("kind"), kind);
  glUniform1f(uni("hot"), hot);
  glUniform1f(uni("param"), param);
  setVec3("pos", p);
  setVec3("scale", sc);
  setVec3("tint", tint);
  setQuat("rot", q);
  glBindTexture(GL_TEXTURE_2D, gTextures[texSlot]);

  if (kind == 11 || kind == 14 || kind == 21)
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  else if (kind == 12)
    glDrawArrays(GL_LINE_LOOP, 0, 192);
  else if (kind == 16)
    glDrawArrays(GL_POINTS, 0, 1400);
  else if (kind == 13)
    glDrawArrays(GL_LINES, 0, 2);
  else
    glDrawElements(GL_TRIANGLES, 96 * 48 * 6, GL_UNSIGNED_SHORT, nullptr);
}

void renderArticulatedHand(const HandState& h) {
  if (!h.active || !h.hasJoints) return;
  float pinchGlow = h.pinchOrTriggerDown ? 1.0f : h.pinchAmount * 0.7f;

  // 5 finger chains in OpenXR XR_HAND_JOINT_* order:
  // Thumb: 1(metacarpal)->2->3->4->5(tip)
  // Index: 6->7->8->9->10
  // Middle: 11->12->13->14->15
  // Ring: 16->17->18->19->20
  // Little: 21->22->23->24->25
  const int chains[5][5] = {
      {1, 2, 3, 4, 5},
      {6, 7, 8, 9, 10},
      {11, 12, 13, 14, 15},
      {16, 17, 18, 19, 20},
      {21, 22, 23, 24, 25}
  };
  for (int f = 0; f < 5; f++) {
    // Wrist (1) to finger base
    if (f > 0) {
      V a = h.joints[XR_HAND_JOINT_WRIST_EXT];
      V b = h.joints[chains[f][0]];
      drawItem(13, 0, a, b - a, kId, pinchGlow * 0.5f);
    }
    for (int s = 0; s < 4; s++) {
      V a = h.joints[chains[f][s]];
      V b = h.joints[chains[f][s + 1]];
      float tipHot = (f <= 1 && s >= 2) ? pinchGlow : pinchGlow * 0.4f;
      drawItem(13, 0, a, b - a, kId, tipHot);
    }
  }
  for (int k = 1; k < XR_HAND_JOINT_COUNT_EXT; k++) {
    bool isTip = (k == 5 || k == 10 || k == 15 || k == 20 || k == 25);
    float r = isTip ? 0.0068f : 0.0048f;
    float hot = (k == 5 || k == 10) ? pinchGlow : 0.15f;
    drawItem(22, 0, h.joints[k], vecAll(r), kId, hot);
  }
}

void drawFloatingPanel(int texSlot, float yOff, float width, int rows) {
  drawItem(11, texSlot, gEye + gFacing * V{0.0f, yOff, -1.05f}, {width, width * rows / 6.2f, 1.0f}, gFacing);
}

void renderEye(const XrView& v) {
  glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glBindVertexArray(gVao);

  setVec3("eye", v.pose.position);
  setVec3("sun", gBodies[0].p);
  setQuat("view", inv(v.pose.orientation));

  const auto& f = v.fov;
  float l = tanf(f.angleLeft), r = tanf(f.angleRight), u = tanf(f.angleUp), d = tanf(f.angleDown);
  glUniform4f(uni("proj"), 2.0f / (r - l), 2.0f / (u - d), (r + l) / (r - l), (u + d) / (u - d));
  glUniform1f(uni("t"), (float)fmod(gSimDays, 1000.0));

  if (!gPassthroughOn) {
    glDepthMask(GL_FALSE);
    drawItem(15, 15, gEye, vecAll(50.0f));
    glDepthMask(GL_TRUE);
  }

  // 1. Opaque 3D Sun, 8 Planets & Earth's Moon
  Q bodyRots[kMainCount];
  for (int i = 0; i < kMainCount; i++) {
    Body& b = gBodies[i];
    float spinAng = fmodf((float)(gSimDays * kTau / b.day), kTau);
    Q tiltQ = axisAngle(kFront, b.tilt * kPi / 180.0f);
    Q q = gScene.turn * b.userRot * tiltQ * axisAngle(kUp, spinAng);
    bodyRots[i] = q;
    float hot = (b.hot || gSelected == i) ? 1.0f : 0.0f;
    drawItem(i, i, b.p, vecAll(bodyRadius(i)), q, hot, 0.0f, b.atmoColor * b.atmoStrength);
  }

  // 2. Galilean Moons of Jupiter (Io, Europa, Ganymede, Callisto) & Saturn's Titan
  for (int m = 0; m < kMiniMoonCount; m++) {
    const MiniMoon& mm = gMiniMoons[m];
    const Body& parent = gBodies[mm.parent];
    float ang = fmodf((float)(gSimDays * kTau / mm.periodDays) + mm.phase, kTau);
    Q parentPlane = gScene.turn * parent.userRot * axisAngle(kFront, parent.tilt * kPi / 180.0f);
    V localPos = V{cosf(ang), 0.0f, -sinf(ang)} * (mm.orbit * parent.zoom * gScene.scale);
    V worldPos = parent.p + parentPlane * localPos;
    float r = mm.radius * parent.zoom * gScene.scale;
    drawItem(25, 9, worldPos, vecAll(r), parentPlane * axisAngle(kUp, ang), 0.0f, 0.0f, mm.tint);
  }

  // 3. Raised 3D Earth Cloud Sphere (true 3D stereo parallax above continents/oceans!)
  glDepthMask(GL_FALSE);
  drawItem(24, 0, gBodies[3].p, vecAll(bodyRadius(3) * 1.018f), bodyRots[3]);

  // 4. 3D Asteroid Belt between Mars and Jupiter
  drawItem(16, 0, gScene.center, vecAll(gScene.scale),
           gScene.turn * axisAngle(kUp, fmodf((float)(gSimDays * kTau / 1680.0), kTau)));

  // 5. Saturn & Uranus 3D Rings with Real 3D Planet Shadow!
  drawItem(10, 10, gBodies[6].p, vecAll(bodyRadius(6)), bodyRots[6], 0.0f, 1.16f, {bodyRadius(6), 0, 0});
  drawItem(10, 10, gBodies[7].p, vecAll(bodyRadius(7)), bodyRots[7], 0.0f, 1.44f, {bodyRadius(7), 0, 0});

  // 6. Keplerian 3D Inclined Orbits with Glowing Comet Motion Wakes
  if (gShowOrbits) {
    for (int i = 1; i < kMainCount; i++) {
      glUniform1f(uni("ecc"), gBodies[i].ecc);
      V center = (i == 9) ? gBodies[3].p : gScene.center;
      float sc = gBodies[i].orbit * gScene.scale * (i == 9 ? gBodies[3].zoom : 1.0f);
      Q planeQ = gScene.turn * orbitPlaneRot(gBodies[i]);
      float hot = (gSelected == i || gBodies[i].hot) ? 1.0f : 0.0f;
      drawItem(12, 0, center, vecAll(sc), planeQ, hot, gBodies[i].curAngle);
    }
  }

  // 7. Additive 3D Volumetric Atmosphere Shells & Solar Corona!
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  // Sun 3D chromosphere shell + volumetric corona
  drawItem(23, 0, gBodies[0].p, vecAll(bodyRadius(0) * 1.085f), bodyRots[0], 0.0f, 1.0f, gBodies[0].atmoColor);
  drawItem(14, 0, gBodies[0].p, vecAll(bodyRadius(0) * 4.8f), gFacing);

  // Planetary 3D Fresnel atmosphere halos (Venus, Earth, Mars, Jupiter, Saturn, Uranus, Neptune)
  for (int i = 2; i <= 8; i++) {
    float shellScale = (i == 3) ? 1.068f : (i == 2 ? 1.055f : 1.045f);
    float mode = (i == 3) ? -1.0f : 0.0f; // -1 enables sunset twilight scattering on Earth
    float hot = (gBodies[i].hot || gSelected == i) ? 1.0f : 0.0f;
    drawItem(23, 0, gBodies[i].p, vecAll(bodyRadius(i) * shellScale), bodyRots[i],
             hot, mode, gBodies[i].atmoColor * gBodies[i].atmoStrength);
  }
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glDepthMask(GL_TRUE);

  // 8. 3D Billboard Labels & Target Reticles
  for (int i = 0; i < kMainCount; i++) {
    V p = gBodies[i].p;
    float dist = len(gEye - p);
    float rad = bodyRadius(i);
    if (dist < rad + 0.02f) continue;
    Q bill = between(V{0, 0, 1}, norm(gEye - p));

    if ((gBodies[i].hot || gSelected == i) && !gMenuOpen) {
      glDepthMask(GL_FALSE);
      drawItem(21, 0, p, vecAll(rad * 2.45f + 0.014f), bill, gSelected == i ? 1.0f : 0.0f);
      glDepthMask(GL_TRUE);
    }
    if ((gShowLabels && i != 9) || gSelected == i || gBodies[i].hot) {
      if (gNav.active && gSelected != i) continue;
      float w = clampf(dist * 0.145f, 0.068f, 0.52f);
      drawItem(11, 16 + i, p + kUp * (rad * 1.18f + w * 0.16f),
               {w, w / 6.0f, 1.0f}, bill, gSelected == i ? 1.0f : 0.0f);
    }
  }

  // 9. Floating 3D HUD / Russian Info Cards / Menu
  glDisable(GL_DEPTH_TEST);
  if (gMenuOpen) {
    for (int i = 0; i < 10; i++) {
      bool on = (i == 0 && gPaused) || (i == 3 && gShowOrbits) || (i == 4 && gShowLabels) ||
                (i == 5 && !gPassthroughOn) || (i == 6 && gAutoReturn) || (i == 7 && gSoundOn);
      bool hov = (gHands[0].active && hitMenuButton(gHands[0]) == i) ||
                 (gHands[1].active && hitMenuButton(gHands[1]) == i);
      drawItem(11, 36 + i, menuButtonPos(i), {0.265f, 0.062f, 1.0f}, gMenuRot, (on || hov) ? 1.0f : 0.0f);
    }
    drawItem(11, gPaused ? 52 : (47 + gSpeedIdx), gMenuPos + kUp * 0.245f, {0.30f, 0.056f, 1.0f}, gMenuRot);
  } else if (gNav.active) {
    V p0 = gHands[0].hasJoints ? gHands[0].pos : gHands[0].sysGrip.p;
    V p1 = gHands[1].hasJoints ? gHands[1].pos : gHands[1].sysGrip.p;
    drawItem(13, 0, p0, p1 - p0, kId, 1.0f);
  } else {
    if (gSelected >= 0) {
      drawFloatingPanel(26 + gSelected, -0.45f, 0.54f, 3);
      if (gHands[0].heldBody == gSelected || gHands[1].heldBody == gSelected) {
        drawFloatingPanel(53, 0.42f, 0.52f, 1);
      }
    } else if (gClock < gIntroUntil) {
      drawFloatingPanel(46, 0.42f, 0.62f, 2);
    }
  }
  glEnable(GL_DEPTH_TEST);

  // 10. Render 3D Articulated Holographic Hands + Tactile Laser Beams
  for (int j = 0; j < 2; j++) {
    const HandState& h = gHands[j];
    if (!h.active) continue;

    if (h.hasJoints) {
      renderArticulatedHand(h);
    }

    // Show clean targeting ray when pointing at menu or distant planets (hide ray during direct touch!)
    bool showRay = !h.hasJoints || gMenuOpen || (h.hoverBody >= 0 && !h.grabIsDirect && h.rayLen > 0.22f);
    if (showRay && !gNav.active) {
      float dist = h.rayLen;
      if (gMenuOpen && hitMenuButton(h) >= 0) {
        V n = gMenuRot * kFront;
        dist = dot(gMenuPos - h.pos, n) / dot(h.rayDir, n);
        glDisable(GL_DEPTH_TEST);
      }
      float hot = h.pinchOrTriggerDown ? 1.0f : 0.0f;
      drawItem(13, 0, h.pos, h.rayDir * dist, kId, hot);
      drawItem(22, 0, h.pos, vecAll(h.pinchOrTriggerDown ? 0.015f : 0.009f), kId, hot);
      if (h.hoverBody >= 0 || (gMenuOpen && hitMenuButton(h) >= 0)) {
        drawItem(22, 0, h.pos + h.rayDir * dist, vecAll(clampf(dist * 0.0045f, 0.004f, 0.022f)), kId, 1.0f);
      }
      glEnable(GL_DEPTH_TEST);
    }
  }
}

// ============================================================================
// OpenXR + EGL Session Management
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

  const char* enabledExts[6] = {
      XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
      XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME
  };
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
  strcpy(ici.applicationInfo.engineName, "Antigravity3D");
  ici.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
  ici.applicationInfo.applicationVersion = 2;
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
  const EGLint cfgAttr[] = {
      EGL_RENDERABLE_TYPE, 0x40, // EGL_OPENGL_ES3_BIT
      EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
      EGL_NONE
  };
  if (!eglChooseConfig(gDisplay, cfgAttr, &cfg, 1, &numCfg) || !numCfg) return false;
  const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  const EGLint surfAttr[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  gContext = eglCreateContext(gDisplay, cfg, EGL_NO_CONTEXT, ctxAttr);
  gSurface = eglCreatePbufferSurface(gDisplay, cfg, surfAttr);
  if (!eglMakeCurrent(gDisplay, gSurface, gSurface, gContext)) return false;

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
  CHECK_XR(xrEnumerateViewConfigurationViews(gInstance, sysId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &count, views));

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
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, t.w, t.h);
  }

  LOGI("SolarSystem3D OpenXR + GLES3 initialized successfully");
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
  XrCompositionLayerProjectionView pv[2] = {
      {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
      {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}
  };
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
      float dt = (gLastFrameTime == 0) ? 0.014f : clampf((float)((end.displayTime - gLastFrameTime) * 1e-9), 0.001f, 0.05f);
      gLastFrameTime = end.displayTime;

      updateSimulation(end.displayTime, dt, views[0].pose.orientation, focused);

      for (int i = 0; i < 2; i++) {
        EyeTarget& t = gTargets[i];
        uint32_t idx = 0;
        XrSwapchainImageAcquireInfo ac{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        CHECK_XR(xrAcquireSwapchainImage(t.chain, &ac, &idx));
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        CHECK_XR(xrWaitSwapchainImage(t.chain, &wi));

        glBindFramebuffer(GL_FRAMEBUFFER, t.fb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.images[idx].image, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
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

} // namespace

extern "C" JNIEXPORT void JNICALL
Java_com_antigravity_solarsystem_MainActivity_stopXR(JNIEnv*, jobject) {
  __atomic_store_n(&gQuitFlag, 1, __ATOMIC_RELEASE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_antigravity_solarsystem_MainActivity_runXR(JNIEnv* e, jobject act) {
  gEnv = e;
  gActivity = act;
  jclass cls = e->GetObjectClass(act);
  gTexMethod = e->GetMethodID(cls, "texture", "(Ljava/lang/String;)V");
  gSoundMethod = e->GetMethodID(cls, "sound", "(F)V");
  gPrefsMethod = e->GetMethodID(cls, "prefs", "(I)I");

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
