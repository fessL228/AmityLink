# Передача файлов на хосте — API и координация интеграции

Дата: 2026-12-02. Трек: `host/` (Windows 11, .NET 9 / WPF).
Дизайн-референс: `docs/file-transfer.md`. Спецификация строк: `docs/tablet-file-transfer-core.md` (клиент).

Этот документ — координационный отчёт для ведущего разработчика: какие модули созданы,
какой API у сервиса файлов, как он уже встроен в `TcpServer`/`HostCore`/`MainWindow`, что
проверено локально и что требует проверки на планшете (Windows 95).

## 1. Новые файлы (изолированы, существующие модули не переписывались)

| Файл | Назначение |
|---|---|
| `host/AmityLink.Host/FileTransferModels.cs` | Настройки, статусы, прогресс, `FileOffer`, `FileUploadProposal`, `FileUploadApproval`. |
| `host/AmityLink.Host/FileTransferProtocol.cs` | Строки `FILE_OFFER/FILE_SEND/FILE_UPLOAD/FILE_RESULT/FILE_GET/FILE_PUT/FILE_OK/FILE_ERROR/FILE_DONE`, парсеры, `NewToken` (32 hex), `SafeFileName`, `NormalizeDeviceIp/PeerIpv4`, SHA-256, `IsTransferFirstLine`. |
| `host/AmityLink.Host/FileTransferService.cs` | Полный сервис: токены с привязкой к IPv4+направлению и сроком жизни, GET/PUT с возобновлением, лимит 16 МиБ, no-overwrite, пустые файлы, `.PART` + финальный хеш, один поток на токен, idle timeout, sweep, события статуса. |
| `host/AmityLink.Tests/FileTransferProtocolTests.cs` | 33 теста протокола (токены, имена, IP, парсеры, билдеры строк, SHA). |
| `host/AmityLink.Tests/FileTransferServiceTests.cs` | 46 тестов сервиса (скачивание, загрузка, возобновление, отказы, idle timeout, sweep). |

Правка вне новых файлов: в `TcpServer.cs` добавлен `using System.IO;` (интеграция ведущего
использует `IOException`). Также в тестовом классе `CalendarSourceTests.cs` устранён
пред-существующий гоночный зависающий тест `Concurrent_refresh_is_serialized_by_gate`
(детерминированная синхронизация через `entered`-сигнал вместо `Task.Delay`).

## 2. API `FileTransferService`

- `Configure(FileTransferSettings)` — папка приёма, лимиты, таймауты.
- `OfferFile(deviceIp, path, isUpdate, nameOverride)` → `FileOffer?` (ПК → планшет, FILE_OFFER).
- `RevokeOffer(token)` → `bool`.
- `HandleFileSend(deviceIp, id, size, sha256, name)` → `FileUploadProposal?` (планшет → ПК, FILE_SEND).
- `ApproveUpload(deviceIp, id)` → `FileUploadApproval?` (выдаёт токен, строка FILE_UPLOAD).
- `DeclineUpload(deviceIp, id, text)` → строка `FILE_RESULT|…|declined|…`.
- `HandleFileResult(tokenOrId, outcome, text)` — подтверждение/ошибка/отказ от планшета.
- `HandleTransferConnectionAsync(TcpClient, deviceIp, firstLine, ct)` — обслуживание отдельного
  соединения передачи (FILE_GET/FILE_PUT).
- `ReadFirstLineAsync(Stream, ct, timeoutMs)` — строгое чтение первой строки (байт за байтом,
  лимит длины, таймаут) для классификации в `TcpServer`.
- `SnapshotStatuses()` → `IReadOnlyList<FileTransferStatus>`.
- `SweepNow()` — принудительная чистка истёкших токенов и `.PART`.
- События `StatusChanged` / `ProgressChanged` — из фоновых потоков; WPF маршалирует через Dispatcher.

Статический хелпер `FileTransferProtocol.IsTransferFirstLine(line)` — классификация
`FILE_GET`/`FILE_PUT` против команд управления. Все токены — 32 символа нижнего регистра hex.

## 3. Интеграция в существующий код (выполнена)

### Protocol.cs / ClientSession.cs
- `Protocol.ClientMinFilesVersion = 103`; `Protocol.FilesFeature = "FILES|1"`.
- `ClientSession.SupportsFiles => ClientVersion >= ClientMinFilesVersion`.

### TcpServer.cs
- Конструктор принимает `FileTransferService? files = null` (null — файлы выключены).
- Приём: `ClassifyAndRouteAsync` читает первую строку через
  `FileTransferService.ReadFirstLineAsync` (таймаут 10 с, лимит `MaxClassifying = 8`).
- `IsTransferFirstLine` → соединение передаётся в `HandleTransferConnectionAsync`
  (не сессия управления, не влияет на `ClientCount`); иначе — обычная `ClientSession`,
  которой передаётся первая строка (HELLO).

### HostCore.cs
- `Files = new FileTransferService(log)`; `ApplyFilesSettings()` переносит
  `Settings.Current.Files.Directory`.
