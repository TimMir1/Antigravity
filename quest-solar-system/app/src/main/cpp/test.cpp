#include <initializer_list>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
struct XrVector3f {
  float x, y, z;
};
struct XrQuaternionf {
  float x, y, z, w;
};
#include "cosmos_data.h"
#include "motion.h"
#include "gravity.h"
#define HOST_TEST
V gEye{}, gForward = kFront, flightGoal{};
Q gFacing = kId;
bool gPaused = false, gPassthroughOn = true, gDockVisible = true, gSoundOn = true;
int gViewMode = 0, gInspectedIdx = -1, gSelected = 3;
float gClock = 0, flightRemaining = 0;
Scene gScene;
GravityLab lab;
void layout(bool) {}
void releaseAllGrabs() {}
void placeDockInFront() {}
void resetScene() { gScene = {}; }
void updateAllPositions() {}
V itemPos(int i) { return gBodies[i].p; }
float itemRadius(int i) { return gBodies[i].radius; }
#include "universe.h"
int main() {
  gScene.center = {0, 1, -1};
  tool(0);
  assert(flight && !gPassthroughOn);
  gScene.center = {};
  stopTravel();
  assert(!flight && gPassthroughOn && gScene.center.y == 1);
  tool(2);
  assert(tour == 0 && !flight);
  for (int j = 0; j < stops; j++) {
    assert(tour == j);
    stepTour(1);
  }
  assert(tour == 0);
  stopTravel();
  assert(tour == -1 && gPassthroughOn);
  tool(4);
  assert(gPaused && lab.count == 1 && gViewMode == 3);
  tool(6);
  assert(lab.count == 2 && gSelected == 1);
  tool(5);
  assert(lab.mass[1] == .4f);
  tool(10);
  assert(quiz && gViewMode == 0);
  int mask = 0;
  for (int i = 0; i < 8; i++) {
    mask |= 1 << challenge;
    quizPick(challenge);
  }
  assert(mask == 990);

  for (int i = 1; i < kBodyCount; i++) {
    auto& b = gBodies[i];
    for (int j = 0; j < 1000; j++) {
      double d = j * b.yearDays / 1000.;
      V v = calcNaturalOrbit(b, d);
      assert(len(v - calcNaturalOrbit(b, d + b.yearDays)) < .0002);
    }
  }
  assert(cosf(gBodies[2].tiltDeg * kPi / 180) / gBodies[2].dayDays < 0);
  assert(cosf(gBodies[8].tiltDeg * kPi / 180) / gBodies[8].dayDays < 0);
  for (float s : {.22f, 1.f, 4.2f}) {
    float base = gBodies[3].radius * s;
    float r = safeZoom(500, base) * base;
    assert(fabs(r - 2.5) < .00001);
    assert(len(exterior({}, r, {}, kFront)) >= r + .18);
  }
  GravityLab lab;
  lab.start(true);
  lab.add({.4f, 0, 0}, {}, 1);
  lab.evolve(.05, -1, -1);
  assert(lab.v[1].x < 0 && lab.v[0].x > 0);
  assert(len(lab.v[0] * lab.mass[0] + lab.v[1]) < .00001);
  lab.start(true);
  lab.add({.1f, 0, 0}, {-1, 0, 0}, 200);
  lab.evolve(.006, -1, -1);
  assert(lab.v[0].x < -.7 && lab.v[1].x > -.3);
  lab.start(false);
  assert(lab.count == kBodyCount);
  V fixed = gBodies[3].offset;
  for (int i = 0; i < 7200; i++) lab.evolve(1.f / 72, 3, -1);
  assert(len(fixed - gBodies[3].offset) == 0);
  for (auto& b : gBodies) assert(std::isfinite(len(b.offset)));
  puts("PASS orbital periods, rotation, 5m globe, clearance, momentum, collision, 100s simulation");
}
