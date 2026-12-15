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
  float r = b[3].radius, s = 1;
  for (int i = 0; i < 8; i++) s = resized(r, s, 2);
  assert(fabs(r * s - 2.5) < .001);
  V p = outside(front * .1, {}, r * s, front);
  assert(len(p) > r * s + .21);
  assert(len(outside({}, {}, r * s, front)) > r * s);
  puts("9 orbit periods, radius bounds, rotation and Earth scaling OK");
}