- `OfferFileToDevice(deviceIp, path, isUpdate, nameOverride)` — хеширует, создаёт предложение,
  рассылает `FILE_OFFER` точечно по IP: `Tcp.Broadcast(OfferLine, s => s.RemoteIp == ip && s.SupportsFiles)`.
- `ApproveUpload(deviceIp, id)` / `DeclineUpload(deviceIp, id, text)` — одобрение/отказ с
  точечной рассылкой `FILE_UPLOAD` / `FILE_RESULT|declined`.
- `RevokeOffer(token)` — отзыв с рассылкой `FILE_RESULT|declined` всем клиентам с файлами.
- `FileCapableDeviceIps()` — список IPv4 готовых планшетов (версия ≥ 103) для окна хоста.
- Обработка команд сессии: `FILE_SEND` → `HandleFileSend`, `FILE_RESULT` → `HandleFileResult`
  (проверяют `SupportsFiles` и корректность строки; отказ до выдачи токена идёт строкой
  `FILE_RESULT` с id планшета в поле токена — см. `file-transfer.md`).

### MainWindow.xaml.cs
- Подписка `Files.StatusChanged/ProgressChanged` с маршалингом через `Dispatcher.BeginInvoke`.
- `RefreshFileRows()` из `SnapshotStatuses()`; список устройств из `FileCapableDeviceIps()`.
- Кнопки: выбор файла → `OfferFileToDevice` в фоне (`Task.Run`, хеш не блокирует UI),
  одобрить → `ApproveUpload`, отклонить → `DeclineUpload`; смена папки приёма → `ApplyFilesSettings`.

## 4. Поведение, зафиксированное тестами (79/79 зелёных)

`dotnet test host/AmityLink.Tests` — 79 тестов, 0 падений, 3 последовательных прогона стабильны.

- Протокол: токен 32 hex; валидация токена/SHA; `SafeFileName` (пути срезаются до сегмента,
  управляющие символы и зарезервированные имена отбрасываются, имя не выходит из папки);
  нормализация IPv4 и mapped IPv6; классификация первой строки; парсеры `FILE_GET/PUT/SEND/RESULT`;
  билдеры строк по спецификации; SHA-256 по известному вектору.
- Скачивание (ПК → планшет): полный файл, пустой файл, resume с offset, offset == size,
  offset > size, неизвестный/истёкший токен, привязка к IP, неверное направление,
  эксклюзивность (второе соединение отклонено), источник изменён после оффера,
  `OfferFile` отказ (нет файла / больше лимита), `HandleFileResult` освобождает токен.
- Загрузка (планшет → ПК): полный файл с проверкой хеша и публикацией, пустой файл,
  resume по предсозданному `.PART`, несовпадение хеша (`FILE_ERROR`, `.PART` остаётся),
  лишние байты после размера (ошибка либо обрыв; файл не публикуется), no-overwrite
  (`name (1).ext`), неизвестный токен / чужой IP, `HandleFileSend` отказ
  (размер/хеш/пустой id/не-IPv4), `DeclineUpload` (строка + предложение удалено).
- Жизненный цикл: `SnapshotStatuses` (Offered/Approved/Upload/Download), `SweepNow`
  (истёкшие токены и `.PART`), idle timeout обрывает застрявшую передачу.

## 5. Проверено локально (Windows 11, .NET 9)

- Сборка `AmityLink.Host` и `AmityLink.Tests`: 0 предупреждений, 0 ошибок.
- Полный прогон тестов: 79/79, трижды подряд (сетевая часть стабильна).
- Сетевые тесты на loopback (127.0.0.1) с реальным TCP-акцептором: GET/PUT/resume/отказы,
  закрытие по таймауту.

## 6. Требует проверки на планшете (Windows 95 / AMD Am5x86, 86Box)

- Сетевой обмен по Winsock 1.1: установка соединения, отсутствие блокировки интерфейса
  во время передачи, работа heartbeat-переподключения после обрыва (передача не повторяется).
- Реальный `FILE_OFFER` → приём на планшете → `FILE_GET` с возобновлением (прерывание
  передачи, повторное подключение, докачка с offset).
- `FILE_SEND` → диалог одобрения на хосте → `FILE_UPLOAD` → `FILE_PUT` на планшете,
  контроль `FILE_RESULT|ok/error/declined`.
- Поведение при «лишних байтах» и при обрыве соединения с непрочитанными данными (RST)
  на реальной сетевой карте PCMCIA Xircom.
- Отрисовка и читаемость диалогов файлов на дисплее планшета (через `visual-inspector`).

## 7. Примечания для ведущего

- События сервиса приходят из фоновых потоков — любое обращение к WPF-элементам только через
  `Dispatcher` (в MainWindow уже так).
- `FILE_RESULT` несёт либо 32-hex токен, либо id предложения планшета (до 20 символов);
  `ResultLine` модуля допускает оба (лимит поля 32).
- `.PART`-файлы именуются `.<token>.part` в папке приёма; чистятся по `PartRetention`/`SweepNow`.
- Подпись обновлений (signature) — отдельный трек ведущего; `OfferFile` уже принимает
  `isUpdate`/`nameOverride` для будущего расширения.
