#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#ifndef TEST
#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#else
struct XrVector3f {
  float x, y, z;
};
struct XrQuaternionf {
  float x, y, z, w;
};
#endif
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#define LOG(...) __android_log_print(ANDROID_LOG_ERROR, "Antigravity", __VA_ARGS__)
#define CHECK(x)             \
  do {                       \
    XrResult r_ = (x);       \
    if (XR_FAILED(r_)) {     \
      LOG("%s: %d", #x, r_); \
      return false;          \
    }                        \
  } while (0)
constexpr float pi = 3.14159265f, tau = 2 * pi;
float clamp(float x, float a, float b) { return fminf(b, fmaxf(a, x)); }
using V = XrVector3f;
using Q = XrQuaternionf;
constexpr V up{0, 1, 0}, right{1, 0, 0}, front{0, 0, -1};
constexpr Q id{0, 0, 0, 1};
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, float b) { return {a.x * b, a.y * b, a.z * b}; }
float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float len(V a) { return sqrtf(dot(a, a)); }
V norm(V a) { return a * (1 / fmaxf(1e-6f, len(a))); }
V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V xyz(Q q) { return {q.x, q.y, q.z}; }
Q inv(Q q) { return {-q.x, -q.y, -q.z, q.w}; }
Q axis(V a, float t) {
  V v = a * sinf(t * .5f);
  return {v.x, v.y, v.z, cosf(t * .5f)};
}
Q operator*(Q a, Q b) {
  V v = xyz(a) * b.w + xyz(b) * a.w + cross(xyz(a), xyz(b));
  float w = a.w * b.w - dot(xyz(a), xyz(b));
  float k = 1 / sqrtf(dot(v, v) + w * w);
  return {v.x * k, v.y * k, v.z * k, w * k};
}
V operator*(Q q, V v) { return v + cross(xyz(q), v * q.w + cross(xyz(q), v)) * 2; }
struct Body {
  const char* file;
  const char* title;
  const char* data;
  float radius, orbit, year, day, tilt, ecc, phase;
  V p{}, omega{};
  Q rot = id;
  float size = 1;
  bool detached = false, hot = false, back = false;
};
Body b[] = {
    {"sun", "Солнце", "Звезда  •  1 392 700 км", .134, 0, 1, 25, 7, 0, 0},
    {"mercury", "Меркурий", "4 879 км  •  Год 88 суток", .032, .25, 87.97, 58.65, .03, .206, 1},
    {"venus_atmosphere", "Венера", "12 104 км  •  Год 225 суток", .051, .41, 224.7, 243, 177.4,
     .007, 2.1},
    {"earth_daymap", "Земля", "12 742 км  •  Год 365,25 суток", .059, .61, 365.256, .997, 23.44,
     .0167, 4.7},
    {"mars", "Марс", "6 779 км  •  Год 687 суток", .04, .81, 687, 1.026, 25.2, .093, 3.8},
    {"jupiter", "Юпитер", "139 820 км  •  Год 11,86 лет", .105, 1.13, 4332.6, .414, 3.13, .049,
     5.55},
    {"saturn", "Сатурн", "116 460 км  •  Год 29,46 лет", .092, 1.54, 10759, .444, 26.7, .056, 3.54},
    {"uranus", "Уран", "50 724 км  •  Год 84 года", .072, 1.94, 30687, .718, 97.8, .046, 2.5},
    {"neptune", "Нептун", "49 244 км  •  Год 164,8 года", .07, 2.29, 60190, .671, 28.3, .009, .42},
    {"moon", "Луна", "3 475 км  •  Оборот 27,3 суток", .016, .107, 27.32, 27.32, 6.7, .055, 0}};
