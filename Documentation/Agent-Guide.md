# CLI для автоматизации Studio

Используйте `Tools/cnovels` из репозитория или `C-Novel-Studio.app/Contents/Resources/Tools/cnovels` из сборки macOS. Запуск Studio принимает `--project` и `--scene`. В живых командах путь к манифесту определяет проект, а `--scene` задаёт цель независимо от выбранной вкладки. Открытие второй Studio для той же папки проекта завершается ошибкой.

## Чтение и подготовка

При настройке Top Down Mechanic можно задать `tileSize` от 8 до 128 px или опустить поле для размера из карты. Действия Interaction и Trigger используют ссылки на ID объектов текущей сцены. Для `script_event` это объект со Script в режиме `gameplay`. Для `open_ui`, `close_ui` и `toggle_ui` это Canvas версии 2 с ролью `rpg`.

```sh
Tools/cnovels init "$project" --name "Новая игра"
Tools/cnovels inspect "$project" --summary
Tools/cnovels inspect "$project" --scene startup --node camera
Tools/cnovels inspect "$project" --raw --scene startup
Tools/cnovels agent "$project" capabilities
Tools/cnovels agent "$project" status
Tools/cnovels agent "$project" document --scene startup --node camera
```

`inspect` использует загрузчик проекта C++. При ошибке одной сцены ответ содержит её диагностику и данные остальных сцен. `--raw` показывает исходный авторский JSON. `document` читает черновик открытой сцены или загрузит сохранённую сцену без смены вкладки. Из исходников при первом запросе CLI может собрать `cnovels_prepare`. Готовый бинарник можно указать через `CNOVELS_PREPARE`.

Для смены пиксельной сетки сначала запустите `migrate-grid <project> --from 64 --to 48 --dry-run`. Передайте `--output <copy> --report <file>` при записи проверенной копии. `--dry-run` возвращает план в stdout даже при наличии `--report`. Пустой `files` означает, что исходная сетка отсутствует или проект уже перенесён.

