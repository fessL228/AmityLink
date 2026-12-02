using System.Diagnostics.CodeAnalysis;
using System.IO;
using System.Net.Sockets;

namespace AmityLink.Host;

/// <summary>
/// Передача файлов между ПК и планшетом по протоколу docs/file-transfer.md.
/// Управляющие команды (FILE_OFFER/FILE_SEND/FILE_UPLOAD/FILE_RESULT) идут по
/// обычной сессии, содержимое — по отдельному TCP-соединению на тот же порт,
/// первая строка которого FILE_GET (ПК отдаёт) или FILE_PUT (ПК принимает).
///
/// Токен — 32 hex, привязан к IPv4 устройства, направлению и снимку файла
/// (имя, размер, SHA-256), живёт ограниченное время и обслуживает один поток.
/// Получатель пишет в .PART и публикует файл только после проверки длины и
/// хеша. События StatusChanged/ProgressChanged вызываются из фоновых потоков —
/// WPF обязан маршалировать в поток интерфейса.
/// </summary>
public sealed class FileTransferService : IDisposable
{
    private const int BufferSize = 64 * 1024;
    private const int ProgressIntervalMs = 250;
    private const string PartSuffix = ".part";

    private readonly LogBuffer _log;
    private readonly Func<DateTime> _utcNow;
    private readonly Func<string> _newToken;
    private readonly CancellationTokenSource _serviceCts = new();
    private readonly object _gate = new();
    private readonly Dictionary<string, TokenEntry> _tokens = new(StringComparer.Ordinal);
    private readonly Dictionary<string, UploadProposal> _proposals = new(StringComparer.Ordinal);
    private FileTransferSettings _settings;
    private System.Threading.Timer? _sweepTimer;

    /// <summary>Один токен: снимок файла, привязка и флаг занятости соединения.</summary>
    private sealed class TokenEntry
    {
        public required string Token;
        public required FileTransferDirection Direction;
        public required string DeviceIp;
        public required string FileName;
        public required long Size;
        public required string Sha256;
        public required bool IsUpdate;
        public required DateTime ExpiresUtc;
        public required FileTransferState State;

        /// <summary>Полный путь исходного файла для скачивания (null для загрузки).</summary>
        public string? SourcePath;

        /// <summary>Id предложения планшета для загрузки.</summary>
        public string? UploadId;

        /// <summary>1 — соединение передачи в данный момент обслуживается.</summary>
        public int Active;
    }

    /// <summary>Предложение загрузки планшета, ожидающее решения пользователя ПК.</summary>
    private sealed class UploadProposal
    {
        public required string Id;
        public required string DeviceIp;
        public required long Size;
        public required string Sha256;
        public required string FileName;
        public required DateTime CreatedUtc;
    }

    public FileTransferService(
        LogBuffer log,
        FileTransferSettings? settings = null,
        Func<DateTime>? utcNow = null,
        Func<string>? newToken = null)
    {
        _log = log;
        _settings = settings ?? new FileTransferSettings();
        _utcNow = utcNow ?? (() => DateTime.UtcNow);
        _newToken = newToken ?? FileTransferProtocol.NewToken;
    }

    /// <summary>Текущие настройки. Меняются целиком через Configure (не во время активных передач).</summary>
    public FileTransferSettings Settings => _settings;

    /// <summary>Изменение состояния передачи (вызывается из фоновых потоков).</summary>
    public event Action<FileTransferStatus>? StatusChanged;

    /// <summary>Ход передачи по байтам (вызывается из фоновых потоков).</summary>
    public event Action<FileTransferProgress>? ProgressChanged;

    public void Configure(FileTransferSettings settings)
    {
        if (settings == null) return;
        lock (_gate) _settings = settings;
    }

    // ----- Скачивание: ПК → планшет (FILE_OFFER / FILE_GET) -----

