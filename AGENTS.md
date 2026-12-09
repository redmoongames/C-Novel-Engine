# C-Novel-Studio

- Редактор на Qt находится в `Src/Studio/Qt`, универсальный рантайм в `Src/Runtime`, модель проекта в `Src/Core`.
- Шаблон нового проекта хранится в `Templates/Starter`. Пользовательские игры и ассеты живут вне репозитория движка. Studio предлагает `~/Documents/C-Novel-Projects` как рабочую папку проектов.
- Игровые Lua-скрипты храни в `Assets/Scripts/` проекта и подключай через компонент Script. Стандартный проект запускается встроенным Player по `startup.scene`; поле `startup.source` оставлено для проектов со своей нативной точкой входа.
- Используй `Tools/cnovels inspect <проект>` для структуры сцен и `Tools/cnovels agent <проект> status` для состояния Studio. Команда `snapshot` возвращает путь к PNG текущего окна.
- Живые команды `open`, `document`, `select`, `add`, `rename`, `enabled`, `save`, `undo`, `redo`, `play`, `stop` работают через открытую Studio с JSON-ответами. Используй их для совместных правок с автором, чтобы сохранялась история редактора.
- Список живых команд возвращает `Tools/cnovels agent <проект> capabilities`. Для совместных правок передавай `--revision` из `document`, а после таймаута проверяй результат по `session` и `requestId`. Подробности в `Documentation/Agent-Guide.md`.
- Перед каждым `git push` репозитория движка повышай версию приложения C-Novel-Studio в файле `VERSION` и включай изменение в отправляемые коммиты. Формат версии — `MAJOR.MINOR.PATCH`. По умолчанию увеличивай `PATCH` на 1 (например, `0.1.0` → `0.1.1`).
- Собирай Studio командой `Tools/cnovels studio`. Перед выпуском проверяй проекты командой `Tools/cnovels validate <проект>`. Собирай игру через `Tools/cnovels build` и проверяй движок командой `ctest --output-on-failure`.
- Папка `Output` содержит локальные сборки. Папки `.cnovels` содержат локальное состояние и временные файлы проекта.
