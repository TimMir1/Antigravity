// Scene transform in local tracking space. All geometry shares one pivot.
struct Scene {
  V center{};
  Q turn = id;
  float scale = 1;
  V world(V p) const { return center + turn * (p * scale); }
};
struct Grip {
  V p{};
  Q q = id;
  bool down = false;
};
Q between(V a, V b) {
  float d = clamp(dot(a, b), -1, 1);
  if (d < -.9999f) return axis(norm(cross(a, fabsf(a.y) < .9f ? up : right)), pi);
  V v = cross(a, b);
  float k = 1 / sqrtf(2 + 2 * d);
  return {v.x * k, v.y * k, v.z * k, (1 + d) * k};
}
Q blend(Q a, Q b, float t) {
  float u = dot(xyz(a), xyz(b)) + a.w * b.w < 0 ? -t : t;
  V v = xyz(a) * (1 - t) + xyz(b) * u;
  float w = a.w * (1 - t) + b.w * u, k = 1 / sqrtf(dot(v, v) + w * w);
  return {v.x * k, v.y * k, v.z * k, w * k};
}
struct Navigation {
  bool active = false;
  Scene start;
  Grip left, rightHand;
  // Re-anchor on each new squeeze, and after any interruption in tracking.
  bool step(Scene& s, Grip a, Grip b, float dt) {
    V edge = b.p - a.p;
    float span = len(edge);
    if (!a.down || !b.down || span < .09f) {
      active = false;
      return false;
    }
    if (!active) {
      start = s;
      left = a;
      rightHand = b;
      active = true;
      return true;
    }
    V old = rightHand.p - left.p, dir = norm(edge);
    Q swing = between(norm(old), dir);
    // Rotation about the axis joining the hands comes from the two wrists.
    Q wrists = blend(a.q * inv(left.q), b.q * inv(rightHand.q), .5f) * inv(swing);
    float twist = 2 * atan2f(dot(xyz(wrists), dir), wrists.w);
    Q target = axis(dir, twist) * swing * start.turn;
    float alpha = 1 - expf(-dt * 28);
    s.turn = blend(s.turn, target, alpha);
    V travel = ((a.p - left.p) + (b.p - rightHand.p)) * .5f;
    V goal = start.center + travel * 1.65f;
    s.center = s.center + (goal - s.center) * alpha;
    float ratio = span / len(old);
    // Ignore minor changes of grip width during translation.
    ratio = ratio > 1.04f ? ratio / 1.04f : (ratio < .96f ? ratio / .96f : 1.f);
    float wanted = clamp(start.scale * ratio, .22f, 3.5f);
    s.scale += (wanted - s.scale) * alpha;
    return false;
  }
};
struct Galaxy {
  const char *name, *fact, *detail;
  V local;
  float size, tilt, bank;
};
constexpr Galaxy galaxies[] = {{"Млечный Путь",
                                "Спираль с перемычкой",
                                "Здесь находится Солнечная система",
                                {-.41f, .26f, 0},
                                .333f,
                                1.02f,
                                -.24f},
                               {"Андромеда",
                                "M31   •   Спиральная галактика",
                                "Свет идёт до нас около 2,5 млн лет",
                                {.41f, .26f, -.05f},
                                .374f,
                                .54f,
                                .41f},
                               {"Треугольник",
                                "M33   •   Спиральная галактика",
                                "Примерно вдвое меньше Млечного Пути",
                                {-.41f, -.34f, -.03f},
                                .275f,
                                1.24f,
                                .27f},
                               {"Дева A",
                                "M87   •   Эллиптическая галактика",
                                "Из ядра вырывается струя частиц",
                                {.41f, -.34f, 0},
                                .266f,
                                .36f,
                                -.64f}};
const char* facts[] = {
    "Свет доходит до Земли за 8 минут",   "Ближайшая к Солнцу планета",
    "Вращается в обратную сторону",       "У нашей планеты один спутник",
    "Здесь находится вулкан Олимп",       "Самая большая планета",
    "Кольца состоят в основном изо льда", "Вращается почти лёжа на боку",
    "Самая далёкая планета от Солнца",    "Всегда обращена к Земле одной стороной"};
struct Task {
  int answer;
  const char* hint;
};
constexpr Task tasks[] = {{6, "Найди планету с яркими кольцами"},
                          {3, "Где мы живём?"},
                          {4, "Найди красную планету"},
                          {5, "Какая планета самая большая?"},
                          {1, "Какая планета ближе всех к Солнцу?"},
                          {8, "Найди самую далёкую планету"},
                          {7, "Кто вращается почти лёжа на боку?"},
                          {2, "Найди вторую планету от Солнца"}};
struct Hunt {
  int index = -1;
  float feedback = 0;
  bool correct = false;
  void pick(int i) {
    if (index < 0 || index >= 8 || i < 0 || feedback > 0) return;
    correct = i == tasks[index].answer;
    feedback = correct ? 1.45f : .8f;
  }
  bool tick(float dt) {
    if (feedback <= 0) return false;
    feedback -= dt;
    if (feedback > 0 || !correct) return false;
    ++index;
    return true;
  }
};
float rayHit(V origin, V dir, V pos, float radius) {
  V offset = pos - origin;
  float t = dot(offset, dir);
  float disc = radius * radius - dot(offset, offset) + t * t;
  if (disc < 0 || t + sqrtf(disc) < 0) return 1000;
  return fmaxf(.01f, t - sqrtf(disc));
}
