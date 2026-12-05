# C-Novel Engine

Движок C++20 для визуальных новелл и 2D-карт с видом сверху. Studio — нативный редактор macOS на AppKit. Игровое приложение использует SDL3, SDL3_ttf и LibXml2.

## Начало работы

Установите Xcode Command Line Tools, CMake, Ninja, SDL3 и SDL3_ttf. На macOS зависимости можно установить через Homebrew.

```sh
brew install cmake ninja sdl3 sdl3_ttf
Tools/cnovels studio
open "Output/Dist/C-Novel Engine.app"
```

В стартовом окне можно создать проект, выбрать существующий `project.cnproj` или открыть недавний проект. Studio предлагает `~/Documents/C-Novel-Projects` как папку проектов. Новый проект создаётся из шаблона с меню, комнатой для исследования и прологом.

Сцены открываются двойным щелчком по ассету. Треугольник раскрывает ветку иерархии, а название выбирает объект и открывает его свойства. Кнопка `+` добавляет объект в корень сцены. Можно использовать карту, интерфейс и несколько объектов новеллы в одной сцене.

Колесо меняет масштаб холста, средняя кнопка или пробел с перетаскиванием двигают вид, `F` помещает выбранный объект в кадр. **View → Paint Walls** включает кисть стен в проектах из шаблона. Option + щелчок стирает стену. Правки сцен поддерживают отмену, повтор и восстановление черновиков.

## Запуск и сборка игры

Стартовый исходник `src/main.cpp` вызывает `CNovels::Run`. Стартовая сцена и исходник настраиваются через **File → Project Settings…**. У кнопки можно назначить `on_click`, `on_hover`, `on_down` или `on_up` в окне «События кнопок». Игровой интерфейс поддерживает подмножество RML с координатами, встроенные команды и зарегистрированные C++-обработчики. Шаблон регистрирует `game.start` из `src/game_start.cpp`. Полная интеграция RmlUi/RCSS остаётся отдельной задачей.

Соберите игру через **File → Build Project…** или CLI, передав путь к своему проекту.

```sh
Tools/cnovels validate "$HOME/Documents/C-Novel-Projects/Example"
Tools/cnovels build "$HOME/Documents/C-Novel-Projects/Example" --platform macos
```

По умолчанию результат записывается в `Output/Dist/<платформа>` внутри проекта игры. Профили Windows и Linux запускаются на машинах целевой платформы. Проверенная конфигурация выпуска — macOS arm64 с локальной подписью.

Проверки движка можно запустить без проекта игры.

```sh
cmake --preset release
cmake --build --preset release
ctest --test-dir Output/Build/Release --output-on-failure
```

## Совместная работа и автоматизация

```sh
project="$HOME/Documents/C-Novel-Projects/Example"
Tools/cnovels inspect "$project"
Tools/cnovels agent "$project" status
Tools/cnovels agent "$project" open --scene mansion
Tools/cnovels agent "$project" select --node camera
Tools/cnovels agent "$project" document
Tools/cnovels agent "$project" snapshot
Tools/cnovels agent "$project" play --scene prologue
Tools/cnovels agent "$project" stop
```

Команды возвращают JSON. Для живых действий проект должен быть открыт в Studio. Через тот же интерфейс доступны `add`, `rename`, `enabled`, `save`, `undo` и `redo`. Состояние, кадры, черновики и логи лежат в `.cnovels/` внутри проекта.

`Src/Core` хранит модель проекта и документы. `Src/Studio` отвечает за редактор и локальный протокол. `Src/Player` исполняет составные сцены. `Templates/Starter` содержит только шаблон создания нового проекта.
