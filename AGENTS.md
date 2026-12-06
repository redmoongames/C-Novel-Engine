# C-Novel-Studio

- Редактор находится в `Src/Studio`, универсальный рантайм в `Src/Player`, модель проекта в `Src/Core`.
- Шаблон нового проекта хранится в `Templates/Starter`. Пользовательские игры и ассеты живут вне репозитория движка. Studio предлагает `~/Documents/C-Novel-Projects` как рабочую папку проектов.
- Используй `Tools/cnovels inspect <проект>` для структуры сцен и `Tools/cnovels agent <проект> status` для состояния Studio. Команда `snapshot` возвращает путь к PNG текущего окна.
- Живые команды `open`, `document`, `select`, `add`, `rename`, `enabled`, `save`, `undo`, `redo`, `play`, `stop` работают через открытую Studio с JSON-ответами. Используй их для совместных правок с автором, чтобы сохранялась история редактора.
- Перед выпуском проверяй проекты командой `Tools/cnovels validate <проект>`. Собирай игру через `Tools/cnovels build` и проверяй движок командой `ctest --output-on-failure`.
- Папка `Output` содержит локальные сборки. Папки `.cnovels` содержат локальное состояние и временные файлы проекта.
