# Публикация в Steam

После импорта откройте **Настроить Steam** на карточке пакета. Введите App ID игры и Depot ID нужных платформ из Steamworks. Для облака используйте постоянный идентификатор профиля. Его изменение меняет каталог локальных сохранений.

## Достижения

1. Импортируйте **Достижения** и задайте игровой ID, например `ending.first`. Расставьте выдачу в игре.
2. Создайте и опубликуйте в Steamworks достижение с API Name `ACH_FIRST_ENDING`.
3. В **Настроить Steam** внесите этот API Name напротив `ending.first`. Пустое поле оставляет достижение доступным в игре.

## Закрытая бета Windows x64

1. В Steamworks подготовьте App ID, Windows Depot ID, вариант запуска и закрытую ветку. Выдайте аккаунту сборки права на загрузку, а тестерам доступ к приложению и ветке. Укажите квоту Cloud и перенесите правила из `steam-auto-cloud.json`.
2. На Windows x64 скачайте Steamworks SDK и соберите игру командой `Tools/cnovels build <проект> --platform windows --steam-sdk <каталог-sdk>`. Используйте `artifact` из результата. SDK нужен для Steam-достижений. Для SteamPipe и Auto-Cloud подходит и обычная Release-сборка.
3. Подготовьте VDF командой `Tools/cnovels steam <проект> --artifact 'windows=<artifact>' --preview`. Она готовит конфигурацию проверки и выводит локальные препятствия в `preflight.blockers`. Запуск этого VDF через SteamCMD создаёт список файлов в режиме Preview. Для проверки аккаунт SteamCMD должен иметь доступ к App ID.
4. Когда локальная проверка пройдена, повторите генерацию без `--preview`. В SteamCMD выполните `run_app_build <путь-из-appBuild>` и назначьте полученный Build ID закрытой ветке в Steamworks.
5. Откройте установленную игру из библиотеки Steam, получите достижение за концовку, сохранитесь на выборе, выйдите и загрузите слот на другом устройстве. После обновления игры повторите загрузку уже существующего слота.

[Steamworks SDK](https://partner.steamgames.com/doc/sdk) · [Достижения](https://partner.steamgames.com/doc/features/achievements) · [Автооблако](https://partner.steamgames.com/doc/features/cloud) · [Загрузка SteamPipe](https://partner.steamgames.com/doc/sdk/uploading)
