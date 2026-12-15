#define TEST
#include "solar.cpp"
#include <assert.h>
int main() {
  for (int i = 1; i <= 9; i++) {
    Body& a = b[i];
    for (int j = 0; j <= 1000; j++) {
      double t = a.year * (j / 1000.);
      V p = orbit(a, t);
      assert(len(p - orbit(a, t + a.year)) < .0001);
      assert(len(p) >= a.orbit * (1 - a.ecc) - .0001);
      assert(len(p) <= a.orbit * (1 + a.ecc) + .0001);
    }
  }
  Q q = axis(up, pi * .5);
  assert(len(q * right - front) < .0001);
  assert(len(inv(q) * (q * right) - right) < .0001);
  Scene s{front, id, 1};
  Navigation nav;
  Grip a{right * -.2f, id, true}, c{right * .2f, id, false};
  auto settle = [&]() {
    for (int i = 0; i < 80; i++) nav.step(s, a, c, 1.f / 72);
  };
  settle();
  assert(!nav.active && len(s.center - front) == 0);
  c.down = true;
  assert(nav.step(s, a, c, .01f));
  assert(len(s.center - front) == 0 && s.scale == 1);
  a.p = a.p - front * .2f;
  c.p = c.p - front * .2f;
  settle();
  assert(len(s.center - front * .67f) < .0001 && s.scale == 1);
  c.p = c.p + right * .01f;
  settle();
  assert(s.scale == 1);
  a.p = front * .4f;
  c.p = front * -.4f;
  settle();
  assert(len(s.turn * right + front) < .0001);
  assert(fabs(s.scale - 2 / 1.04) < .0001);
  Scene old = s;
  a.down = false;
  c.p = up;
  settle();
  assert(len(s.center - old.center) == 0 && s.scale == old.scale);
  a = {right * -.2f, id, true};
  c = {right * .2f, id, true};
  settle();
  assert(len(s.center - old.center) == 0 && s.scale == old.scale);
  a.q = c.q = axis(right, pi * .5f);
  settle();
  assert(len(s.turn * up + front) < .0001);
  a.p = c.p;
  settle();
  assert(!nav.active);
  a.p = right * -.056f;
  c.p = right * .056f;
  settle();
  a.p = right * -.58f;
  c.p = right * .58f;
  settle();
  assert(fabsf(s.scale - 3.5f) < .0001);
  assert(fabsf(len(s.world(up) - s.center) - s.scale) < .0001);
  assert(fabsf(rayHit({}, front, front, .2f) - .8f) < .0001);
  assert(rayHit({}, front, right, .2f) > 100);
  assert(rayHit({}, front, front * -1, .2f) > 100);
  Hunt h;
  h.index = 0;
  h.pick(1);
  h.tick(2);
  assert(h.index == 0 && !h.correct);
  int found = 0;
  for (int i = 0; i < 8; i++) {
    found |= 1 << tasks[i].answer;
    h.pick(tasks[i].answer);
    assert(!h.tick(.5f) && h.correct);
    assert(h.tick(1.5f) && h.index == i + 1);
  }
  assert(found == 510);
  h.pick(0);
  assert(!h.tick(1));
  static Star stars[perGalaxy];
  for (int i = 0; i < 4; i++) {
    makeStars(stars, i);
    for (auto& st : stars) assert(len(st.p) < 1.01f && st.size > 0 && len(st.rgb) > 0);
  }
  puts(
      "OK: 9 orbits, grips, translation, dead zone, yaw, tilt, zoom, loss and reacquisition, ray "
      "picking, 8 tasks and 50000 stars");
}
