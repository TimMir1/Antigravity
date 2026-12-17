void layout(bool save) {
  if (gViewMode == 2 || gViewMode == 3 || flight || tour >= 0) {
    toast(126);
    return;
  }
  // Coordinates relative to the viewer's heading, independent of OpenXR recenter.
  constexpr int n = 10 + 8 * kBodyCount;
  float data[n];
  int k = 0;
  auto packV = [&](V v) {
    data[k++] = v.x;
    data[k++] = v.y;
    data[k++] = v.z;
  };
  auto packQ = [&](Q q) {
    packV(xyz(q));
    data[k++] = q.w;
  };
  packV(inv(gFacing) * (gScene.center - gEye));
  packQ(inv(gFacing) * gScene.turn);
  data[k++] = gScene.scale;
  data[k++] = gViewMode;
  data[k++] = fmod(gSimDays, 1000000.);
  for (auto& b : gBodies) {
    packV(b.offset);
    packQ(b.userRot);
    data[k++] = b.zoom;
  }
  auto arr = gEnv->NewFloatArray(n);
  if (save) gEnv->SetFloatArrayRegion(arr, 0, n, data);
  bool ok = gEnv->CallBooleanMethod(gActivity, gLayoutMethod, arr, save);
  if (ok && !save) gEnv->GetFloatArrayRegion(arr, 0, n, data);
  gEnv->DeleteLocalRef(arr);
  if (!ok) {
    toast(123);
    return;
  }
  if (save) {
    toast(121);
    return;
  }
  releaseAllGrabs();
  gAutoReturn = false;
  gInspectedIdx = -1;
  k = 0;
  auto unpackV = [&]() {
    V v{data[k], data[k + 1], data[k + 2]};
    k += 3;
    return v;
  };
  auto unpackQ = [&]() {
    V v = unpackV();
    return Q{v.x, v.y, v.z, data[k++]};
  };
  gScene.center = gEye + gFacing * unpackV();
  gScene.turn = gFacing * unpackQ();
  gScene.scale = data[k++];
  gViewMode = int(data[k++]);
  gSimDays = data[k++];
  for (auto& b : gBodies) {
    b.offset = unpackV();
    b.userRot = unpackQ();
    b.zoom = data[k++];
    b.angVel = {};
  }
  gPaused = true;
  updateAllPositions();
  toast(122);
}