    /// <summary>
    /// Снимок файла (имя, размер, SHA-256) и токен для предложения планшету.
    /// Возвращает null, если файл недоступен, больше максимума или адрес неверен.
    /// Хеширование идёт синхронно — вызывающий может перенести в фоновую задачу.
    /// </summary>
    public FileOffer? OfferFile(string deviceIp, string path, bool isUpdate = false, string? nameOverride = null)
    {
        var ip = FileTransferProtocol.NormalizeDeviceIp(deviceIp);
        if (ip == null)
        {
            _log.Add("ФАЙЛЫ", $"предложение отклонено: неверный адрес планшета «{deviceIp}»");
            return null;
        }

        string fullPath;
        try
        {
            fullPath = Path.GetFullPath(path);
        }
        catch (Exception ex)
        {
            _log.Add("ФАЙЛЫ", $"предложение отклонено: путь «{path}» — {ex.Message}");
            return null;
        }

        if (!File.Exists(fullPath))
        {
            _log.Add("ФАЙЛЫ", $"предложение отклонено: файл не найден — {fullPath}");
            return null;
        }

        long size;
        try
        {
            size = new FileInfo(fullPath).Length;
        }
        catch (Exception ex)
        {
            _log.Add("ФАЙЛЫ", $"предложение отклонено: не удалось прочитать файл — {ex.Message}");
            return null;
        }

        if (size > _settings.MaxFileSize)
        {
            _log.Add("ФАЙЛЫ", $"предложение отклонено: файл {size} байт больше максимума {_settings.MaxFileSize}");
            return null;
        }

        string sha;
        try
        {
            sha = FileTransferProtocol.ComputeSha256(fullPath);
        }
        catch (Exception ex)
        {
            _log.Add("ФАЙЛЫ", $"предложение отклонено: не удалось вычислить хеш — {ex.Message}");
            return null;
        }

        var name = FileTransferProtocol.SafeFileName(nameOverride ?? Path.GetFileName(fullPath));
        if (name.Length == 0)
        {
            _log.Add("ФАЙЛЫ", "предложение отклонено: недопустимое имя файла");
            return null;
        }

        // Пакет обновления .AMU распознаётся автоматически (без учёта
        // регистра): выбор такого файла без флажка «как обновление» всё равно
        // попадает на планшет как обновление (UPDATE.PKG + «Установить»), а не
        // как обычный файл в INBOX. Ручной флаг сохраняется и дополняет
        // классификацию (например, для тестового пакета с другим расширением).
        var effectiveIsUpdate = isUpdate ||
            string.Equals(Path.GetExtension(fullPath), ".amu", StringComparison.OrdinalIgnoreCase);

        var token = _newToken();
        var entry = new TokenEntry
        {
            Token = token,
            Direction = FileTransferDirection.Download,
            DeviceIp = ip,
            FileName = name,
            Size = size,
            Sha256 = sha,
            IsUpdate = effectiveIsUpdate,
            ExpiresUtc = _utcNow().Add(_settings.TokenLifetime),
            State = FileTransferState.Offered,
            SourcePath = fullPath,
        };

        lock (_gate) _tokens[token] = entry;
        EnsureSweepTimer();

        _log.Add("ФАЙЛЫ", $"предложен файл «{name}» ({size} байт, sha {sha[..8]}) для {ip}" + (effectiveIsUpdate ? " как обновление" : string.Empty));
        RaiseStatus(entry, FileTransferState.Offered, null);
        return new FileOffer { Token = token, IsUpdate = effectiveIsUpdate, Size = size, Sha256 = sha, FileName = name };
    }

    /// <summary>Отозвать неиспользованное предложение ПК (токен перестаёт действовать).</summary>
    public bool RevokeOffer(string token)
    {
        if (!FileTransferProtocol.IsValidToken(token)) return false;
        TokenEntry? entry;
        lock (_gate)
        {
            if (!_tokens.TryGetValue(token, out entry) || entry.Direction != FileTransferDirection.Download) return false;
            _tokens.Remove(token);
        }

        _log.Add("ФАЙЛЫ", $"предложение «{entry.FileName}» отозвано");
        RaiseStatus(entry, FileTransferState.Revoked, null);
        return true;
    }

    /// <summary>
    /// Обработка FILE_RESULT с планшета (подтверждение приёма, ошибка или отказ):
    /// токен освобождается, состояние попадает в события.
    /// </summary>
    public void HandleFileResult(string tokenOrId, string outcome, string text)
    {
        var state = outcome switch
        {
            FileTransferProtocol.OutcomeOk => FileTransferState.Completed,
            FileTransferProtocol.OutcomeDeclined => FileTransferState.Declined,
            _ => FileTransferState.Failed,
        };

        TokenEntry? entry;
        lock (_gate)
        {
            if (!_tokens.TryGetValue(tokenOrId, out entry))
            {
                _log.Add("ФАЙЛЫ", $"FILE_RESULT с неизвестным токеном «{tokenOrId}» проигнорирован");
                return;
            }

            _tokens.Remove(tokenOrId);
            if (entry.UploadId != null) _proposals.Remove(Key(entry.DeviceIp, entry.UploadId));
        }

        _log.Add("ФАЙЛЫ", $"«{entry.FileName}»: {state.ToString().ToLowerInvariant()} — {text}");
        RaiseStatus(entry, state, text);
    }

