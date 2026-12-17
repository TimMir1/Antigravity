#pragma once
// Local tabletop units. Pair forces are symmetric, with softened cores.
struct GravityLab {
  V v[kBodyCount]{};
  float mass[kBodyCount]{};
  int count = 0;
  float remainder = 0;
  void add(V p, V velocity, float m) {
    if (count == kBodyCount) return;
    gBodies[count].offset = p;
    v[count] = velocity;
    mass[count] = m;
    count++;
  }
  void start(bool empty) {
    count = 0;
    remainder = 0;
    add({}, {}, 200);
    if (empty) return;
    for (int i = 1; i < kBodyCount; i++) {
      float r = .30f + .19f * (i - 1), a = i * 2.4f;
      add(V{cosf(a), 0, -sinf(a)} * r, V{-sinf(a), 0, -cosf(a)} * sqrtf(.40f / r),
          i == 6   ? 6.f
          : i == 7 ? 4.f
                   : .14f);
    }
  }
  void evolve(float dt, int h0, int h1) {
    const float h = 1.f / 180;
    remainder += fminf(.1f, dt);
    auto pinned = [&](int i) { return i == h0 || i == h1; };
    while (remainder >= h) {
      remainder -= h;
      for (int i = 0; i < count; i++)
        for (int j = 0; j < i; j++) {
          V &p = gBodies[i].offset, &q = gBodies[j].offset;
          V d = q - p;
          float r = len(d);
          float contact = gBodies[i].radius * gBodies[i].zoom + gBodies[j].radius * gBodies[j].zoom;
          float soft = r * r + .0025f;
          V kick = d * (h * .002f / (soft * sqrtf(soft)));
          if (!pinned(i)) v[i] = v[i] + kick * mass[j];
          if (!pinned(j)) v[j] = v[j] - kick * mass[i];
          if (r >= contact) continue;
          float a = pinned(i) ? 0 : 1 / mass[i], b = pinned(j) ? 0 : 1 / mass[j];
          if (a + b == 0) continue;
          V n = r > .00001f ? norm(d) : kRight;
          float impulse = 1.65f * fmaxf(0, dot(v[i] - v[j], n)) / (a + b);
          v[i] = v[i] - n * (a * impulse);
          v[j] = v[j] + n * (b * impulse);
          p = p - n * ((contact - r) * a / (a + b));
          q = q + n * ((contact - r) * b / (a + b));
        }
      for (int i = 0; i < count; i++)
        if (!pinned(i)) gBodies[i].offset = gBodies[i].offset + v[i] * h;
    }
  }
};
float safeZoom(float wanted, float base) { return clampf(wanted, .012f / base, 2.5f / base); }
V exterior(V p, float r, V eye, V forward) {
  V d = p - eye;
  return len(d) < r + .19f ? eye + (len(d) < .001f ? forward : norm(d)) * (r + .19f) : p;
}
