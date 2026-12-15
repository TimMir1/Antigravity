// Deterministic local star fields. Positions are generated only once, never per eye.
struct Star {
  V p, rgb;
  float size;
};
constexpr int perGalaxy = 12500;
void makeStars(Star* stars, int g) {
  unsigned int seed = 1729 + g;
  auto random = [&]() {
    seed = 1664525u * seed + 1013904223u;
    return float(seed >> 8) / 16777216.f;
  };
  auto noise = [&]() { return random() + random() + random() - 1.5f; };
  for (int i = 0; i < perGalaxy; i++) {
    float u = random(), v = random(), r = .045f + .95f * powf(u, 1.25f);
    V p, c;
    float size = 1.4f + 2.1f * random();
    bool core = i < 2700;
    if (g == 3 && i < 830) {
      float w = (.005f + .037f * u) * (.45f + .55f * v);
      p = {noise() * w, .92f * u, noise() * w};
      c = {.24f, .68f, 1.f};
    } else if (g == 3 || core) {
      float f = g == 3 ? .87f : .24f;
      V cloud = {noise(), noise(), noise()};
      p = norm(cloud) * (powf(u, g == 3 ? 1.7f : 1.2f) * f);
      p.y *= g == 3 ? .78f : .53f;
      if (g == 0) {
        p.x *= 1.35f;
        p.z *= .46f;
      }
      c = {1.f, .65f + .24f * v, .34f + .38f * v};
    } else {
      float theta = (i % (g == 0 ? 4 : 2)) * tau / (g == 0 ? 4 : 2) +
                    logf(.10f + r) * (g == 2 ? 2.95f : 4.35f);
      theta += noise() * (g == 2 ? .67f : .32f);
      if (v < .27f) theta = tau * random();
      float h = noise() * (.031f + .063f * (1 - r));
      p = {r * cosf(theta), h, r * sinf(theta)};
      c = v > .92f ? V{1, .27f, .49f} : V{.23f + .32f * v, .52f + .33f * v, 1};
      if (g == 2) c.y += .18f;
      if (g == 1 && v < .56f) c = {1, .71f, .48f};
    }
    float amp = .28f + .66f * random();
    if (random() < .018f) {
      size *= 2.55f;
      amp = 1.3f;
    }
    if (i % 6 == 0) {
      size *= 4.8f;
      amp *= .094f;
    }
    stars[i] = {p, c * amp, size};
  }
}