`import-unity-scene <project> <export.json>` создаёт отдельную сцену и регистрирует её в манифесте. После импорта проверьте узлы через `inspect <project> --scene <id>`, запустите `validate` и откройте сцену через `play`. [Формат Unity](Studio-Guide.md#импорт-графики-unity-и-большие-карты)

## Совместные правки

Берите `revision` из `document` и передавайте её вместе с запросом. Например, команда ниже меняет только ширину камеры.

```sh
Tools/cnovels agent "$project" set-field --scene startup --node camera \
  --revision "$revision" --json '{"component":"camera","field":"width","value":512}'
```

Для полной замены компонента и пакета правок ревизия обязательна. Пакет для нескольких сцен принимает объект с `revisions` и `operations`. `revisions` связывает каждый ID сцены с прочитанной ревизией. В операции поле `scene` при необходимости переопределяет `--scene`, а `value` содержит её данные. Пакет применяется после проверки всех операций. Две несохранённые правки одного файла карты останавливаются с `document.shared_map_conflict`.

Результат правки содержит `operation`. Передайте его в `undo --operation` или `redo --operation`. При более поздней записи в истории команда вернёт конфликт. Для добавления передайте явный `parent` или `map` в JSON. Позиция, возвращаемая `move`, уже учитывает привязку к сетке. `rename` меняет подпись редактора. Исходное игровое имя доступно в `name`.

## Таймауты и состояние

При таймауте сохраните `session` и `requestId` из ответа. Передача той же команды с обоими идентификаторами возвращает записанный результат или ждёт завершения. Изменённые аргументы с тем же ID вернут конфликт. Результат можно запросить из старого сеанса, пока его данные хранятся в `.cnovels/QtAgent/Sessions`.

```sh
Tools/cnovels agent "$project" result --session "$session" --request-id "$request"
```

`requestState` различает `queued`, `processing`, `completed`, `not_executed`, `unknown` и `not_found`. После аварии со статусом `unknown` проверьте документ или сохранённый результат перед новой правкой. Поле `studio.phase` показывает доступность Studio. Модальное окно возвращает `studio.busy`.

## Ассеты, сохранение и проверки

Для экранов из Figma или задания агенту используйте `import-ui`. `inspect-ui` получает кадр и дерево живого Canvas. [Рабочий процесс UI и примеры](UI-Workflow.md#рабочий-процесс-для-агента)

- `asset` читает текст и ревизию. `edit-asset` принимает `path` и `text`, меняет черновик редактора и добавляет шаг в его историю. Передавайте большие данные через `--json-file` или `--json-file -` из stdin.
- `save --plan` показывает затронутые сцены и файлы и возвращает `confirmation`. Передайте этот токен в `save --confirm` для записи проверенного состава. JSON `{"scope":"project"}` включает все изменённые сцены и текстовые ассеты. Используйте тот же scope для плана и записи.
- `references` ищет входящие ссылки. `replace-map` планирует смену карты в сцене. `move-asset` использует пару `from` и `to` и запрашивает подтверждение плана. Автоматический перенос связанных карт использует устойчивый `mapAssetId`. Если обнаружены ссылки, которые требуют переписывания, план сообщает `canMove: false`.
- `agent … validate` проверяет снимок с черновиками. `validate` верхнего уровня проверяет сохранённый проект. `agent … play` возвращает ID предпросмотра, ревизию снимка и начальную фазу. Дальнейшие фазы и состояние Player доступны через `status`.

```sh
Tools/cnovels play "$project" --scene startup --input activate:start-playing \
  --seed 7 --ticks 60 --expect-scene startup
Tools/cnovels validate "$project"
Tools/cnovels build "$project" --platform macos
```

Автономный `play` запускает сохранённый проект со временным профилем. Повторяйте `--input` для последовательности действий. `--state` сохраняет JSON, `--shot` сохраняет кадр BMP. Из исходников при необходимости укажите готовый Player через `--player`.

Для проверок в одном прогоне используйте `--input interact:<id>`, `--input move:10,0`, `--input key:G` и `--input pad:leftshoulder`. `--lang pt-BR` выбирает локаль. `--debug-console` включает команды `--input "debug:time 2 45"` и `--input "debug:quest repairs"`. Снимок Player содержит `npcPositions`, `animations`, `particles` и `mapObjects`. Фоновый звук и погода проверяются в обычном Play. Фиксированные тики и seed подходят для воспроизводимой проверки игровых событий. [Справочник действий и форматов](Studio-Guide.md#npc-диалоги-и-анимация)

Параметры подложки попадают в план сохранения под `.cnovels/MapReferences`. В снимке `play --state` поле `worldViewport` содержит `[x, y, width, height]` игровой области в логических пикселях.

## Диагностика, проверки состояния и профиль кадров

`play` возвращает `issues` с диагностикой игрового Lua из поддерживаемого Player. Ошибка содержит код, уровень, сцену, объект, путь к скрипту, текст и строку, когда Lua её указал. У живого предпросмотра этот массив доступен в `agent … status`. Добавьте `--strict`, чтобы ошибка Lua или отсутствие канала диагностики завершили тест с ненулевым кодом. `--log` сохраняет вывод Player также при неудачном прогоне.

`--expect-state` принимает пару `/указатель=JSON` и может повторяться. Используйте JSON Pointer для пути к полю. При расхождении массив `assertions` содержит путь, ожидаемое и фактическое значения либо признак отсутствующего поля. Для проверки строк передавайте строковый литерал JSON, например `'/scene="startup"'`. `--profile-output` записывает времена кадров, а в ответе возвращает p95 полного и активного времени кадра, p95 задержки цикла и номер пикового кадра по активному времени. Профиль записывает до пяти секунд. Запрошенные кадры и тики выполняются до конца сценария.

```sh
Tools/cnovels play "$project" --input activate:start-playing --seed 7 --frames 60 --ticks 60 \
  --strict --expect-state '/scene="startup"' --profile-output frames.json --log player.log
Tools/cnovels play "$exported_game" --exported --input activate:start-playing --seed 7 --frames 60 --ticks 60 \
  --strict --expect-state '/scene="startup"'
```

Для macOS передайте путь к `.app`. Для Windows и Linux используйте путь `launcher` из результата экспорта. После распаковки укажите тот же launcher внутри распакованного каталога. Player берёт манифест и ресурсы из экспорта.

## Локальный каталог и примеры компонентов

`assets` использует локальный каталог и импортёр Studio без открытия окна. Укажите `CNOVELS_ASSET_CATALOG`, чтобы выбрать другой каталог пакетов. `list --search` ищет по ID, названию и описанию. `show` возвращает версию, лицензию, превью и будущие пути файлов относительно проекта. При необходимости передайте `--version` в `show` или `install`. Повторная установка той же версии сохраняет файлы автора. При сборке Studio в другой папке укажите бинарник через `--studio` перед подкомандой.

```sh
Tools/cnovels assets "$project" list
# Возьмите ID издателя и пакета из списка.
Tools/cnovels assets "$project" show "$package"
Tools/cnovels assets "$project" install "$package"
```

Ниже — аргументы для правки существующих объектов. Для `set-object-component` передавайте `--revision` из свежего `document`. Команды сами записывают поля сцены в нужном формате. При прямой правке файла сцены v2 поля `sprite` и `script` находятся внутри `components` объекта. Для примера Sprite используйте существующий PNG в папке `Assets` проекта. Для примера Script создайте файл `Assets/Scripts/reward.lua` с текстом `return { on_event = function() return { scene = { reward = true } } end }` и объявите булеву переменную сцены `reward` через `set-variable`.

| Компонент | Команда и данные |
| --- | --- |
| Script на объекте с ID `reward-controller` | `set-object-component --node reward-controller` с JSON `{"component":"script","value":{"mode":"gameplay","asset":"Assets/Scripts/reward.lua"}}`. |
| Sprite на объекте мира | `set-object-component` с JSON `{"component":"sprite","value":{"asset":"Assets/Art/example.png","width":64,"height":64,"anchorX":32,"anchorY":48}}`. |
| Interaction на объекте рядом с игроком | `set-interaction` с JSON `{"field":"on_interaction","actions":[{"type":"script_event","target":"reward-controller","event":"grant"}]}`. Проверьте через `--input interact:<id>` и `--expect-state /sceneVariables/reward=true`. |