    // ----- Загрузка: планшет → ПК (FILE_SEND / FILE_UPLOAD / FILE_PUT) -----

    /// <summary>
    /// Предложение загрузки от планшета (FILE_SEND). Проверяет размер, хеш и имя;
    /// возвращает null, если предложение некорректно. Повторное предложение с тем же
    /// id заменяет предыдущее.
    /// </summary>
    public FileUploadProposal? HandleFileSend(string deviceIp, string id, long size, string sha256, string name)
    {
        var ip = FileTransferProtocol.NormalizeDeviceIp(deviceIp);
        if (ip == null)
        {
            _log.Add("ФАЙЛЫ", $"FILE_SEND отклонён: неверный адрес планшета «{deviceIp}»");
            return null;
        }

        var cleanId = Protocol.Truncate(Protocol.CleanText(id), FileTransferProtocol.MaxIdLength);
        if (cleanId.Length == 0)
        {
            _log.Add("ФАЙЛЫ", $"FILE_SEND отклонён: пустой id ({ip})");
            return null;
        }

        if (size < 0 || size > _settings.MaxFileSize)
        {
            _log.Add("ФАЙЛЫ", $"FILE_SEND {cleanId} отклонён: размер {size} вне допустимого диапазона ({ip})");
            return null;
        }

        sha256 = (sha256 ?? string.Empty).Trim().ToLowerInvariant();
        if (!FileTransferProtocol.IsValidSha256(sha256))
        {
            _log.Add("ФАЙЛЫ", $"FILE_SEND {cleanId} отклонён: неверный SHA-256 ({ip})");
            return null;
        }

        var fileName = FileTransferProtocol.SafeFileName(name);
        if (fileName.Length == 0)
        {
            _log.Add("ФАЙЛЫ", $"FILE_SEND {cleanId} отклонён: недопустимое имя файла ({ip})");
            return null;
        }

        var proposal = new UploadProposal
        {
            Id = cleanId,
            DeviceIp = ip,
            Size = size,
            Sha256 = sha256,
            FileName = fileName,
            CreatedUtc = _utcNow(),
        };

        lock (_gate) _proposals[Key(ip, cleanId)] = proposal;
        EnsureSweepTimer();

        _log.Add("ФАЙЛЫ", $"планшет {ip} предлагает «{fileName}» ({size} байт, sha {sha256[..8]}), id {cleanId}");
        RaiseStatus(new FileTransferStatus(cleanId, FileTransferDirection.Upload, ip, fileName, size, sha256,
            FileTransferState.Proposed, null, false, _utcNow()));
        return new FileUploadProposal { Id = cleanId, DeviceIp = ip, Size = size, Sha256 = sha256, FileName = fileName };
    }

    /// <summary>
    /// Одобрение загрузки пользователем ПК: выдаёт токен, привязанный к адресу,
    /// файлу и направлению. Возвращает null, если предложение уже неактуально.
    /// </summary>
    public FileUploadApproval? ApproveUpload(string deviceIp, string id)
    {
        var ip = FileTransferProtocol.NormalizeDeviceIp(deviceIp);
        if (ip == null) return null;

        var cleanId = Protocol.Truncate(Protocol.CleanText(id), FileTransferProtocol.MaxIdLength);
        UploadProposal? proposal;
        lock (_gate)
        {
            if (!_proposals.TryGetValue(Key(ip, cleanId), out proposal)) return null;
        }

        var token = _newToken();
        var entry = new TokenEntry
        {
            Token = token,
            Direction = FileTransferDirection.Upload,
            DeviceIp = ip,
            FileName = proposal.FileName,
            Size = proposal.Size,
            Sha256 = proposal.Sha256,
            IsUpdate = false,
            ExpiresUtc = _utcNow().Add(_settings.TokenLifetime),
            State = FileTransferState.Approved,
            UploadId = proposal.Id,
        };

        lock (_gate) _tokens[token] = entry;

        _log.Add("ФАЙЛЫ", $"загрузка «{proposal.FileName}» одобрена ({ip}), токен {token[..8]}");
        RaiseStatus(entry, FileTransferState.Approved, null);
        return new FileUploadApproval
        {
            Id = proposal.Id,
            Token = token,
            DeviceIp = ip,
            Size = proposal.Size,
            Sha256 = proposal.Sha256,
            FileName = proposal.FileName,
        };
    }

