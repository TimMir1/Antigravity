// Additional modes share the same poses, input actions and stereo rendering.
const char* toolsPage[] = {"Полёт",         "Гравитация", "Экскурсия", "Масса ÷ 2", "Новая система",
                           "Масса × 2",     "Добавить",   "Сохранить", "Загрузить", "Запястье",
                           "Найди планету", "Звук",       "К объекту", "Назад"};
const char* tourText[] = {
    "@01   Земля с орбиты|Над ночной стороной видны огни городов.|Облака движутся над поверхностью.",
    "@02   Встреча с МКС|Обратите внимание на солнечные батареи.|Станция облетает Землю примерно за 90 "
    "минут.",
    "@03   Луна|На Луне нет плотной атмосферы.|Следы ударов сохраняются миллиарды лет.",
    "@04   Вид с Марса|Над красным горизонтом видна Земля.|Здесь она увеличена для сравнения.",
    "@05   Пояс астероидов|Между Марсом и Юпитером движутся малые тела.|Здесь они показаны гораздо плотнее.",
    "@06   Юпитер|Соседние полосы облаков движутся по-разному.|Большое Красное Пятно — огромный шторм.",
    "@07   Сквозь кольца Сатурна|Кольца состоят преимущественно изо льда.|Ближние частицы обращаются быстрее "
    "дальних.",
    "@08   Чёрная дыра|Свет огибает тёмный силуэт.|Яркая дуга показывает эффект искривления света."};
constexpr int stops = sizeof(tourText) / sizeof(*tourText);
bool flight = false, wrist = false, toolsOpen = false, quiz = false, lowDetail = false;
int tour = -1, challenge = 3, notice = 0;
float stageTime = 0, noticeUntil = 0, qualityDebt = 0;
Scene beforeFlight;
Q stageTurn = kId;
V stageOrigin{};
bool restoreRoom = false, restorePause = false;
void toast(int idx) {
  notice = idx;
  noticeUntil = gClock + 2;
}
void stopTravel() {
  if (flight || tour >= 0) {
    gScene = beforeFlight;
    gPassthroughOn = restoreRoom;
    gPaused = restorePause;
  }
  flight = false;
  tour = -1;
}
void beginTravel(bool lesson) {
  stopTravel();
  releaseAllGrabs();
  quiz = false;
  beforeFlight = gScene;
  restoreRoom = gPassthroughOn;
  restorePause = gPaused;
  gPassthroughOn = false;
  gDockVisible = false;
  gInspectedIdx = -1;
  stageTurn = gFacing;
  stageOrigin = gEye;
  stageTime = 0;
  flight = !lesson;
  tour = lesson ? 0 : -1;
  gPaused = false;
}
void stepTour(int direction) {
  tour = (tour + direction + stops) % stops;
  stageTime = 0;
  stageTurn = gFacing;
  stageOrigin = gEye;
}
#ifndef HOST_TEST
#include "layout.h"
#endif
void tool(int button) {
  if (button == 13) {
    toolsOpen = false;
    return;
  }
  if (button == 0 || button == 12) {
    if (gViewMode == 3) {
      toast(126);
      return;
    }
    beginTravel(false);
    if (button == 12) {
      gPaused = true;
      V delta = itemPos(gSelected) - gEye;
      flightGoal = gScene.center - delta + gForward * fmaxf(.42f, itemRadius(gSelected) * 1.6f);
      flightRemaining = 2;
    } else
      flightRemaining = 0;
  }
  if (button == 1 || button == 4) {
    stopTravel();
    quiz = false;
    gViewMode = 3;
    gSelected = 0;
    gPaused = button == 4;
    resetScene();
    lab.start(button == 4);
    updateAllPositions();
  }
  if (button == 2) beginTravel(true);
  if (button == 3 || button == 5 || button == 6) {
    if (gViewMode != 3) {
      toast(127);
      return;
    }
    if (button == 6) {
      if (lab.count >= kBodyCount) {
        toast(128);
        return;
      }
      V p = inv(gScene.turn) * ((gEye + gForward * .64f - gScene.center) * (1 / gScene.scale));
      lab.add(p, V{.45f, 0, 0}, .2f);
      gSelected = lab.count - 1;
      updateAllPositions();
    } else
      lab.mass[gSelected] = clampf(lab.mass[gSelected] * (button == 3 ? .5f : 2.f), .01f, 3200.f);
  }
  if (button == 7 || button == 8) layout(button == 7);
  if (button == 9) {
    wrist = !wrist;
    if (!wrist) placeDockInFront();
  }
  if (button == 10) {
    stopTravel();
    quiz = !quiz;
    if (quiz) {
      gViewMode = 0;
      resetScene();
      gDockVisible = false;
      gSelected = 0;
      challenge = 3;
    }
  }
  if (button == 11) gSoundOn = !gSoundOn;
}
void quizPick(int idx) {
  if (!quiz) return;
  if (idx == challenge) {
    toast(124);
    do {
      challenge = (challenge + 3) % 9 + 1;
    } while (challenge == 5);
  } else
    toast(125);
}
