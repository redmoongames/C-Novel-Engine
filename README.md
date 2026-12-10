<p align="center">
  <img src="Assets/Studio/AppIcon.png" width="72" height="72" alt="">
</p>

<h1 align="center">C-Novel-Studio</h1>

<p align="center">
  Движок и визуальный редактор для визуальных новелл и 2D-игр с видом сверху
</p>

<p align="center">
  <a href="https://redmoonthebest.itch.io/c-novel-studio#download"><strong>Скачать на itch.io ↓</strong></a>
  ·
  <a href="https://github.com/redmoongames/C-Novel-Engine/releases/latest">GitHub Releases</a>
  ·
  <a href="Documentation/Studio-Guide.md">Руководство Studio</a>
  ·
  <a href="Documentation/Architecture-Roadmap.md">Дорожная карта</a>
</p>

<p align="center">
  <a href="Documentation/Images/workspace.webp">
    <img src="Documentation/Images/workspace.webp" alt="Редактор C-Novel-Studio. На карте особняка выделена мебель, справа открыты её свойства.">
  </a>
</p>

## Возможности Studio

- **Визуальные новеллы.** Пишите ветвящиеся сценарии `.novel` и выбирайте подачу истории: полноэкранные спрайты, боковые портреты или переписка. Пакет Visual Novel включает готовую главу, префабы экранов и меню. [Сценарии и редактор новелл](Documentation/Studio-Guide.md#текстовые-новеллы)
- **Top Down RPG.** Рисуйте карты тайлами, расставляйте коллизии и интерактивные объекты, настраивайте задания и игровую логику. В учебной «Долине лунолиста» можно пройти квест и посмотреть, как связаны карта, действия и HUD. [Карты и свет](Documentation/Studio-Guide.md#2d-карты-и-свет)
- **Игровой интерфейс.** Собирайте меню, HUD и окна диалогов в редакторе Canvas. Проверяйте компоновку и ввод в предпросмотре. [Адаптивный интерфейс](Documentation/Studio-Guide.md#адаптивный-интерфейс-в-studio)
- **Ассеты и поведение.** Импортируйте готовые тайлы, фоны, спрайты и мебель из встроенного Asset Store. Добавляйте логику объектов через Lua. [Встроенные пакеты](Documentation/Studio-Guide.md#asset-store-в-studio)

<details>
<summary>Скриншоты редактора интерфейса и Asset Store</summary>

<p>
  <a href="Documentation/Images/ui.webp">
    <img src="Documentation/Images/ui.webp" alt="Редактор интерфейса с предпросмотром игрового инвентаря">
  </a>
</p>
<p>
  <a href="Documentation/Images/asset-store.webp">
    <img src="Documentation/Images/asset-store.webp" alt="Встроенный каталог ассетов с пакетом мебели и декора">
  </a>
</p>

</details>

## Скачать

Начните с **Visual Novel** или **Top Down RPG** на вкладке **Обучение**. Задайте название и папку, и Studio откроет редактируемую копию со всеми ресурсами примера. Встроенный шаблон всегда доступен для создания следующей копии. Другие примеры показывают пошаговый бой на Lua, перемещение ящиков и установку баррикад на карте.

Проверка проекта и экспорт используют общую диагностику. Play запускает снимок с черновиками. Установленная Studio для macOS arm64 экспортирует стандартные проекты встроенным Player и проверяет запуск игры перед публикацией пакета.

Архив для macOS рассчитан на Apple Silicon с macOS 27.2 или новее.

[Заметки к выпуску 0.2.5](Documentation/Release-0.2.5.md) · [Загрузки itch.io](https://redmoonthebest.itch.io/c-novel-studio#download)

| Платформа | Что запустить после распаковки |
| --- | --- |
| **macOS 27.2+ · Apple Silicon** | `C-Novel-Studio.app` |
| **Windows · x64 · превью** | `C-Novel-Studio.exe` |
| **Linux · x64 и ARM64 · Ubuntu 26.04 · превью** | `./C-Novel-Studio` из папки архива |

> [!WARNING]
> Сборки Windows и Linux экспериментальные. На этих платформах возможны ошибки при запуске и работе редактора.

## Начало работы

1. Откройте Studio и выберите язык. По умолчанию выбран английский. Также доступны русский, испанский, французский и немецкий.
2. Нажмите **Create Project**, чтобы создать игру из шаблона, или откройте существующий `project.cnproj`.
3. Нажмите **Play**, чтобы запустить стартовую сцену. В шаблоне уже есть 2D-комната с персонажем и стартовым меню.

[Руководство по Studio](Documentation/Studio-Guide.md#начало-работы) · [Иллюстрированный HTML-гайд](Documentation.html)

## Запуск и сборка игры

Проверяйте изменения кнопкой **Play** в Studio. Откройте **Файл → Собрать игру…**, чтобы выбрать платформу и настроить её во вкладке **Build**. Studio экспортирует игры для macOS, Windows и Linux. Для экспорта Windows или Linux с другой ОС выберите готовый комплект Player. Экспортёру нужен Python 3.9 или новее.

```sh
Tools/cnovels validate "$HOME/Documents/C-Novel-Projects/Example"
Tools/cnovels build "$HOME/Documents/C-Novel-Projects/Example" --platform macos
```

[Профили сборки и запуск Player](Documentation/Studio-Guide.md#запуск-и-сборка-игры)

## Сборка Studio на macOS

Редактор использует C++20 и Qt Widgets, игровой рантайм — SDL3, а адаптивный интерфейс игры — RmlUi.

```sh
brew install cmake ninja python qtbase sdl3 sdl3_ttf libxml2 freetype harfbuzz pkgconf
Tools/cnovels studio
open "Output/Dist/C-Novel-Studio.app"
```

[Требования, упаковка и тесты](Documentation/Studio-Guide.md#сборка-studio-на-macos) · [Архитектура движка](Documentation/Architecture-Roadmap.md)
