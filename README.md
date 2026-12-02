# AmityLink

[English](#english) · [Русский](#русский) · [Downloads / Скачать](https://github.com/fessL228/AmityLink/releases/latest)

## English

AmityLink connects a Windows 95 computer to a Windows 10 or 11 PC over a local Ethernet network. The native x86 client turns a retro desktop, laptop, or tablet into a dashboard and remote control for the modern PC.

- Show the time, alarms, calendar, RSS news, and weather.
- Run configured Windows PC macros and control media playback.
- Take handwritten notes and transfer files in either direction.
- Install signed client updates when the update launcher is set up.

The clock, alarms, and note canvas keep working when the connection drops. Mitsubishi AMiTY VP is one of the devices used for testing.

Download the host and Windows 95 client from [GitHub Releases](https://github.com/fessL228/AmityLink/releases/latest) and follow the release notes for installation. Connect both computers to the same local network. If automatic discovery fails, set `Host=` in the `[net]` section of `AMITY.INI` to the modern PC's IPv4 address. The host uses UDP port `47890` for discovery and TCP port `47891` for control and file transfers.

## Русский

AmityLink связывает компьютер под Windows 95 с ПК под Windows 10 или 11 по локальной сети Ethernet. Нативный x86-клиент подходит для настольного компьютера, ноутбука или планшета. На нём доступны часы, будильник, календарь, RSS, погода, управление воспроизведением, макросы ПК и рукописные заметки. Файлы можно передавать в обе стороны, а клиент с загрузчиком — обновлять подписанными пакетами. Без связи продолжают работать часы, будильник и холст заметок. Mitsubishi AMiTY VP — одно из устройств, использованных для проверки.

## Сборка

- **Хост:** Windows 10/11 и .NET 9 SDK. `dotnet build host\AmityLink.Host\AmityLink.Host.csproj`. Тесты: `dotnet test host\AmityLink.Tests`.
- **Клиент:** Windows 95/x86, Win32 GDI и Winsock 1.1. На ПК с Visual C++ 6.0 SP3 и Python выполните `tablet\build_vc6.bat`. Если компилятор не в `PATH`, задайте `VC6_VC98` до запуска. Готовый клиент — `build\vc6\src\amity.exe`.
- **Загрузчик обновлений:** `tablet\launcher\build_launcher.bat`. [Сборка с открытым ключом и формат обновлений](tablet/launcher/README.md).

## Подключение и настройка

Хост слушает UDP `47890` для обнаружения и TCP `47891` для управления и передачи файлов. Подключите устройство и ПК к одному локальному сегменту. Если автоматический поиск не проходит, укажите IPv4-адрес ПК в `Host=` в секции `[net]` файла `AMITY.INI` на клиенте. Настройки хоста сохраняются в `settings.json` рядом с `AmityLink.Host.exe`.

На Windows 95 язык и тема выбираются на странице **«Система»**. Настройки сохраняются между запусками. При первом соединении за запуск часы сверяются с ПК и дальше идут по локальному таймеру.

На главной странице нажмите на погоду, чтобы открыть прогноз на сегодня и завтра, или на часы, чтобы настроить будильник. Будильник можно сохранить без сети; при подключении к хосту версия 105 передаст ему настройки. Во вкладке **«Новости»** нажмите на заголовок, чтобы читать статью по страницам. Если полный текст недоступен, показывается описание из ленты.

На хосте макросы редактируются во вкладке **«Макросы»**; клиент получает список кнопок и запускает выбранный макрос по нажатию. Крестик скрывает окно хоста в области уведомлений и оставляет соединение активным. Двойной щелчок по значку возвращает окно; **«Выход»** в меню значка завершает приложение. Флажок **«Автозапуск с Windows»** внизу окна включает запуск хоста при входе текущего пользователя.

Чтобы подписаться на Google Calendar, в веб-версии Google Calendar откройте **Настройки → нужный календарь → Интеграция календаря** и скопируйте **Секретный адрес в формате iCal**. Вставьте его в раздел календарей на хосте, по одному адресу на строку, сохраните и обновите. Это подписка только для чтения: события подтягиваются по ссылке. Секретный адрес даёт доступ к событиям календаря — храните его только в локальной конфигурации.

[Установка и результаты проверок](docs/install.md) · [Протокол](docs/protocol.md) · [Передача файлов](docs/file-transfer.md)