    /// <summary>Отказ в загрузке: предложение удаляется, возвращается строка FILE_RESULT|declined.</summary>
    public string DeclineUpload(string deviceIp, string id, string? text)
    {
        var ip = FileTransferProtocol.NormalizeDeviceIp(deviceIp);
        var cleanId = Protocol.Truncate(Protocol.CleanText(id), FileTransferProtocol.MaxIdLength);
        var reason = string.IsNullOrWhiteSpace(text) ? "отказано пользователем ПК" : Protocol.CleanText(text);

        if (ip != null)
        {
            lock (_gate) _proposals.Remove(Key(ip, cleanId));
        }

        _log.Add("ФАЙЛЫ", $"загрузка {cleanId} отклонена ({ip ?? "?"}): {reason}");
        RaiseStatus(new FileTransferStatus(cleanId, FileTransferDirection.Upload, ip ?? string.Empty, string.Empty, 0,
            string.Empty, FileTransferState.Declined, reason, false, _utcNow()));
        return FileTransferProtocol.ResultLine(cleanId, FileTransferProtocol.OutcomeDeclined, reason);
    }

    // ----- Отдельное соединение передачи -----

    /// <summary>
    /// Обслуживает соединение передачи файла. Вызывается TcpServer после того, как
    /// первая строка прочитана и распознана как FILE_GET/FILE_PUT. Возвращается после
    /// завершения или обрыва; клиент закрывается.
    /// </summary>
    public async Task HandleTransferConnectionAsync(TcpClient client, string? deviceIp, string firstLine, CancellationToken cancellationToken)
    {
        using var linked = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken, _serviceCts.Token);
        var ct = linked.Token;
        var token = string.Empty;

