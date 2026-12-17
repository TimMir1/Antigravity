void journey() {
  const float x = clampf(stageTime / 8, 0, 1), u = x * x * (3 - 2 * x);
  auto at = [](V d) { return stageOrigin + stageTurn * d; };
  V target = at({0, 0, -5.f + 3.45f * u});
  setVec3("sun", at({-8, 5, 4}));
  Q frame = stageTurn * axisAngle(kUp, stageTime * .052f);
  if (tour == 0 || tour == 1) {
    V earth = tour == 0 ? target : at({0, -4, -4});
    float radius = tour == 0 ? 1 : 4.7f;
    drawItem(3, 3, earth, vecAll(radius), frame);
    if (tour == 1) {
      V station = at({0, .08f, -4.f + 3.12f * u});
      Q r = stageTurn * axisAngle(kFront, .22f) * axisAngle(kUp, .16f * sinf(stageTime * .4f));
      auto module = [&](V d, V size, V c) { drawItem(220, 0, station + r * d, size, r, 0, 1, c); };
      V metal{.74f, .79f, .84f};
      module({}, {.42f, .012f, .012f}, metal);
      module({}, {.035f, .055f, .14f}, metal);
      for (int j = -1; j <= 1; j += 2) {
        module({0, j * .06f, 0}, {.028f, .052f, .03f}, metal);
        for (int a = 1; a <= 4; a++) {
          float px = j * (.09f + .078f * a);
          module({px, 0, 0}, {.004f, .18f, .005f}, metal);
          for (int side = -1; side <= 1; side += 2)
            module({px, side * .098f, 0}, {.035f, .084f, .006f}, {.16f, .31f, .58f});
        }
      }
    }
    glDepthMask(GL_FALSE);
    drawItem(240, 0, earth, vecAll(radius * 1.012f), frame);
    drawItem(230, 0, earth, vecAll(radius * 1.04f), frame, 0, -1, {.25f, .53f, 1});
    glDepthMask(GL_TRUE);
  } else if (tour == 2 || tour == 3) {
    // A local, curved landscape under the tracked camera, with procedural crater geometry.
    drawItem(304, tour == 2 ? 11 : 4, at({0, -1.45f - (1 - u) * 2, 0}), vecAll(1), stageTurn);
    V earth = at({1.f, 1.3f, -9.f});
    drawItem(3, 3, earth, vecAll(tour == 2 ? .74f : .23f), frame);
  } else if (tour == 4) {
    drawItem(160, 0, at({0, 0, -3.f + 6 * u}), vecAll(2.5f), stageTurn);
    for (int i = 0; i < 60; i++) {
      float a = 2.4f * i, r = .45f + 1.6f * fabsf(sinf(12.4f * i)), s = .025f + .07f * fabsf(sinf(i * 7.26f));
      drawItem(11, 11, at({r * cosf(a), r * sinf(a), -8.f + .13f * i + 7 * u}), {s, .74f * s, s * 1.27f},
               axisAngle(kUp, stageTime * .3f + i));
    }
  } else if (tour == 5) {
    drawItem(6, 6, target, vecAll(1), frame);
  } else if (tour == 6) {
    V sat = at({-1.46f, 1.3f * (2 * u - 1), -2.7f + 2.55f * u});
    drawItem(7, 7, sat, vecAll(1), frame);
    glDepthMask(GL_FALSE);
    drawItem(100, 13, sat, vecAll(1), frame, 0, 1.15, {1, 0, 0});
    drawItem(301, 13, sat, vecAll(1), frame, 0, stageTime);
    glDepthMask(GL_TRUE);
  } else {
    drawItem(280, 0, target, vecAll(2.4f), stageTurn, 0, 0, {1, 1, 1}, {.2f, .91f, .35f});
  }
  glDisable(GL_DEPTH_TEST);
  drawItem(110, 100 + tour, gEye + gFacing * V{0, -.34f, -1.12f}, {.73f, .24f, 1}, gFacing);
  drawItem(110, 108, gEye + gFacing * V{0, -.51f, -1.12f}, {.59f, .064f, 1}, gFacing);
  glEnable(GL_DEPTH_TEST);
}