V ellipse(Body& a, float u) {
  return V{cosf(u) - a.ecc, 0, -sinf(u) * sqrtf(1 - a.ecc * a.ecc)} * a.orbit;
}
V orbit(Body& a, double days) {
  float m = fmod(days * tau / a.year + a.phase, tau), u = m;
  for (int k = 0; k < 6; k++) u = m + a.ecc * sinf(u);
  return ellipse(a, u);
}
float resized(float base, float size, float ratio) {
  return clamp(base * size * ratio, .025f, 2.50f) / base;
}
V outside(V p, V eye, float radius, V forward) {
  V v = p - eye;
  float safe = radius + .22f;
  return len(v) < safe ? eye + (len(v) < .001f ? forward : norm(v)) * safe : p;
}
#ifndef TEST
JNIEnv* env;
jobject activity;
jmethodID texture, sound, prefs;
XrInstance instance;
XrSession session;
XrSpace space;
XrPassthroughFB pass;
XrPassthroughLayerFB layer;
#define FN(f) PFN_##f f##Fn = nullptr
FN(xrCreateHandTrackerEXT);
FN(xrLocateHandJointsEXT);
FN(xrDestroyHandTrackerEXT);
FN(xrCreatePassthroughFB);
FN(xrCreatePassthroughLayerFB);
FN(xrDestroyPassthroughFB);
FN(xrDestroyPassthroughLayerFB);
#define GET(f) xrGetInstanceProcAddr(instance, #f, (PFN_xrVoidFunction*)&f##Fn)
XrPath path(const char* s) {
  XrPath p = 0;
  xrStringToPath(instance, s, &p);
  return p;
}
XrActionSet actions;
struct Hand {
  XrPath user;
  XrSpace aim;
  XrHandTrackerEXT tracker;
  V p, d, offset;
  Q q, prev;
  bool active, down, pressed, secondary, primary, fingers;
  float stick;
  int held = -1, hover = -1;
} hands[2];
enum { Aim, Grab, Trigger, Stick, Primary, Secondary, Buzz, Count };
XrAction act[Count];
bool setupInput(bool tracking) {
  XrActionSetCreateInfo ai{XR_TYPE_ACTION_SET_CREATE_INFO};
  strcpy(ai.actionSetName, "solar");
  strcpy(ai.localizedActionSetName, "Solar");
  CHECK(xrCreateActionSet(instance, &ai, &actions));
  XrPath users[] = {path("/user/hand/left"), path("/user/hand/right")};
  const char* names[] = {"aim", "grab", "trigger", "stick", "primary", "secondary", "buzz"};
  XrActionType types[] = {XR_ACTION_TYPE_POSE_INPUT,      XR_ACTION_TYPE_FLOAT_INPUT,
                          XR_ACTION_TYPE_FLOAT_INPUT,     XR_ACTION_TYPE_VECTOR2F_INPUT,
                          XR_ACTION_TYPE_BOOLEAN_INPUT,   XR_ACTION_TYPE_BOOLEAN_INPUT,
                          XR_ACTION_TYPE_VIBRATION_OUTPUT};
  XrActionSuggestedBinding binds[2 * Count];
  for (int i = 0; i < Count; i++) {
    XrActionCreateInfo a{XR_TYPE_ACTION_CREATE_INFO};
    a.actionType = types[i];
    a.countSubactionPaths = 2;
    a.subactionPaths = users;
    strcpy(a.actionName, names[i]);
    strcpy(a.localizedActionName, names[i]);
    CHECK(xrCreateAction(actions, &a, &act[i]));
    for (int j = 0; j < 2; j++) {
      const char* suffix[] = {"input/aim/pose",
                              "input/squeeze/value",
                              "input/trigger/value",
                              "input/thumbstick",
                              j ? "input/a/click" : "input/x/click",
                              j ? "input/b/click" : "input/y/click",
                              "output/haptic"};
      char buf[128];
      snprintf(buf, 128, "/user/hand/%s/%s", j ? "right" : "left", suffix[i]);
      binds[i * 2 + j] = {act[i], path(buf)};
    }
  }
  XrInteractionProfileSuggestedBinding bind{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
  bind.interactionProfile = path("/interaction_profiles/oculus/touch_controller");
  bind.suggestedBindings = binds;
  bind.countSuggestedBindings = 2 * Count;
  CHECK(xrSuggestInteractionProfileBindings(instance, &bind));
  XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
  attach.countActionSets = 1;
  attach.actionSets = &actions;
  CHECK(xrAttachSessionActionSets(session, &attach));
  if (tracking) {
    GET(xrCreateHandTrackerEXT);
    GET(xrLocateHandJointsEXT);
    GET(xrDestroyHandTrackerEXT);
  }
  for (int j = 0; j < 2; j++) {
    Hand& h = hands[j];
    h.user = users[j];
    XrActionSpaceCreateInfo info{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    info.action = act[Aim];
    info.poseInActionSpace.orientation = id;
    info.subactionPath = h.user;
    CHECK(xrCreateActionSpace(session, &info, &h.aim));
    if (tracking && xrCreateHandTrackerEXTFn && xrLocateHandJointsEXTFn) {
      XrHandTrackerCreateInfoEXT t{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
      t.hand = j ? XR_HAND_RIGHT_EXT : XR_HAND_LEFT_EXT;
      t.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
      xrCreateHandTrackerEXTFn(session, &t, &h.tracker);
    }
  }
  return true;
}
void readHand(Hand& h, XrTime time, V eye) {
  XrActionStateGetInfo g{XR_TYPE_ACTION_STATE_GET_INFO};
  g.subactionPath = h.user;
  auto value = [&](int i) {
    g.action = act[i];
    XrActionStateFloat f{XR_TYPE_ACTION_STATE_FLOAT};
    xrGetActionStateFloat(session, &g, &f);
    return f.isActive ? f.currentState : 0.f;
  };
  auto click = [&](int i) {
    g.action = act[i];
    XrActionStateBoolean f{XR_TYPE_ACTION_STATE_BOOLEAN};
    xrGetActionStateBoolean(session, &g, &f);
    return f.isActive && f.changedSinceLastSync && f.currentState;
  };
  h.primary = click(Primary);
  h.secondary = click(Secondary);
  g.action = act[Stick];
  XrActionStateVector2f joy{XR_TYPE_ACTION_STATE_VECTOR2F};
  xrGetActionStateVector2f(session, &g, &joy);
  h.stick = fabsf(joy.currentState.y) > .15 ? joy.currentState.y : 0;
  XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
  xrLocateSpace(h.aim, space, time, &loc);
  g.action = act[Aim];
  XrActionStatePose pose{XR_TYPE_ACTION_STATE_POSE};
  xrGetActionStatePose(session, &g, &pose);
  h.active = pose.isActive && (loc.locationFlags & 3) == 3;
  h.fingers = false;
  bool down = false;
  if (h.active) {
    h.p = loc.pose.position;
    h.q = loc.pose.orientation;
    h.d = h.q * front;
    down = fmaxf(value(Grab), value(Trigger)) > (h.down ? .36f : .64f);
  } else if (h.tracker) {
    XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT]{};
    XrHandJointLocationsEXT out{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
    out.jointCount = XR_HAND_JOINT_COUNT_EXT;
    out.jointLocations = joints;
    XrHandJointsLocateInfoEXT info{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
    info.baseSpace = space;
    info.time = time;
    if (XR_SUCCEEDED(xrLocateHandJointsEXTFn(h.tracker, &info, &out)) && out.isActive &&
        (joints[10].locationFlags & 2) && (joints[5].locationFlags & 2) &&
        (joints[0].locationFlags & 1)) {
      h.active = h.fingers = true;
      V a = joints[10].pose.position, c = joints[5].pose.position;
      h.p = (a + c) * .5;
      h.q = joints[0].pose.orientation;
      h.d = norm(h.p - eye + up * .17);
      down = len(a - c) < (h.down ? .043 : .025);
    }
  }
  h.pressed = down && !h.down;
  h.down = down;
}
V center, eye, forward, menuPos;
Q facing, menuQ;
bool ready = false, paused = false, mr = true, labels = true, paths = true, music = false,
     menu = false;
int selected = -1, speed = 1;
float zoom = 1, span = 0, clockTime = 0;
double days = 0;
float rates[] = {1.f / 86400, .08f, 1, 10, 100};
const char* buttons[] = {
    "Пауза  /  Пуск",     "Медленнее", "Быстрее",         "Орбиты",      "Названия",
    "Комната  /  Космос", "Звук",      "Собрать систему", "Рассмотреть", "Закрыть"};
float radius(int i) { return b[i].radius * zoom * b[i].size; }
V home(int i) {
  return i == 9 ? b[3].p + orbit(b[i], days) * (zoom * b[3].size)
                : center + orbit(b[i], days) * zoom;
}
void reset() {
  center = eye + forward * 1.35f - up * .29f;
  zoom = 1;
  selected = -1;
  span = 0;
  for (auto& h : hands) h.held = -1;
  for (auto& a : b) {
    a.detached = a.back = false;
    a.rot = id;
    a.omega = {};
    a.size = 1;
  }
}
void command(int i) {
  if (i == 0) paused = !paused;
  if (i == 1 && speed > 0) speed--;
  if (i == 2 && speed < 4) speed++;
  if (i == 3) paths = !paths;
  if (i == 4) labels = !labels;
  if (i == 5 && layer) mr = !mr;
  if (i == 6) music = !music;
  if (i == 7) reset();
  if (i == 8) {
    for (auto& h : hands) h.held = -1;
    if (selected < 1) selected = 3;
    Body& a = b[selected];
    a.detached = true;
    a.back = false;
    a.p = eye + forward * .74f - up * .06f;
    a.size = .236f / (a.radius * zoom);
  }
  if (i >= 7) menu = false;
  env->CallIntMethod(activity, prefs, (int)mr + 2 * labels + 4 * paths + 8 * music);
}
V buttonPos(int i) { return menuPos + menuQ * V{(i % 2 - .5f) * .265f, (2 - i / 2) * .072f, 0}; }
int hitButton(Hand& h) {
  if (!menu) return -1;
  V p = inv(menuQ) * (h.p - menuPos), d = inv(menuQ) * h.d;
  if (d.z >= -.03 || p.z < 0) return -1;
  V v = p + d * (-p.z / d.z);
  for (int i = 0; i < 10; i++) {
    V r = v - inv(menuQ) * (buttonPos(i) - menuPos);
    if (fabsf(r.x) < .13 && fabsf(r.y) < .035) return i;
  }
  return -1;
}
void update(XrTime time, float dt, Q head, bool focused) {
  clockTime += dt;
  forward = norm(V{(head * front).x, 0, (head * front).z});
  facing = axis(up, atan2f(-forward.x, -forward.z));
  if (!ready) {
    reset();
    ready = true;
  }
  if (!paused) days += dt * rates[speed];
  for (int i = 0; i < 10; i++) {
    Body& a = b[i];
    a.hot = false;
    if (!a.detached) a.p = home(i);
    if (a.back) {
      float t = 1 - expf(-dt * 6);
      a.p = a.p + (home(i) - a.p) * t;
      a.size += (1 - a.size) * t;
      if (len(a.p - home(i)) < .012 && fabsf(a.size - 1) < .01) {
        a.detached = a.back = false;
        a.size = 1;
        a.rot = id;
      }
    }
    if (!paused && hands[0].held != i && hands[1].held != i && len(a.omega) > .01) {
      a.rot = axis(norm(a.omega), len(a.omega) * dt) * a.rot;
      a.omega = a.omega * expf(-dt * 1.25);
    }
  }
  if (!focused) {
    env->CallVoidMethod(activity, sound, 2.f);
    for (auto& h : hands) {
      h.active = false;
      h.held = -1;
    }
    return;
  }
  XrActiveActionSet set{actions, XR_NULL_PATH};
  XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
  sync.countActiveActionSets = 1;
  sync.activeActionSets = &set;
  xrSyncActions(session, &sync);
  for (auto& h : hands) readHand(h, time, eye);
  if (hands[1].primary) command(0);
  if (hands[1].secondary) {
    if (selected >= 0 && b[selected].detached) {
      b[selected].back = true;
      b[selected].omega = {};
      for (auto& h : hands)
        if (h.held == selected) h.held = -1;
      selected = -1;
    } else
      reset();
  }
  if (hands[0].primary) {
    if (hands[1].hover > 0) selected = hands[1].hover;
    command(8);
  }
  static bool palm = false;
  bool show = hands[0].fingers && hands[0].active && dot(hands[0].q * V{0, -1, 0}, up) > .78;
  if (hands[0].secondary || (show && !palm && !menu)) {
    menu = !menu;
    menuQ = facing;
    menuPos = eye + forward * .68f - up * .10f;
  }
  palm = show;
  if (hands[0].active && hands[0].held < 0)
    zoom = clamp(zoom * expf(hands[0].stick * dt), .24, 2.4);
  for (auto& h : hands) {
    if (!h.down) h.held = -1;
    h.hover = -1;
    if (!h.active) continue;
    int key = hitButton(h);
    if (key >= 0 && h.held < 0) {
      if (h.pressed) command(key);
      continue;
    }
    float best = 10;
    for (int i = 0; i < 10; i++) {
      V v = b[i].p - h.p;
      float d = dot(v, h.d), r = radius(i) + .016f;
      float s = r * r - dot(v, v) + d * d;
      float t = len(v) < r + .055 ? len(v) - r - .055f : ((d > 0 && s >= 0) ? d - sqrtf(s) : 11.f);
      if (t < best) {
        best = t;
        h.hover = i;
      }
    }
    if (h.hover >= 0) b[h.hover].hot = true;
    if (h.pressed && h.hover >= 0) {
      selected = h.held = h.hover;
      Body& a = b[selected];
      a.detached = true;
      a.back = false;
      a.omega = {};
      h.offset = inv(h.q) * (a.p - h.p);
      h.prev = h.q;
      if (!h.fingers) {
        XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
        hi.action = act[Buzz];
        hi.subactionPath = h.user;
        XrHapticVibration pulse{XR_TYPE_HAPTIC_VIBRATION};
        pulse.duration = 35000000;
        pulse.amplitude = .5;
        xrApplyHapticFeedback(session, &hi, (XrHapticBaseHeader*)&pulse);
      }
    }
  }
  bool both = hands[0].held >= 0 && hands[0].held == hands[1].held;
  if (both) {
    Body& a = b[hands[0].held];
    float dist = fmaxf(.07, len(hands[0].p - hands[1].p));
    if (span > 0) a.size = resized(a.radius * zoom, a.size, dist / span);
    a.p = outside(a.p, eye, a.radius * zoom, forward);
    span = dist;
    for (auto& h : hands) {
      h.offset = inv(h.q) * (a.p - h.p);
      h.prev = h.q;
    }
  } else {
    span = 0;
    for (auto& h : hands)
      if (h.held >= 0) {
        Body& a = b[h.held];
        Q delta = h.q * inv(h.prev);
        h.prev = h.q;
        a.rot = delta * a.rot;
        V w = xyz(delta) * ((delta.w < 0 ? -2 : 2) / fmaxf(.005, dt));
        a.omega = norm(w) * fminf(6, len(w));
        a.size = clamp(a.size * expf(h.stick * dt * 1.5f), .025f / (a.radius * zoom),
                       2.5f / (a.radius * zoom));
        V offset = h.q * h.offset;
        if (len(offset) > .53f) h.offset = h.offset * fmaxf(.53f / len(offset), expf(-dt * 4));
        a.p = h.p + offset;
        a.p = outside(a.p, eye, radius(h.held), forward);
      }
  }
  static int frame = 0;
  if (++frame % 12 == 0)
    env->CallVoidMethod(activity, sound, music ? dot(norm(b[0].p - eye), head * right) : 2.f);
}
const char* vs = R"(#version 300 es
uniform vec3 eye,pos,scale;
uniform vec4 view,rot,proj;
uniform int kind;
uniform float ecc;
out vec3 normal,world;
out vec2 uv;
vec3 turn(vec4 q,vec3 p){return p+2.*cross(q.xyz,cross(q.xyz,p)+q.w*p);}
void main(){
 int i=gl_VertexID;
 uv=vec2(float(i%97)/96.,float(i/97)/48.);
 float u=6.2831853*uv.x,v=3.14159265*uv.y;
 vec3 p=vec3(-sin(u)*sin(v),cos(v),-cos(u)*sin(v));
 if(kind==10)p=vec3(cos(u),0.,sin(u))*mix(1.14,2.32,uv.y);
 if(kind==11||kind==14){uv=vec2(i%2,i/2);p=vec3(uv.x-.5,.5-uv.y,0.);}
 if(kind==12){u=float(i)*.032724923;p=vec3(cos(u)-ecc,0.,-sin(u)*sqrt(1.-ecc*ecc));}
 if(kind==13)p=vec3(float(i));
 if(kind==16){
  float j=float(i);
  float r=.925+.087*fract(j*.381966);
  p=vec3(cos(j*1.711)*r,.051*sin(j*9.17),sin(j*1.711)*r);
  gl_PointSize=1.5+2.5*fract(j*.723);
 }
 normal=turn(rot,p);
 world=pos+turn(rot,p*scale);
 vec3 c=turn(view,world-eye);
 gl_Position=vec4(c.xy*proj.xy+c.z*proj.zw,-1.0005*c.z-.04,-c.z);
})";
const char* fs = R"(#version 300 es
precision highp float;
precision highp int;
in vec3 normal,world;
in vec2 uv;
uniform vec3 eye,sun;
uniform sampler2D tex,clouds,night;
uniform int kind;
uniform float hot,t;
out vec4 color;
void main(){
 if(kind==16){color=vec4(.76,.67,.55,.72);return;}
 if(kind==12){color=vec4(.45,.78,1.,.34);return;}
 if(kind==13){color=vec4(.35,.91,1.,.65);return;}
 if(kind==14){float d=length(uv-.5)*2.;color=vec4(1.,.48,.08,.72*pow(max(0.,1.-d),3.));return;}
 if(kind==11){color=texture(tex,uv);if(color.a<.02)discard;color.rgb+=hot*vec3(.09,.26,.27);return;}
 if(kind==10){color=texture(tex,vec2(uv.y,.5));if(color.a<.03)discard;color.rgb*=1.28;return;}
 vec3 c=texture(tex,uv).rgb;
 if(kind==15){color=vec4(c,1);return;}
 vec3 n=normalize(normal),l=normalize(sun-world),e=normalize(eye-world);
 float rim=pow(1.-abs(dot(n,e)),3.);
 if(kind==0){c+=.19*texture(tex,uv*2.+vec2(.024*t,0.)).rgb;color=vec4(c*1.32+vec3(.24,.09,.005)+rim*vec3(.5,.31,.05),1.);return;}
 float d=dot(n,l);
 vec3 light=vec3(.26+.88*sqrt(max(d,0.)));
 if(kind==3){
  float cloud=texture(clouds,uv+vec2(.002*t,0.)).r;
  c=mix(c,vec3(1),cloud*.88)*light+texture(night,uv).rgb*(1.-smoothstep(-.26,.08,d))*.92;
  c+=vec3(.18,.51,1.)*rim*(.44+max(0.,d));
 }else c*=light;
 color=vec4(c+hot*rim*vec3(.25,.85,1.),1.);
})";
GLuint prog, indexBuffer, images[64];
GLint uniform(const char* n) { return glGetUniformLocation(prog, n); }
void vec(const char* n, V v) { glUniform3f(uniform(n), v.x, v.y, v.z); }
void quat(const char* n, Q q) { glUniform4f(uniform(n), q.x, q.y, q.z, q.w); }
void load(int i, const char* s) {
  glBindTexture(GL_TEXTURE_2D, images[i]);
  jstring str = env->NewStringUTF(s);
  env->CallVoidMethod(activity, texture, str);
  env->DeleteLocalRef(str);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);
}
bool graphics() {
  prog = glCreateProgram();
  char log[2048];
  GLint ok;
  for (int k = 0; k < 2; k++) {
    GLuint s = glCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
    glShaderSource(s, 1, k ? &fs : &vs, nullptr);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      glGetShaderInfoLog(s, sizeof log, 0, log);
      LOG("%s", log);
      return false;
    }
    glAttachShader(prog, s);
    glDeleteShader(s);
  }
  glLinkProgram(prog);
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    glGetProgramInfoLog(prog, sizeof log, 0, log);
    LOG("%s", log);
    return false;
  }
  glUseProgram(prog);
  static unsigned short indices[96 * 48 * 6];
  int k = 0;
  for (int j = 0; j < 48; j++)
    for (int i = 0; i < 96; i++) {
      int a = j * 97 + i;
      indices[k++] = a;
      indices[k++] = a + 97;
      indices[k++] = a + 1;
      indices[k++] = a + 1;
      indices[k++] = a + 97;
      indices[k++] = a + 98;
    }
  glGenBuffers(1, &indexBuffer);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBuffer);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices, GL_STATIC_DRAW);
  glGenTextures(64, images);
  for (int i = 0; i < 10; i++) {
    char s[400];
    snprintf(s, sizeof s, "%s.jpg", b[i].file);
    load(i, s);
    snprintf(s, sizeof s, "@%s", b[i].title);
    load(16 + i, s);
    snprintf(s, sizeof s, "@%s|%s", b[i].title, b[i].data);
    load(26 + i, s);
    snprintf(s, sizeof s, "@%s", buttons[i]);
    load(36 + i, s);
  }
  load(10, "ring.png");
  load(11, "earth_clouds.jpg");
  load(12, "earth_nightmap.jpg");
  load(15, "stars_milky_way.jpg");
  load(46,
       "@ANTIGRAVITY   /   Захватите планету курком|X   Ближе     •     Y   Меню     •     B   "
       "Назад");
  for (int i = 0; i < 5; i++) {
    char s[200];
    snprintf(s, sizeof s, "@%.3g сут/с", rates[i]);
    load(47 + i, i ? s : "@Реальное время");
  }
  load(52, "@Пауза");
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, images[11]);
  glUniform1i(uniform("clouds"), 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, images[12]);
  glUniform1i(uniform("night"), 2);
  glActiveTexture(GL_TEXTURE0);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  return !env->ExceptionCheck() && glGetError() == GL_NO_ERROR;
}
V all(float s) { return {s, s, s}; }
void draw(int kind, int tex, V p, V scale, Q q = id, bool hot = false) {
  glUniform1i(uniform("kind"), kind);
  glUniform1f(uniform("hot"), hot);
  vec("pos", p);
  vec("scale", scale);
  quat("rot", q);
  glBindTexture(GL_TEXTURE_2D, images[tex]);
  if (kind == 11 || kind == 14)
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  else if (kind == 12)
    glDrawArrays(GL_LINE_LOOP, 0, 192);
  else if (kind == 16)
    glDrawArrays(GL_POINTS, 0, 880);
  else if (kind == 13)
    glDrawArrays(GL_LINES, 0, 2);
  else
    glDrawElements(GL_TRIANGLES, 96 * 48 * 6, GL_UNSIGNED_SHORT, 0);
}
void render(XrView& v) {
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  vec("eye", v.pose.position);
  vec("sun", b[0].p);
  quat("view", inv(v.pose.orientation));
  auto f = v.fov;
  float l = tanf(f.angleLeft), r = tanf(f.angleRight), u = tanf(f.angleUp), d = tanf(f.angleDown);
  glUniform4f(uniform("proj"), 2 / (r - l), 2 / (u - d), (r + l) / (r - l), (u + d) / (u - d));
  glUniform1f(uniform("t"), float(fmod(days, 500.0)));
  if (!mr) draw(15, 15, eye, all(48));
  Q sat = id;
  for (int i = 0; i < 10; i++) {
    Body& a = b[i];
    Q q = a.rot * axis(front, a.tilt * pi / 180) * axis(up, fmod(days * tau / a.day, tau));
    if (i == 6) sat = q;
    draw(i, i, a.p, all(radius(i)), q, a.hot);
  }
  glDepthMask(GL_FALSE);
  draw(16, 0, center, all(zoom), axis(up, fmod(days * tau / 1650., tau)));
  draw(10, 10, b[6].p, all(radius(6)), sat);
  draw(14, 0, b[0].p, all(radius(0) * 5), facing);
  if (paths)
    for (int i = 1; i < 10; i++) {
      glUniform1f(uniform("ecc"), b[i].ecc);
      draw(12, 0, i == 9 ? b[3].p : center, all(b[i].orbit * zoom * (i == 9 ? b[3].size : 1)));
    }
  glDepthMask(GL_TRUE);
  for (int i = 0; i < 10; i++)
    if ((labels && i != 9) || selected == i || b[i].hot) {
      float w = clamp(len(eye - b[i].p) * .144, .095, .42);
      bool card = selected == i;
      if (card) w *= 2.15;
      draw((int)11, (card ? 26 : 16) + i, b[i].p + up * (radius(i) + w * (card ? .24 : .16)),
           {w, w * (card ? .333f : .167f), 1}, facing);
    }
  if (clockTime < 12 && selected < 0 && !menu)
    draw(11, 46, center + up * .62, {.66, .22, 1}, facing);
  if (menu) {
    glDisable(GL_DEPTH_TEST);
    for (int i = 0; i < 10; i++)
      draw(11, 36 + i, buttonPos(i), {.254, .06, 1}, menuQ,
           (hands[0].active && hitButton(hands[0]) == i) ||
               (hands[1].active && hitButton(hands[1]) == i));
    draw(11, paused ? 52 : 47 + speed, menuPos + up * .224, {.23, .055, 1}, menuQ);
    glEnable(GL_DEPTH_TEST);
  }
  for (auto& h : hands)
    if (h.active) {
      draw(13, 0, h.p, h.d * (h.held < 0 ? 2.8f : .08f));
      draw(8, 8, h.p, all(.012), id, true);
    }
}
EGLDisplay display;
EGLContext context;
EGLSurface surface;
struct Target {
  XrSwapchain chain;
  XrSwapchainImageOpenGLESKHR images[16];
  GLuint fb, depth;
  int w, h;
} targets[2];
bool setup() {
  JavaVM* vm;
  env->GetJavaVM(&vm);
  PFN_xrInitializeLoaderKHR init = nullptr;
  CHECK(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction*)&init));
  XrLoaderInitInfoAndroidKHR android{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
  android.applicationVM = vm;
  android.applicationContext = activity;
  CHECK(init((XrLoaderInitInfoBaseHeaderKHR*)&android));
  XrExtensionProperties ex[256]{};
  uint32_t count = 0;
  for (auto& e : ex) e.type = XR_TYPE_EXTENSION_PROPERTIES;
  CHECK(xrEnumerateInstanceExtensionProperties(nullptr, 256, &count, ex));
  auto has = [&](const char* s) {
    for (unsigned i = 0; i < count; i++)
      if (!strcmp(ex[i].extensionName, s)) return true;
    return false;
  };
  const char* names[5] = {"XR_KHR_android_create_instance", "XR_KHR_opengl_es_enable"};
  int n = 2;
  bool pt = has("XR_FB_passthrough"), ht = has("XR_EXT_hand_tracking");
  if (pt) names[n++] = "XR_FB_passthrough";
  if (ht) names[n++] = "XR_EXT_hand_tracking";
  XrInstanceCreateInfoAndroidKHR ac{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
  ac.applicationVM = vm;
  ac.applicationActivity = activity;
  XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
  ci.next = &ac;
  ci.enabledExtensionCount = n;
  ci.enabledExtensionNames = names;
  strcpy(ci.applicationInfo.applicationName, "Antigravity");
  ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
  ci.applicationInfo.applicationVersion = 1;
  CHECK(xrCreateInstance(&ci, &instance));
  XrSystemGetInfo gi{XR_TYPE_SYSTEM_GET_INFO};
  gi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  XrSystemId sys;
  CHECK(xrGetSystem(instance, &gi, &sys));
  FN(xrGetOpenGLESGraphicsRequirementsKHR);
  CHECK(GET(xrGetOpenGLESGraphicsRequirementsKHR));
  XrGraphicsRequirementsOpenGLESKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
  CHECK(xrGetOpenGLESGraphicsRequirementsKHRFn(instance, sys, &req));
  display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(display, nullptr, nullptr)) return false;
  EGLConfig cfg;
  EGLint num;
  const EGLint attr[] = {EGL_RENDERABLE_TYPE,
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
  if (!eglChooseConfig(display, attr, &cfg, 1, &num) || !num) return false;
  const EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE},
               sa[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  context = eglCreateContext(display, cfg, EGL_NO_CONTEXT, ca);
  surface = eglCreatePbufferSurface(display, cfg, sa);
  if (!eglMakeCurrent(display, surface, surface, context)) return false;
  XrGraphicsBindingOpenGLESAndroidKHR bind{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
  bind.display = display;
  bind.config = cfg;
  bind.context = context;
  XrSessionCreateInfo si{XR_TYPE_SESSION_CREATE_INFO};
  si.systemId = sys;
  si.next = &bind;
  CHECK(xrCreateSession(instance, &si, &session));
  XrReferenceSpaceCreateInfo ri{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  ri.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
  ri.poseInReferenceSpace.orientation = id;
  CHECK(xrCreateReferenceSpace(session, &ri, &space));
  if (!setupInput(ht)) return false;
  if (pt) {
    CHECK(GET(xrCreatePassthroughFB));
    CHECK(GET(xrCreatePassthroughLayerFB));
    CHECK(GET(xrDestroyPassthroughLayerFB));
    CHECK(GET(xrDestroyPassthroughFB));
    XrPassthroughCreateInfoFB info{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
    info.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
    if (XR_SUCCEEDED(xrCreatePassthroughFBFn(session, &info, &pass))) {
      XrPassthroughLayerCreateInfoFB li{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
      li.passthrough = pass;
      li.flags = info.flags;
      li.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
      xrCreatePassthroughLayerFBFn(session, &li, &layer);
    }
  }
  int settings = env->CallIntMethod(activity, prefs, -1);
  mr = layer && (settings & 1);
  labels = settings & 2;
  paths = settings & 4;
  music = settings & 8;
  XrViewConfigurationView views[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW},
                                      {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
  CHECK(xrEnumerateViewConfigurationViews(instance, sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                          2, &count, views));
  int64_t formats[128];
  CHECK(xrEnumerateSwapchainFormats(session, 128, &count, formats));
  int format = GL_SRGB8_ALPHA8;
  for (unsigned i = 0; i < count; i++)
    if (formats[i] == GL_RGBA8) format = GL_RGBA8;
  for (int i = 0; i < 2; i++) {
    Target& t = targets[i];
    XrSwapchainCreateInfo sw{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    sw.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    sw.format = format;
    sw.sampleCount = sw.faceCount = sw.arraySize = sw.mipCount = 1;
    sw.width = t.w = views[i].recommendedImageRectWidth;
    sw.height = t.h = views[i].recommendedImageRectHeight;
    CHECK(xrCreateSwapchain(session, &sw, &t.chain));
    for (auto& im : t.images) im.type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR;
    CHECK(xrEnumerateSwapchainImages(t.chain, 16, &count, (XrSwapchainImageBaseHeader*)t.images));
    glGenFramebuffers(1, &t.fb);
    glGenRenderbuffers(1, &t.depth);
    glBindRenderbuffer(GL_RENDERBUFFER, t.depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, t.w, t.h);
  }
  return graphics();
}
bool frame(bool focused) {
  XrFrameState state{XR_TYPE_FRAME_STATE};
  XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
  CHECK(xrWaitFrame(session, &wait, &state));
  XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
  CHECK(xrBeginFrame(session, &begin));
  XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
  end.displayTime = state.predictedDisplayTime;
  end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  XrCompositionLayerProjection proj{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  XrCompositionLayerPassthroughFB bg{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
  XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                            {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
  const XrCompositionLayerBaseHeader* layers[2];
  end.layers = layers;
  if (state.shouldRender) {
    XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
    li.space = space;
    li.displayTime = end.displayTime;
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    XrViewState vs{XR_TYPE_VIEW_STATE};
    uint32_t count;
    CHECK(xrLocateViews(session, &li, &vs, 2, &count, views));
    if ((vs.viewStateFlags & 3) == 3 && count == 2) {
      eye = (views[0].pose.position + views[1].pose.position) * .5;
      static XrTime last = 0;
      update(end.displayTime, clamp((end.displayTime - last) * 1e-9, .001, .05),
             views[0].pose.orientation, focused);
      last = end.displayTime;
      for (int i = 0; i < 2; i++) {
        Target& t = targets[i];
        uint32_t index;
        XrSwapchainImageAcquireInfo ac{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        CHECK(xrAcquireSwapchainImage(t.chain, &ac, &index));
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        CHECK(xrWaitSwapchainImage(t.chain, &wi));
        glBindFramebuffer(GL_FRAMEBUFFER, t.fb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               t.images[index].image, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
        glViewport(0, 0, t.w, t.h);
        render(views[i]);
        GLenum depth = GL_DEPTH_ATTACHMENT;
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &depth);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glFlush();
        XrSwapchainImageReleaseInfo re{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        CHECK(xrReleaseSwapchainImage(t.chain, &re));
        pv[i].pose = views[i].pose;
        pv[i].fov = views[i].fov;
        pv[i].subImage.swapchain = t.chain;
        pv[i].subImage.imageRect.extent = {t.w, t.h};
      }
      if (mr) {
        bg.layerHandle = layer;
        layers[end.layerCount++] = (XrCompositionLayerBaseHeader*)&bg;
        proj.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
      }
      proj.space = space;
      proj.viewCount = 2;
      proj.views = pv;
      layers[end.layerCount++] = (XrCompositionLayerBaseHeader*)&proj;
    }
  }
  CHECK(xrEndFrame(session, &end));
  return true;
}
int quit;
extern "C" JNIEXPORT void JNICALL Java_com_timmir_antigravity_Main_stopXR(JNIEnv*, jobject) {
  __atomic_store_n(&quit, 1, __ATOMIC_RELEASE);
}
extern "C" JNIEXPORT void JNICALL Java_com_timmir_antigravity_Main_runXR(JNIEnv* e, jobject a) {
  env = e;
  activity = a;
  jclass cls = e->GetObjectClass(a);
  texture = e->GetMethodID(cls, "texture", "(Ljava/lang/String;)V");
  sound = e->GetMethodID(cls, "sound", "(F)V");
  prefs = e->GetMethodID(cls, "prefs", "(I)I");
  __atomic_store_n(&quit, 0, __ATOMIC_RELEASE);
  bool running = false, focus = false, ok = setup();
  if (!ok) LOG("Setup failed: EGL %x GL %x", eglGetError(), glGetError());
  while (ok && !__atomic_load_n(&quit, __ATOMIC_ACQUIRE)) {
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(instance, &event) == XR_SUCCESS) {
      if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) ok = false;
      if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) ready = false;
      if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
        auto s = ((XrEventDataSessionStateChanged*)&event)->state;
        focus = s == XR_SESSION_STATE_FOCUSED;
        if (s == XR_SESSION_STATE_READY) {
          XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
          begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
          running = XR_SUCCEEDED(xrBeginSession(session, &begin));
          ok = running;
        }
        if (s == XR_SESSION_STATE_STOPPING) {
          xrEndSession(session);
          running = false;
        }
        if (s == XR_SESSION_STATE_EXITING || s == XR_SESSION_STATE_LOSS_PENDING) ok = false;
      }
      event.type = XR_TYPE_EVENT_DATA_BUFFER;
      event.next = nullptr;
    }
    if (running && ok)
      ok = frame(focus);
    else
      usleep(10000);
  }
  if (layer) xrDestroyPassthroughLayerFBFn(layer);
  if (pass) xrDestroyPassthroughFBFn(pass);
  for (auto& h : hands) {
    if (h.tracker && xrDestroyHandTrackerEXTFn) xrDestroyHandTrackerEXTFn(h.tracker);
    h = Hand{};
  }
  if (session) xrDestroySession(session);
  if (instance) xrDestroyInstance(instance);
  if (display) {
    eglMakeCurrent(display, 0, 0, 0);
    eglDestroySurface(display, surface);
    eglDestroyContext(display, context);
    eglTerminate(display);
  }
  session = nullptr;
  instance = nullptr;
  pass = nullptr;
  layer = nullptr;
  ready = false;
}
#endif
