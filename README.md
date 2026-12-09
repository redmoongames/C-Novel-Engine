<p align="center">
  <img src="Assets/Studio/AppIcon.png" width="72" height="72" alt="">
</p>

<h1 align="center">C-Novel-Studio</h1>

<p align="center">
  Движок и визуальный редактор для визуальных новелл и 2D-игр с видом сверху
</p>

<p align="center">
  <a href="https://redmoonthebest.itch.io/c-novel-studio#download"><strong>Скачать 0.2.0 на itch.io ↓</strong></a>
  ·
  <a href="https://github.com/redmoongames/C-Novel-Engine/releases/tag/v0.2.0">GitHub Releases</a>
  ·
  <a href="Documentation/Studio-Guide.md">Руководство</a>
  ·
  <a href="Documentation/Architecture-Roadmap.md">Дорожная карта</a>
</p>

<p align="center">
  <a href="Documentation/Images/workspace.webp">
    <img src="Documentation/Images/workspace.webp" alt="Редактор C-Novel-Studio. На карте особняка выделена мебель, справа открыты её свойства.">
  </a>
</p>

## Возможности Studio

- **Визуальные новеллы.** Пишите реплики, развилки и условия в текстовых сценариях `.novel`. Добавляйте портреты и озвучку, запускайте сцену с выбранной метки. [Сценарии и редактор новелл](Documentation/Studio-Guide.md#текстовые-новеллы)
- **2D-карты.** Рисуйте тайлами, размещайте мебель и настраивайте свет и коллизии на холсте. Используйте одну карту в нескольких сценах с разными точками появления. [Карты и свет](Documentation/Studio-Guide.md#2d-карты-и-свет)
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

Studio открывает карты, Canvas и текстовые новеллы в одном проекте. Учебные проекты показывают ветвление и сохранения в новелле, пошаговый бой на Lua, перемещение ящиков и установку баррикад на карте.

Проверка проекта и экспорт используют общую диагностику. Play запускает снимок с черновиками. Установленная Studio для macOS arm64 экспортирует стандартные проекты встроенным Player и проверяет запуск игры перед публикацией пакета.

Архив 0.2.0 рассчитан на Apple Silicon с macOS 27.2 или новее.

[Заметки к выпуску](Documentation/Release-0.2.0.md) · [Загрузки itch.io](https://redmoonthebest.itch.io/c-novel-studio#download)

| Платформа | Что запустить после распаковки |
| --- | --- |
| **macOS 27.2+ · Apple Silicon · 0.2.0** | `C-Novel-Studio.app` |
| **Windows · x64 · 0.1.4** | `C-Novel-Studio.exe` |
| **Linux · x64 · Ubuntu 26.04 · 0.1.4** | `./C-Novel-Studio` из папки архива |

> [!WARNING]
> Движок не тестировался на Windows и Linux. На этих платформах возможны ошибки и неожиданное поведение.

## Начало работы

1. Откройте Studio и выберите язык. По умолчанию выбран английский. Также доступны русский, испанский, французский и немецкий.
2. Нажмите **Create Project**, чтобы создать игру из шаблона, или откройте существующий `project.cnproj`.
3. Нажмите **Play**, чтобы запустить стартовую сцену. В шаблоне уже есть 2D-комната с персонажем и стартовым меню.

[Руководство по Studio](Documentation/Studio-Guide.md#начало-работы) · [Иллюстрированный HTML-гайд](Documentation.html)

## Запуск и сборка игры

Проверяйте изменения кнопкой **Play** в Studio. Чтобы собрать отдельную игру на macOS, укажите папку своего проекта в командах ниже.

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
