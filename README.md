# Antigravity 0.2.0 · Космос на Quest 2

[Скачать Antigravity.apk](https://raw.githubusercontent.com/TimMir1/Antigravity/main/Builds/Antigravity.apk) · [Установка и управление](INSTALL_RU.md) · [Контрольная сумма](Builds/SHA256SUMS)

Модель Солнечной системы, галерея четырёх галактик и игра «Найди планету». Приложение работает автономно в комнате через Passthrough или на фоне звёздного неба. Если комната недоступна, приложение показывает космос.

Зажмите оба боковых захвата Touch средними пальцами. Потяните руки к себе, чтобы приблизить сцену. Разведите руки, чтобы увеличить масштаб. Поверните воображаемый руль или наклоните обе кисти для обзора с другой стороны. Передний курок открывает карточку без автоматического приближения. X переключает сцены, Y открывает меню, B возвращает модель в центр.

## Что моделируется

Орбиты рассчитываются по уравнению Кеплера с приближёнными периодами и эксцентриситетами. Суточное вращение и орбиты используют общую шкалу времени. Начальные фазы условны. Размеры тел и расстояния сжаты по отдельности. Орбиты лежат в одной плоскости. Это учебная модель без расчёта взаимного притяжения и столкновений. Луна следует за Землёй. Свет и атмосфера стилизованы. Вблизи видна поверхность с картой 2K без рельефа.

Галактики представлены объёмными моделями из 50 000 светящихся точек. Их расположение, цвет, относительные размеры и вращение условны. Справочные материалы NASA о [Треугольнике](https://science.nasa.gov/mission/hubble/science/explore-the-night-sky/hubble-messier-catalog/messier-33/), [Местной группе](https://science.nasa.gov/asset/hubble/the-fate-of-the-milky-way-andromeda-and-triangulum-galaxies-annotated/), [Андромеде](https://science.nasa.gov/mission/hubble/science/explore-the-night-sky/hubble-messier-catalog/messier-31/) и [Деве A](https://science.nasa.gov/mission/hubble/science/explore-the-night-sky/hubble-messier-catalog/messier-87/).

## Проверки

Для 0.2.0 проверены сборка ARM64, подпись, компиляция и линковка GLSL. Тесты модели проверяют орбиты, жесты, потерю и восстановление захвата, выбор лучом, игру и генерацию звёзд. Проверка на физическом Quest 2, включая плавность сцены и ощущения от жестов, пока не проводилась.

## Сборка

Нативный OpenXR 1.1.49, OpenGL ES 3, Android SDK 35, Build Tools 35.0.1, NDK r27c, JDK 17 или 21, Bash, curl, unzip и zip. Задайте JAVA_HOME, ANDROID_HOME, ANDROID_NDK_HOME, KEYSTORE (абсолютный путь к собственному ключу) и KS_PASS (пароль хранилища и ключа). Ключ не входит в репозиторий.

```sh
cd quest
bash build.sh
# результат в build/Antigravity.apk
c++ -std=c++17 test.cpp -o build/test && build/test
```

[Карты Solar System Scope](https://www.solarsystemscope.com/textures/) распространяются по [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). [Авторы и лицензии](quest/assets/CREDITS.txt).
