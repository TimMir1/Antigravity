#pragma once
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
V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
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
    float alpha = 1.0f - expf(-dt * 22.0f);
    s.turn = blendQ(s.turn, target, alpha);
    V travel = ((a.p - left.p) + (b.p - right.p)) * 0.5f;
    V goal = start.center + travel * 1.40f;
    s.center = s.center + (goal - s.center) * alpha;
    float ratio = span / fmaxf(0.05f, len(old));
    ratio = ratio > 1.03f ? ratio / 1.03f : (ratio < 0.97f ? ratio / 0.97f : 1.0f);
    float wanted = clampf(start.scale * ratio, 0.22f, 4.2f);
    s.scale += (wanted - s.scale) * alpha;
    return false;
  }
};

// Deep Space runtime positions/rotations so users can grab & spin Galaxies and the Black Hole!
struct DeepRuntime {
  V p{};
  V offset{};
  Q userRot = kId;
  V angVel{};
  float zoom = 1.0f;
  bool hot = false;
} gDeepState[kDeepCount];

Q orbitPlaneRot(const CosmicBody& a) {
  float inc = a.inclDeg * kPi / 180.0f;
  return axisAngle({cosf(a.phase), 0.0f, sinf(a.phase)}, inc);
}

V ellipsePoint(const CosmicBody& a, float u) {
  V flat = V{cosf(u) - a.ecc, 0.0f, -sinf(u) * sqrtf(fmaxf(0.01f, 1.0f - a.ecc * a.ecc))} * a.orbit;
  return orbitPlaneRot(a) * flat;
}

V calcNaturalOrbit(CosmicBody& a, double days) {
  if (a.orbit <= 0.0f) return {0, 0, 0};
  float m = fmodf((float)(days * kTau / a.yearDays) + a.phase, kTau);
  if (m < 0.0f) m += kTau;
  float u = m;
  for (int k = 0; k < 7; k++) u = m + a.ecc * sinf(u);
  a.curAngle = u;
  return ellipsePoint(a, u);
}
