# Исходные замеры перед 0.2.0

Срез рабочего дерева на базе `5aafeea` от 9 декабря 2026 года. Измерения сделаны в Release на macOS 27.2.1 arm64, AppleClang 21, SDL3 3.4.20. Значения служат для сопоставления одной и той же операции на одной машине.

## Карта и история

| Сценарий | Открытие документа и карты, медиана | Мазок, медиана | Undo, медиана | Пик RSS процесса |
| --- | ---: | ---: | ---: | ---: |
| Учебный двор 30×17 | 0,71 мс | | | |
| Плотная карта 32×32, девять мазков | 3,15 мс | 1,25 мс | < 0,001 мс | 18,8 МиБ |
| Плотная карта 256×256, без мазков | 182,75 мс | | | 223,8 МиБ |
| Плотная карта 256×256, девять мазков | 180,47 мс | 82,31 мс | < 0,001 мс | 595,0 МиБ |

Тест открывает авторскую сцену `yard` и синтетическую карту по девять раз. Синтетический слой хранит один объект на клетку. Каждый мазок удаляет восемь тайлов одной строки. После серии Undo тест сверяет документ с исходным состоянием. Открытие включает чтение JSON, загрузку карты и освобождение созданных объектов. Мазок и Undo измеряют операции модели. Полный цикл перерисовки Qt измеряется отдельно в Studio. Пик RSS измерен отдельно для каждого процесса. Разница между двумя прогонами 256×256 включает историю и выделения памяти при редактировании.

```sh
cmake --preset release -DBUILD_TESTING=ON
cmake --build --preset release --target cne_engine_baseline
scratch=$(mktemp -d)
bench=Output/Build/Release/Bin/cne_engine_baseline
yard=Templates/Tutorials/CratesAndBarricades
"$bench" "$yard" yard "$scratch/32.scene" 32 9
"$bench" "$yard" yard "$scratch/256-open.scene" 256 0
"$bench" "$yard" yard "$scratch/256-edit.scene" 256 9
```

Для пика RSS на macOS можно запускать каждую команду через `/usr/bin/time -l`. В песочнице этого прогона пик получен через `resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss` в отдельном процессе Python на каждый запуск. На macOS значение выражено в байтах.

### После перехода истории на обратимые правки

| Сценарий | Открытие документа и карты, медиана | Мазок, медиана | Undo, медиана | Пик RSS процесса |
| --- | ---: | ---: | ---: | ---: |
| Плотная карта 32×32, девять мазков | 3,73 мс | 1,58 мс | 0,012 мс | 14,0 МиБ |
| Плотная карта 256×256, без мазков | 184,32 мс | | | 258,6 МиБ |
| Плотная карта 256×256, девять мазков | 184,11 мс | 92,64 мс | 0,259 мс | 257,2 МиБ |

На той же машине история девяти мазков на карте 256×256 снизила пик памяти на 337,8 МиБ. Медиана мазка выросла на 10,33 мс. Прямое применение обратимой правки массива удержало медиану Undo около четверти миллисекунды. Построение правки всё ещё обходит документ, а отрисовка Qt в этот замер не входит. [История Document](../Src/Core/Project.cpp)

## Старт и доставка кадров

| Сценарий | От запуска процесса до завершения одного кадра, медиана девяти запусков |
| --- | ---: |
| VisualNovelTest, новая игра и следующая реплика | 235,78 мс |
| CratesAndBarricades, вход во двор | 182,50 мс |
| Interaction-Demo, сцена с рацией и дверями | 38,36 мс |

Граница измерения включает запуск процесса, загрузку проекта и ресурсов, подготовку сцены, кадр и выход. Для новеллы в интервал также входят запуск сюжета и одна активация. Встроенный Player при 960×540 за пять секунд передал 130 BMP с полезной нагрузкой 202 183 020 байт. Медианы передачи одного кадра составили 1,76 мс на считывание из SDL, 0,42 мс на кодирование BMP и 0,025 мс на запись в `/dev/null`. Здесь измерен источник кадров. Отдельный `cne_qt_frame_profiler` проходит путь до декодирования и отрисовки кадра в окне Studio.

```sh
cmake --build --preset release --target cnovels_player
player=Output/Build/Release/Bin/cnovels_player
font=Assets/Fonts/Montserrat-Regular.ttf
export SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software SDL_AUDIODRIVER=dummy
"$player" --project Templates/Tutorials/VisualNovelTest --font "$font" \
  --activate new-game --input activate:next --frames 1 --expect-scene startup
"$player" --project Templates/Tutorials/CratesAndBarricades --font "$font" \
  --frames 1 --expect-scene yard
"$player" --project Tests/Fixtures/Interaction-Demo --font "$font" \
  --scene interactions --frames 1 --expect-scene interactions

scratch=$(mktemp -d)
cp -R Templates/Tutorials/CratesAndBarricades "$scratch/project"
mkdir "$scratch/preview"
printf '{}\n' > "$scratch/preview/scenes.json"
"$player" --project "$scratch/project" --font "$font" --scene yard \
  --preview "$scratch/preview" --embedded-preview 1 --window-size 960x540 \
  --frames 340 --profile-output "$scratch/profile.json" > /dev/null
```

Для сравнения доставки брать кадры из `profile.json`, у которых `previewBytes > 0`. Сравнивать их число, суммарный размер и медианы `readbackMs`, `encodeMs`, `writeMs`. Для проверки пути через Studio выполнить `ctest --test-dir Output/Build/Release -R '^cne_qt_frame_profiler$' --output-on-failure --no-tests=error`.

После разделения игрового цикла и записи кадров медиана старта составила 238,06 мс для VisualNovelTest, 179,80 мс для CratesAndBarricades и 40,97 мс для Interaction-Demo. Повторный запуск предпросмотра передал в `/dev/null` 136 кадров и 211 514 544 байта. Медианы считывания, кодирования и записи составили 1,41 мс, 0,432 мс и 0,017 мс. Это замер быстрым читателем. Отдельная проверка наполняет канал, проверяет ввод и паузу в Player и закрывает читатель до остановки процесса. [Стресс-тест транспорта](../Tests/PreviewTransport.py)