        try
        {
            client.NoDelay = true;
            await using var stream = client.GetStream();

            var ip = FileTransferProtocol.NormalizeDeviceIp(deviceIp);
            if (ip == null)
            {
                await SendErrorAsync(stream, "неизвестный адрес устройства", ct).ConfigureAwait(false);
                return;
            }

            if (FileTransferProtocol.TryParseGetLine(firstLine, out token, out var offset))
            {
                await ServeGetAsync(client, stream, token, offset, ip, ct).ConfigureAwait(false);
            }
            else if (FileTransferProtocol.TryParsePutLine(firstLine, out token))
            {
                await ServePutAsync(client, stream, token, ip, ct).ConfigureAwait(false);
            }
            else
            {
                _log.Add("ФАЙЛЫ", $"передача отклонена: неизвестная первая строка «{Protocol.Truncate(firstLine, 60)}»");
                await SendErrorAsync(stream, "неизвестная команда", ct).ConfigureAwait(false);
            }
        }
        catch (EndOfStreamException)
        {
            _log.Add("ФАЙЛЫ", "передача прервана: соединение закрылось раньше времени (файл остался в .PART)");
        }
        catch (Exception ex) when (ex is IOException or SocketException or ObjectDisposedException or OperationCanceledException)
        {
            // обрыв связи или таймаут бездействия: .PART сохраняется для продолжения
        }
        catch (Exception ex)
        {
            _log.Add("ФАЙЛЫ", $"ошибка соединения передачи: {ex.Message}");
        }
    }

    /// <summary>
    /// Читает первую строку соединения (до CRLF) для классификации: передача файла
    /// или обычная сессия. Возвращает null при EOF, таймауте или строке длиннее
    /// Protocol.MaxLineBytes.
    /// </summary>
    public static async Task<string?> ReadFirstLineAsync(NetworkStream stream, CancellationToken cancellationToken, int timeoutMs)
    {
        using var idle = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        idle.CancelAfter(timeoutMs);

        var pending = new List<byte>(128);
        var single = new byte[1];
        try
        {
            while (true)
            {
                var read = await stream.ReadAsync(single.AsMemory(0, 1), idle.Token).ConfigureAwait(false);
                if (read <= 0) return null;

                var value = single[0];
                if (value == (byte)'\n')
                {
                    while (pending.Count > 0 && pending[^1] == (byte)'\r') pending.RemoveAt(pending.Count - 1);
                    return pending.Count == 0 ? string.Empty : Protocol.Cp1251.GetString(pending.ToArray());
                }

                if (value == (byte)'\r') continue;
                if (pending.Count >= Protocol.MaxLineBytes) return null;
                pending.Add(value);
            }
        }
        catch (Exception ex) when (ex is IOException or SocketException or ObjectDisposedException or OperationCanceledException)
        {
            return null;
        }
    }

    private async Task ServeGetAsync(TcpClient client, NetworkStream stream, string token, long offset, string deviceIp, CancellationToken ct)
    {
        TokenEntry? entry;
        lock (_gate)
        {
            if (!_tokens.TryGetValue(token, out entry)) entry = null;
        }

        if (!await ValidateTokenAsync(stream, entry, deviceIp, FileTransferDirection.Download, ct).ConfigureAwait(false))
        {
            return;
        }

        try
        {
            // Снимок обязан оставаться актуальным: файл существует, длина и хеш совпадают.
            if (!File.Exists(entry!.SourcePath!))
            {
                await SendErrorAsync(stream, "исходный файл недоступен", ct).ConfigureAwait(false);
                return;
            }

            if (new FileInfo(entry.SourcePath!).Length != entry.Size)
            {
                await SendErrorAsync(stream, "исходный файл изменился", ct).ConfigureAwait(false);
                return;
            }

            var shaNow = await Task.Run(() => FileTransferProtocol.ComputeSha256(entry.SourcePath!), ct).ConfigureAwait(false);
            if (!string.Equals(shaNow, entry.Sha256, StringComparison.Ordinal))
            {
                await SendErrorAsync(stream, "исходный файл изменился", ct).ConfigureAwait(false);
                return;
            }

            if (offset < 0 || offset > entry.Size)
            {
                await SendErrorAsync(stream, "неверное смещение", ct).ConfigureAwait(false);
                return;
            }

            RaiseStatus(entry, FileTransferState.Transferring, offset > 0 ? $"продолжение с {offset}" : null);
            await WriteLineAsync(stream, FileTransferProtocol.OkLine(entry.Size, entry.Sha256), ct).ConfigureAwait(false);

            if (offset < entry.Size)
            {
                await CopyRangeAsync(stream, entry.SourcePath!, offset, entry.Size - offset, entry, ct).ConfigureAwait(false);
            }

            _log.Add("ФАЙЛЫ", $"скачивание «{entry.FileName}» завершено ({entry.Size} байт, {deviceIp})");
        }
        finally
        {
            Interlocked.Exchange(ref entry!.Active, 0);
        }
    }

    private async Task ServePutAsync(TcpClient client, NetworkStream stream, string token, string deviceIp, CancellationToken ct)
    {
        TokenEntry? entry;
        lock (_gate)
        {
            if (!_tokens.TryGetValue(token, out entry)) entry = null;
        }

        if (!await ValidateTokenAsync(stream, entry, deviceIp, FileTransferDirection.Upload, ct).ConfigureAwait(false))
        {
            return;
        }

        var partPath = string.Empty;
        try
        {
            var receiveDirectory = _settings.ResolveReceiveDirectory();
            Directory.CreateDirectory(receiveDirectory);
            partPath = Path.Combine(receiveDirectory, "." + token + PartSuffix);

            var offset = 0L;
            if (File.Exists(partPath))
            {
                var length = new FileInfo(partPath).Length;
                if (length <= entry!.Size)
                {
                    offset = length;
                }
                else
                {
                    File.Delete(partPath);
                    offset = 0;
                }
            }

            if (offset == 0 && !File.Exists(partPath))
            {
                // Пустой файл и возобновление с нуля: .PART создаётся заранее,
                // иначе финальная проверка длины упадёт на отсутствующем файле.
                using (File.Create(partPath))
                {
                }
            }

            if (offset > 0) _log.Add("ФАЙЛЫ", $"загрузка «{entry!.FileName}» продолжается с {offset}");

            RaiseStatus(entry!, FileTransferState.Transferring, offset > 0 ? $"продолжение с {offset}" : null);
            await WriteLineAsync(stream, FileTransferProtocol.OkOffsetLine(offset), ct).ConfigureAwait(false);

            if (offset < entry!.Size)
            {
                await ReceiveRangeAsync(stream, partPath, offset, entry.Size - offset, entry, ct).ConfigureAwait(false);

                // Строгий протокол: лишние байты после размера — ошибка. Ожидание
                // короткое и детерминированное: лишние данные почти всегда уже в буфере,
                // а задержка до 150 мс на финал загрузки незаметна.
                if (await HasPendingDataAsync(client, TimeSpan.FromMilliseconds(150), ct).ConfigureAwait(false))
                {
                    await SendErrorAsync(stream, "лишние данные после файла", ct).ConfigureAwait(false);
                    return;
                }
            }

            var actual = new FileInfo(partPath).Length;
            var sha = await Task.Run(() => FileTransferProtocol.ComputeSha256(partPath), ct).ConfigureAwait(false);
            if (actual != entry.Size || !string.Equals(sha, entry.Sha256, StringComparison.Ordinal))
            {
                await SendErrorAsync(stream, "файл не совпадает с описанием (длина или хеш)", ct).ConfigureAwait(false);
                _log.Add("ФАЙЛЫ", $"загрузка «{entry.FileName}» отклонена: длина {actual} из {entry.Size}, хеш {sha[..8]} не совпал ({deviceIp})");
                RaiseStatus(entry, FileTransferState.Failed, "длина или хеш не совпали");
                return;
            }

            var finalPath = UniquePath(receiveDirectory, entry.FileName);
            File.Move(partPath, finalPath);
            lock (_gate) _tokens.Remove(token);

            await WriteLineAsync(stream, FileTransferProtocol.DoneOk, ct).ConfigureAwait(false);
            _log.Add("ФАЙЛЫ", $"загрузка «{entry.FileName}» сохранена как «{Path.GetFileName(finalPath)}» ({entry.Size} байт, {deviceIp})");
            RaiseStatus(entry, FileTransferState.Completed, Path.GetFileName(finalPath));
        }
        finally
        {
            Interlocked.Exchange(ref entry!.Active, 0);
        }
    }

    /// <summary>
    /// Проверяет токен: существует, направление то же, IPv4 совпадает, срок не вышел,
    /// соединение единственное. При ошибке отправляет FILE_ERROR и возвращает false.
    /// </summary>
    private async Task<bool> ValidateTokenAsync(
        NetworkStream stream,
        [NotNullWhen(true)] TokenEntry? entry,
        string deviceIp,
        FileTransferDirection direction,
        CancellationToken ct)
    {
        if (entry == null)
        {
            _log.Add("ФАЙЛЫ", "соединение передачи с неизвестным токеном отклонено");
            await SendErrorAsync(stream, "неизвестный токен", ct).ConfigureAwait(false);
            return false;
        }

        if (entry.Direction != direction)
        {
            await SendErrorAsync(stream, "токен не для этого направления", ct).ConfigureAwait(false);
            return false;
        }

        if (!string.Equals(entry.DeviceIp, deviceIp, StringComparison.Ordinal))
        {
            _log.Add("ФАЙЛЫ", $"токен {entry.Token[..8]} отклонён: адрес {deviceIp} не совпадает с привязкой {entry.DeviceIp}");
            await SendErrorAsync(stream, "токен привязан к другому адресу", ct).ConfigureAwait(false);
            return false;
        }

        if (entry.ExpiresUtc < _utcNow())
        {
            await SendErrorAsync(stream, "токен истёк", ct).ConfigureAwait(false);
            return false;
        }

        if (Interlocked.CompareExchange(ref entry.Active, 1, 0) != 0)
        {
            _log.Add("ФАЙЛЫ", $"токен {entry.Token[..8]}: передача уже идёт, второе соединение отклонено");
            await SendErrorAsync(stream, "передача уже идёт", ct).ConfigureAwait(false);
            return false;
        }

        return true;
    }

    private async Task CopyRangeAsync(NetworkStream stream, string sourcePath, long offset, long count, TokenEntry entry, CancellationToken ct)
    {
        await using var file = new FileStream(sourcePath, FileMode.Open, FileAccess.Read, FileShare.Read, BufferSize, useAsync: true);
        file.Seek(offset, SeekOrigin.Begin);

        var buffer = new byte[BufferSize];
        var remaining = count;
        long transferred = offset;
        var lastReport = DateTime.MinValue;

        while (remaining > 0)
        {
            var chunk = (int)Math.Min(buffer.Length, remaining);
            var read = await file.ReadAsync(buffer.AsMemory(0, chunk), ct).ConfigureAwait(false);
            if (read <= 0) throw new EndOfStreamException("исходный файл короче снимка: изменился во время передачи");

            using var idle = CancellationTokenSource.CreateLinkedTokenSource(ct);
            idle.CancelAfter(_settings.IdleTimeout);
            await stream.WriteAsync(buffer.AsMemory(0, read), idle.Token).ConfigureAwait(false);

            remaining -= read;
            transferred += read;
            TryReportProgress(entry, transferred, ref lastReport);
        }

        TryReportProgress(entry, offset + count, ref lastReport);
    }

    private async Task ReceiveRangeAsync(NetworkStream stream, string partPath, long offset, long count, TokenEntry entry, CancellationToken ct)
    {
        await using var file = new FileStream(partPath, FileMode.OpenOrCreate, FileAccess.Write, FileShare.None, BufferSize, useAsync: true);
        if (offset > 0)
        {
            file.Seek(offset, SeekOrigin.Begin);
        }
        else
        {
            file.SetLength(0);
        }

        var buffer = new byte[BufferSize];
        var remaining = count;
        long received = offset;
        var lastReport = DateTime.MinValue;

        while (remaining > 0)
        {
            var chunk = (int)Math.Min(buffer.Length, remaining);
            using var idle = CancellationTokenSource.CreateLinkedTokenSource(ct);
            idle.CancelAfter(_settings.IdleTimeout);
            var read = await stream.ReadAsync(buffer.AsMemory(0, chunk), idle.Token).ConfigureAwait(false);
            if (read <= 0) throw new EndOfStreamException("планшет закрыл соединение раньше конца файла");

            await file.WriteAsync(buffer.AsMemory(0, read), ct).ConfigureAwait(false);
            remaining -= read;
            received += read;
            TryReportProgress(entry, received, ref lastReport);
        }

        await file.FlushAsync(ct).ConfigureAwait(false);
        TryReportProgress(entry, offset + count, ref lastReport);
    }

    private void TryReportProgress(TokenEntry entry, long bytes, ref DateTime lastReport)
    {
        var now = DateTime.UtcNow;
        if ((now - lastReport).TotalMilliseconds < ProgressIntervalMs && bytes < entry.Size) return;
        lastReport = now;
        TryRaise(ProgressChanged, new FileTransferProgress(entry.Token, entry.Direction, entry.FileName, bytes, entry.Size));
    }

    /// <summary>
    /// Ждёт короткое окно, пока все байты отправителя дойдут до буфера сокета,
    /// и проверяет, не прислал ли клиент больше, чем заявлено.
    /// </summary>
    private static async Task<bool> HasPendingDataAsync(TcpClient client, TimeSpan window, CancellationToken ct)
    {
        var deadline = DateTime.UtcNow + window;
        while (DateTime.UtcNow < deadline)
        {
            if (client.Client.Poll(0, SelectMode.SelectRead))
            {
                try
                {
                    return client.Client.Available > 0;
                }
                catch (Exception)
                {
                    return false;
                }
            }

            await Task.Delay(20, ct).ConfigureAwait(false);
        }

        return false;
    }

    /// <summary>Имя для сохранения без перезаписи: при совпадении добавляется « (2)», « (3)» и т.д.</summary>
    private static string UniquePath(string directory, string fileName)
    {
        var baseName = Path.GetFileNameWithoutExtension(fileName);
        var extension = Path.GetExtension(fileName);
        var candidate = Path.Combine(directory, fileName);
        var counter = 1;
        while (File.Exists(candidate))
        {
            candidate = Path.Combine(directory, $"{baseName} ({counter}){extension}");
            counter++;
        }

        return candidate;
    }

    private async Task WriteLineAsync(NetworkStream stream, string line, CancellationToken ct)
    {
        var bytes = Protocol.Cp1251.GetBytes(line + Protocol.LineSeparator);
        using var idle = CancellationTokenSource.CreateLinkedTokenSource(ct);
        idle.CancelAfter(_settings.IdleTimeout);
        await stream.WriteAsync(bytes.AsMemory(0, bytes.Length), idle.Token).ConfigureAwait(false);
        await stream.FlushAsync(idle.Token).ConfigureAwait(false);
    }

    private Task SendErrorAsync(NetworkStream stream, string text, CancellationToken ct) =>
        WriteLineAsync(stream, FileTransferProtocol.ErrorLine(text), ct);

    // ----- Состояние и очистка -----

    /// <summary>Снимок всех передач для первоначального заполнения вкладки «Файлы».</summary>
    public IReadOnlyList<FileTransferStatus> SnapshotStatuses()
    {
        var now = _utcNow();
        lock (_gate)
        {
            var list = new List<FileTransferStatus>(_tokens.Count + _proposals.Count);
            foreach (var entry in _tokens.Values)
            {
                var state = entry.Active != 0 && entry.State == FileTransferState.Transferring
                    ? entry.State
                    : entry.ExpiresUtc < now && entry.State is FileTransferState.Approved or FileTransferState.Offered
                        ? FileTransferState.Expired
                        : entry.State;
                list.Add(MakeStatus(entry, state, null));
            }

            foreach (var proposal in _proposals.Values)
            {
                list.Add(new FileTransferStatus(proposal.Id, FileTransferDirection.Upload, proposal.DeviceIp, proposal.FileName,
                    proposal.Size, proposal.Sha256, FileTransferState.Proposed, null, false, proposal.CreatedUtc));
            }

            return list;
        }
    }

    /// <summary>Очистка истёкших токенов и старых .PART. Вызывается таймером и доступна для тестов.</summary>
    public void SweepNow()
    {
        var now = _utcNow();
        var expired = new List<TokenEntry>();
        lock (_gate)
        {
            foreach (var entry in _tokens.Values)
            {
                if (entry.ExpiresUtc >= now || entry.Active != 0) continue;
                expired.Add(entry);
            }

            foreach (var entry in expired)
            {
                _tokens.Remove(entry.Token);
                if (entry.UploadId != null) _proposals.Remove(Key(entry.DeviceIp, entry.UploadId));
            }
        }

        foreach (var entry in expired)
        {
            _log.Add("ФАЙЛЫ", $"срок токена «{entry.FileName}» истёк");
            RaiseStatus(entry, FileTransferState.Expired, "срок токена истёк");
        }

        var retention = _settings.PartRetention;
        try
        {
            var directory = _settings.ResolveReceiveDirectory();
            if (!Directory.Exists(directory)) return;

            foreach (var file in Directory.GetFiles(directory, ".*" + PartSuffix))
            {
                var fileName = Path.GetFileName(file);
                if (fileName.Length != 1 + 32 + PartSuffix.Length) continue;
                var token = fileName.Substring(1, 32);

                TokenEntry? live;
                lock (_gate) live = _tokens.TryGetValue(token, out var e) ? e : null;
                if (live != null) continue; // токен жив: файл ждёт продолжения

                try
                {
                    if (now - File.GetLastWriteTimeUtc(file) > retention)
                    {
                        File.Delete(file);
                        _log.Add("ФАЙЛЫ", $"удалён устаревший .PART «{fileName}»");
                    }
                }
                catch (Exception ex)
                {
                    _log.Add("ФАЙЛЫ", $"не удалось удалить «{fileName}»: {ex.Message}");
                }
            }
        }
        catch (Exception ex)
        {
            _log.Add("ФАЙЛЫ", "ошибка очистки .PART: " + ex.Message);
        }
    }

    private void EnsureSweepTimer()
    {
        lock (_gate)
        {
            if (_sweepTimer != null) return;
            _sweepTimer = new System.Threading.Timer(_ =>
            {
                try
                {
                    SweepNow();
                }
                catch (Exception ex)
                {
                    _log.Add("ФАЙЛЫ", "ошибка фоновой очистки: " + ex.Message);
                }
            }, null, _settings.SweepInterval, _settings.SweepInterval);
        }
    }

    private FileTransferStatus MakeStatus(TokenEntry entry, FileTransferState state, string? text) =>
        new(entry.Token, entry.Direction, entry.DeviceIp, entry.FileName, entry.Size, entry.Sha256, state, text, entry.IsUpdate, _utcNow());

    private void RaiseStatus(TokenEntry entry, FileTransferState state, string? text) =>
        RaiseStatus(MakeStatus(entry, state, text));

    private void RaiseStatus(FileTransferStatus status)
    {
        _log.Add("ФАЙЛЫ", $"[{status.State.ToString().ToLowerInvariant()}] {status.Direction.ToString().ToLowerInvariant()} «{status.FileName}» {status.DeviceIp}{(status.Text == null ? string.Empty : " — " + status.Text)}");
        TryRaise(StatusChanged, status);
    }

    private void TryRaise<T>(Action<T>? handler, T value)
    {
        if (handler == null) return;
        try
        {
            handler(value);
        }
        catch (Exception ex)
        {
            _log.Add("ФАЙЛЫ", "ошибка обработчика события: " + ex.Message);
        }
    }

    private static string Key(string ip, string id) => ip + "\u0001" + id;

    public void Dispose()
    {
        try
        {
            _serviceCts.Cancel();
        }
        catch (Exception)
        {
            // уже остановлен
        }

        lock (_gate)
        {
            _sweepTimer?.Dispose();
            _sweepTimer = null;
            _tokens.Clear();
            _proposals.Clear();
        }

        _serviceCts.Dispose();
    }
}
