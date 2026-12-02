using System.Globalization;

namespace AmityLink.Host;

/// <summary>
/// Связывает настройки, журнал, будильник, календарь, макросы и сетевые серверы.
/// Один экземпляр используется и окном WPF, и режимом --headless.
/// </summary>
public sealed class HostCore : ISessionHandler
{
    private readonly object _gate = new();
    private readonly object _noteGate = new();
    private readonly Dictionary<ClientSession, List<NoteTransfer>> _noteBuffers = new();
    private System.Threading.Timer? _timeTimer;
    private System.Threading.Timer? _featureTimer;
    private bool _running;

    private const int NoteChunkCount = 50;
    private const int NoteChunkBytes = 160;
    private const int NoteMaxConcurrent = 2;
    private static readonly TimeSpan WeatherRefreshInterval = TimeSpan.FromMinutes(15);
    private static readonly TimeSpan RssRefreshInterval = TimeSpan.FromMinutes(15);

    /// <summary>Один незавершённый приём заметки с планшета (50 кусков по 160 байт = 8000 байт).</summary>
    private sealed class NoteTransfer
    {
        public int Id;
        public readonly byte[] Data = new byte[NoteChunkBytes * NoteChunkCount];
        public readonly bool[] Received = new bool[NoteChunkCount];
        public int Chunks;
        public DateTime StartedUtc = DateTime.UtcNow;
    }

    public HostCore(SettingsStore settingsStore, LogBuffer log)
    {
        Settings = settingsStore;
        Log = log;
        Alarm = new AlarmService();
        Calendar = new CalendarSource(log);
        Macros = new MacroRunner(log);
        Weather = new WeatherService(settingsStore, log);
        Rss = new RssService(settingsStore, log);
        Playback = new PlaybackService(log);
        Notes = new NotesStore(settingsStore);
        Files = new FileTransferService(log);
        Discovery = new DiscoveryServer(log, settingsStore.Current.DiscoveryPort, () => TcpPort, () => HostName);
        Tcp = new TcpServer(log, this, settingsStore.Current.TcpPort, Files);

        ApplyFilesSettings();

        Alarm.Changed += OnAlarmChanged;
        Tcp.ClientsChanged += () => ClientsChanged?.Invoke(Tcp.ClientCount);
        Weather.Changed += OnWeatherChanged;
        Rss.Changed += OnRssChanged;
        Playback.Changed += OnPlaybackChanged;
    }

    public SettingsStore Settings { get; }

    public LogBuffer Log { get; }

    public AlarmService Alarm { get; }

    public CalendarSource Calendar { get; }

    public MacroRunner Macros { get; }

    public WeatherService Weather { get; }

    public RssService Rss { get; }

    public PlaybackService Playback { get; }

    /// <summary>Передача файлов с планшетом: предложения, загрузки, токены и статусы.</summary>
    public FileTransferService Files { get; }

    public NotesStore Notes { get; }

    public DiscoveryServer Discovery { get; }

    public TcpServer Tcp { get; }

    public bool IsRunning
    {
        get
        {
            lock (_gate) return _running;
        }
    }

    public string HostName
    {
        get
        {
            var name = (Settings.Current.HostName ?? string.Empty).Trim();
            return name.Length > 0 ? name : Environment.MachineName;
        }
    }

    public int TcpPort => Settings.Current.TcpPort;

    public event Action<int>? ClientsChanged;

    public event Action<bool>? StateChanged;

    /// <summary>Настройки были перечитаны с диска.</summary>
    public event Action? SettingsReloaded;

    /// <summary>Применяет настройки к сервисам без сохранения на диск.</summary>
    public void ApplySettings()
    {
        Alarm.Load(Settings.Current.Alarm);
        Calendar.SetLocalEvents(Settings.Current.Calendar.Events);
        Calendar.SetIcsUrl(Settings.Current.Calendar.IcsUrl);
        Macros.SetMacros(Settings.Current.Macros);
        ApplyFilesSettings();
    }

    public Task StartAsync()
    {
        lock (_gate)
        {
            if (_running) return Task.CompletedTask;
            _running = true;
        }

        ApplySettings();
        if (Settings.LastError != null)
        {
            Log.Add("СИСТЕМА", "настройки: " + Settings.LastError);
        }

        // Окно уже создано и должно увидеть загруженные макросы и будильник.
        SettingsReloaded?.Invoke();

        var started = false;
        try
        {
            Discovery.Start();
            started = true;
        }
        catch (Exception ex)
        {
            Log.Add("СИСТЕМА", $"не удалось открыть UDP-порт {Discovery.Port}: {ex.Message}");
        }

        try
        {
            Tcp.Start();
            started = true;
        }
        catch (Exception ex)
        {
            Log.Add("СИСТЕМА", $"не удалось открыть TCP-порт {Tcp.Port}: {ex.Message}");
        }

        if (!started)
        {
            lock (_gate) _running = false;
            Log.Add("СИСТЕМА", "сервер не запущен: сетевые порты недоступны");
            StateChanged?.Invoke(false);
            return Task.CompletedTask;
        }

        _timeTimer = new System.Threading.Timer(_ =>
        {
            try
            {
                BroadcastTime();
            }
            catch (Exception ex)
            {
                Log.Add("СИСТЕМА", "ошибка рассылки TIME: " + ex.Message);
            }
        }, null, TimeSpan.FromSeconds(30), TimeSpan.FromSeconds(30));

        _featureTimer = new System.Threading.Timer(_ =>
        {
            try
            {
                Playback.Poll();
            }
            catch (Exception ex)
            {
                Log.Add("СИСТЕМА", "ошибка опроса проигрывателя: " + ex.Message);
            }

            try
            {
                _ = Weather.RefreshIfStaleAsync(WeatherRefreshInterval, CancellationToken.None);
            }
            catch (Exception ex)
            {
                Log.Add("СИСТЕМА", "ошибка обновления погоды: " + ex.Message);
            }

            try
            {
                _ = Rss.RefreshIfStaleAsync(RssRefreshInterval, CancellationToken.None);
            }
            catch (Exception ex)
            {
                Log.Add("СИСТЕМА", "ошибка обновления новостей: " + ex.Message);
            }
        }, null, TimeSpan.FromSeconds(5), TimeSpan.FromSeconds(3));

        Log.Add("СИСТЕМА",
            string.Format(CultureInfo.InvariantCulture,
                "AmityLink запущен. Имя ПК: {0}. UDP {1}, TCP {2}. Клиентов: {3}",
                HostName, Discovery.Port, Tcp.Port, Tcp.ClientCount));

        StateChanged?.Invoke(true);

        if (!string.IsNullOrWhiteSpace(Settings.Current.Calendar.IcsUrl))
        {
            _ = Calendar.RefreshRemoteAsync(CancellationToken.None);
        }

        if (Settings.Current.Weather.Enabled)
        {
            _ = Weather.RefreshAsync(CancellationToken.None);
        }

        if (Settings.Current.Rss.Feeds.Count > 0)
        {
            _ = Rss.RefreshAsync(CancellationToken.None);
        }

        return Task.CompletedTask;
    }

    public async Task StopAsync()
    {
        lock (_gate)
        {
            if (!_running) return;
            _running = false;
        }

        _timeTimer?.Dispose();
        _timeTimer = null;
        _featureTimer?.Dispose();
        _featureTimer = null;

        try
        {
            await Tcp.StopAsync().ConfigureAwait(false);
        }
        catch (Exception ex)
        {
            Log.Add("СИСТЕМА", "ошибка остановки TCP-сервера: " + ex.Message);
        }

        try
        {
            await Discovery.StopAsync().ConfigureAwait(false);
        }
        catch (Exception ex)
        {
            Log.Add("СИСТЕМА", "ошибка остановки UDP-поиска: " + ex.Message);
        }

        Log.Add("СИСТЕМА", "AmityLink остановлен");
        StateChanged?.Invoke(false);
    }

    /// <summary>Перечитывает settings.json и рассылает обновлённое состояние клиентам.</summary>
    public void ReloadSettings()
    {
        Settings.Load();
        ApplySettings();

        if (Settings.LastError != null)
        {
            Log.Add("СИСТЕМА", "настройки: " + Settings.LastError);
        }

        Log.Add("СИСТЕМА",
            $"настройки перечитаны: макросов — {Macros.Macros.Count}, событий календаря — {Settings.Current.Calendar.Events.Count}");

        BroadcastMacros();
        BroadcastAlarm();
        BroadcastTime();
        BroadcastExtensions();
        SettingsReloaded?.Invoke();
    }

    public void SetAlarm(TimeSpan time, bool enabled) => Alarm.Set(time, enabled);

    public bool AddCalendarEvent(int year, int month, int day, string text)
    {
        var cleaned = Protocol.CleanText(text);
        if (cleaned.Length == 0) return false;
        if (year is < 1970 or > 2200 || month is < 1 or > 12) return false;

        DateTime date;
        try
        {
            date = new DateTime(year, month, day);
        }
        catch (ArgumentOutOfRangeException)
        {
            return false;
        }

        Settings.Current.Calendar.Events.Add(new CalendarEventDefinition
        {
            Year = date.Year,
            Month = date.Month,
            Day = date.Day,
            Text = cleaned,
        });

        Calendar.SetLocalEvents(Settings.Current.Calendar.Events);
        SaveSettings();
        Log.Add("СИСТЕМА", $"добавлено событие календаря: {date:dd.MM.yyyy} — {cleaned}");
        return true;
    }

    public bool RemoveCalendarEvent(CalendarEventDefinition item)
    {
        var removed = Settings.Current.Calendar.Events.Remove(item);
        if (!removed) return false;

        Calendar.SetLocalEvents(Settings.Current.Calendar.Events);
        SaveSettings();
        Log.Add("СИСТЕМА", $"удалено событие календаря: {item.DateText} — {item.Text}");
        return true;
    }

    public bool SetIcsUrl(string url)
    {
        if (!Calendar.SetIcsUrl(url)) return false;
        // Сохраняем полный многострочный текст (по одному приватному адресу на календарь),
        // а не только первый адрес: Calendar.IcsUrl возвращает первый источник.
        Settings.Current.Calendar.IcsUrl = (url ?? string.Empty).Trim();
        SaveSettings();
        return true;
    }

    /// <summary>Сохраняет настройки погоды и сразу обновляет данные.</summary>
    public void SaveWeatherSettings(bool enabled, double latitude, double longitude, string location)
    {
        Settings.Current.Weather.Enabled = enabled;
        Settings.Current.Weather.Latitude = double.IsNaN(latitude) ? 0 : latitude;
        Settings.Current.Weather.Longitude = double.IsNaN(longitude) ? 0 : longitude;
        Settings.Current.Weather.Location = (location ?? string.Empty).Trim();
        SaveSettings();
        _ = Weather.RefreshAsync(CancellationToken.None);
    }

    /// <summary>Сохраняет выбранные RSS-ленты (не более MaxRssFeeds) и сразу обновляет новости.</summary>
    public void SaveRssSettings(IReadOnlyList<string> feeds)
    {
        var cleaned = feeds
            .Where(feed => !string.IsNullOrWhiteSpace(feed))
            .Select(feed => feed.Trim())
            .Where(feed => Uri.TryCreate(feed, UriKind.Absolute, out var uri) &&
                           (uri.Scheme == Uri.UriSchemeHttp || uri.Scheme == Uri.UriSchemeHttps))
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .Take(SettingsStore.MaxRssFeeds)
            .ToList();
        Settings.Current.Rss.Feeds = cleaned;
        SaveSettings();
        _ = Rss.RefreshAsync(CancellationToken.None);
    }

    /// <summary>Сохраняет папку заметок. Пусто — «Notes» рядом с EXE.</summary>
    public void SaveNotesDirectory(string directory)
    {
        Settings.Current.Notes.Directory = (directory ?? string.Empty).Trim();
        SaveSettings();
    }

    /// <summary>Сохраняет папку приёма файлов. Пусто — «Inbox» рядом с EXE; относительный путь — от EXE.</summary>
    public void SaveFilesDirectory(string directory)
    {
        Settings.Current.Files.Directory = (directory ?? string.Empty).Trim();
        SaveSettings();
        ApplyFilesSettings();
    }

    /// <summary>Переносит папку приёма из настроек в FileTransferService (без активных передач).</summary>
    public void ApplyFilesSettings()
    {
        Files.Configure(new FileTransferSettings { ReceiveDirectory = Settings.Current.Files.Directory });
    }

    /// <summary>IPv4 готовых планшетов с поддержкой передачи файлов (для выбора в окне хоста).</summary>
    public string[] FileCapableDeviceIps() => Tcp.DeviceIps(session => session.SupportsFiles);

    /// <summary>
    /// Предлагает файл выбранному планшету (FILE_OFFER). Хеширование синхронное —
    /// вызывается из фоновой задачи окна. Возвращает null при отказе (файл недоступен
    /// или больше максимума); при успехе предложение уже разослано планшету.
    /// </summary>
    public FileOffer? OfferFileToDevice(string deviceIp, string path, bool isUpdate = false, string? nameOverride = null)
    {
        var offer = Files.OfferFile(deviceIp, path, isUpdate, nameOverride);
        if (offer == null) return null;

        var ip = FileTransferProtocol.NormalizeDeviceIp(deviceIp);
        Tcp.Broadcast(FileTransferProtocol.OfferLine(offer.Token, offer.IsUpdate, offer.Size, offer.Sha256, offer.FileName),
            session => session.RemoteIp == ip && session.SupportsFiles);
        return offer;
    }

    /// <summary>Одобряет загрузку с планшета: выдаёт токен и шлёт планшету FILE_UPLOAD.</summary>
    public FileUploadApproval? ApproveUpload(string deviceIp, string id)
    {
        var approval = Files.ApproveUpload(deviceIp, id);
        if (approval == null) return null;

        Tcp.Broadcast(FileTransferProtocol.UploadLine(approval.Id, approval.Token),
            session => session.RemoteIp == approval.DeviceIp && session.SupportsFiles);
        return approval;
    }

    /// <summary>Отклоняет загрузку с планшета: шлёт FILE_RESULT|declined.</summary>
    public string DeclineUpload(string deviceIp, string id, string? text)
    {
        var line = Files.DeclineUpload(deviceIp, id, text);
        Tcp.Broadcast(line, session => session.RemoteIp != null && session.RemoteIp == FileTransferProtocol.NormalizeDeviceIp(deviceIp) && session.SupportsFiles);
        return line;
    }

    /// <summary>Отзывает неиспользованное предложение ПК: токен перестаёт действовать.</summary>
    public bool RevokeOffer(string token)
    {
        if (!Files.RevokeOffer(token)) return false;
        // Строка строится по спецификации (полный токен): ResultLine модуля обрезает до 20 символов.
        Tcp.Broadcast($"FILE_RESULT|{token}|{FileTransferProtocol.OutcomeDeclined}|отозвано хостом",
            session => session.SupportsFiles);
        return true;
    }

    public Task<bool> RefreshWeatherAsync(CancellationToken cancellationToken) => Weather.RefreshAsync(cancellationToken);

    public Task<bool> RefreshRssAsync(CancellationToken cancellationToken) => Rss.RefreshAsync(cancellationToken);

    public Task<MacroResult> RunMacroAsync(string id, CancellationToken cancellationToken) =>
        Macros.RunAsync(id, cancellationToken);

    /// <summary>
    /// Сохраняет список макросов (до шести кнопок планшета) в settings.json и рассылает
    /// определения подключённым клиентам. Ничего не выполняет: запуск — только по
    /// явной команде MACRO от планшета или кнопке «Выполнить» в окне хоста.
    /// Возвращает текст ошибки или null при успехе.
    /// </summary>
    public string? SaveMacros(IReadOnlyList<MacroDefinition> macros)
    {
        var error = MacroEditing.Validate(macros);
        if (error != null) return error;

        // Новые/изменённые id должны быть каноническими (0..99999 без ведущих нулей) —
        // иначе планшет не примет определение или кнопка будет неактивной. Не тронутые
        // legacy-записи с нечисловыми id из settings.json сохраняются как есть.
        error = MacroEditing.ValidateIds(macros, Settings.Current.Macros.Select(m => m.Id));
        if (error != null) return error;

        var normalized = MacroEditing.Normalize(macros);
        Settings.Current.Macros = normalized;
        SaveSettings();
        Macros.SetMacros(normalized);
        BroadcastMacros();
        Log.Add("СИСТЕМА",
            $"макросы сохранены: {normalized.Count} кнопок (id: {string.Join(", ", normalized.Select(m => m.Id))})");
        return null;
    }

    public void SaveSettings()
    {
        if (Settings.Save()) return;
        Log.Add("СИСТЕМА", Settings.LastError ?? "не удалось сохранить settings.json");
    }

    public void BroadcastTime()
    {
        Tcp.Broadcast(Protocol.Time(Protocol.EpochSeconds(), Protocol.UtcOffsetMinutes(), Alarm.Hhmm, Alarm.Enabled));
    }

    public void BroadcastAlarm()
    {
        Tcp.Broadcast(Protocol.Alarm(Protocol.EpochSeconds(), Protocol.UtcOffsetMinutes(), Alarm.Hhmm, Alarm.StartDate));
    }

    public void BroadcastMacros()
    {
        var macros = TabletMacros();
        Tcp.Broadcast(Protocol.MacrosBegin(macros.Count));
        foreach (var macro in macros)
        {
            var label = string.IsNullOrWhiteSpace(macro.Label) ? macro.Id : macro.Label;
            var icon = string.IsNullOrWhiteSpace(macro.Icon) ? "play" : macro.Icon;
            Tcp.Broadcast(Protocol.MacroDefinition(macro.Id, label, icon));
        }

        Tcp.Broadcast(Protocol.MacrosEnd);
    }

    /// <summary>
    /// Макросы для планшета: только канонические id (0..99999 без ведущих нулей) и не
    /// больше шести (AMITY_MAX_MACROS=6). Legacy-записи с id, которые планшет не может
    /// использовать, остаются в settings.json, но не рассылаются; лишние сверх шести —
    /// тоже. Внутренний: тесты проверяют фильтр напрямую.
    /// </summary>
    internal IReadOnlyList<MacroDefinition> TabletMacros()
    {
        var usable = Macros.Macros
            .Where(macro => MacroEditing.IsCanonicalId(macro.Id))
            .ToList();
        var skipped = Macros.Macros.Count - usable.Count;
        if (skipped > 0)
        {
            Log.Add("СИСТЕМА",
                $"макросов с непригодным для планшета id: {skipped} — они остаются в settings.json, но не рассылаются");
        }

        if (usable.Count <= MacroEditing.MaxMacros) return usable;
        Log.Add("СИСТЕМА", $"макросов больше {MacroEditing.MaxMacros} — планшету переданы первые {MacroEditing.MaxMacros}");
        return usable.Take(MacroEditing.MaxMacros).ToList();
    }

    /// <summary>Рассылает текущее состояние расширений клиентам версии 102+.</summary>
    public void BroadcastExtensions()
    {
        Tcp.Broadcast(Weather.CurrentFrame, session => session.SupportsExtensions);

        Tcp.Broadcast(Protocol.NewsBegin(), session => session.SupportsExtensions);
        foreach (var item in Rss.Items)
        {
            Tcp.Broadcast(Protocol.NewsItem(item.Title, item.Source, item.Hhmm), session => session.SupportsExtensions);
        }

        Tcp.Broadcast(Protocol.NewsEnd, session => session.SupportsExtensions);
        Tcp.Broadcast(Playback.CurrentFrame, session => session.SupportsExtensions);
    }

    private void OnWeatherChanged()
    {
        Tcp.Broadcast(Weather.CurrentFrame, session => session.SupportsExtensions);
    }

    private void OnRssChanged()
    {
        Tcp.Broadcast(Protocol.NewsBegin(), session => session.SupportsExtensions);
        foreach (var item in Rss.Items)
        {
            Tcp.Broadcast(Protocol.NewsItem(item.Title, item.Source, item.Hhmm), session => session.SupportsExtensions);
        }

        Tcp.Broadcast(Protocol.NewsEnd, session => session.SupportsExtensions);
    }

    private void OnPlaybackChanged()
    {
        Tcp.Broadcast(Playback.CurrentFrame, session => session.SupportsExtensions);
    }

    void ISessionHandler.HandleLine(ClientSession session, string line)
    {
        Log.Add("ПРИЁМ", $"{session.Tag}: {line}");

        var parts = line.Split('|');
        var command = parts[0].Trim().ToUpperInvariant();

        switch (command)
        {
            case "HELLO":
                HandleHello(session, parts);
                break;
            case "PING":
                HandlePing(session, parts);
                break;
            case "CAL_REQ":
                HandleCalendarRequest(session, parts);
                break;
            case "CAL_EVENTS_REQ":
                HandleCalendarEventsRequest(session, parts);
                break;
            case "MACRO":
                HandleMacro(session, parts);
                break;
            case "ALARM_ACK":
                HandleAlarmAck(session, parts);
                break;
            case "PLAYER":
                HandlePlayer(session, parts);
                break;
            case "NOTE_BEGIN":
                HandleNoteBegin(session, parts);
                break;
            case "NOTE_DATA":
                HandleNoteData(session, parts);
                break;
            case "NOTE_END":
                HandleNoteEnd(session, parts);
                break;
            case "FILE_SEND":
                HandleFileSend(session, line);
                break;
            case "FILE_RESULT":
                HandleFileResult(session, line);
                break;
            default:
                Log.Add("СИСТЕМА", $"{session.Tag}: неизвестная команда «{parts[0]}»");
                break;
        }
    }

    private void HandleHello(ClientSession session, string[] parts)
    {
        var clientName = parts.Length > 1 ? parts[1].Trim() : "?";
        var version = parts.Length > 2 ? parts[2].Trim() : "?";
        var build = parts.Length > 3 ? parts[3].Trim() : "?";

        if (!session.TryBeginHandshake())
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: повторный HELLO проигнорирован");
            return;
        }

        session.ClientVersion = Protocol.TryParseInt(build, out var clientVersion) ? clientVersion : 0;

        Log.Add("СИСТЕМА", $"{session.Tag}: HELLO от «{clientName}», протокол {version}, версия клиента {build}");

        session.Send(Protocol.Welcome(HostName, TcpPort));
        if (session.SupportsExtensions)
        {
            session.Send(Protocol.Feature);
        }

        if (session.SupportsFiles)
        {
            session.Send(Protocol.FilesFeature);
        }

        SendSnapshot(session);
    }

    private void SendSnapshot(ClientSession session)
    {
        session.Send(Protocol.Time(Protocol.EpochSeconds(), Protocol.UtcOffsetMinutes(), Alarm.Hhmm, Alarm.Enabled));
        session.Send(Protocol.Alarm(Protocol.EpochSeconds(), Protocol.UtcOffsetMinutes(), Alarm.Hhmm, Alarm.StartDate));

        var macros = TabletMacros();
        session.Send(Protocol.MacrosBegin(macros.Count));
        foreach (var macro in macros)
        {
            var label = string.IsNullOrWhiteSpace(macro.Label) ? macro.Id : macro.Label;
            var icon = string.IsNullOrWhiteSpace(macro.Icon) ? "play" : macro.Icon;
            session.Send(Protocol.MacroDefinition(macro.Id, label, icon));
        }

        session.Send(Protocol.MacrosEnd);

        if (!session.SupportsExtensions) return;

        session.Send(Weather.CurrentFrame);

        session.Send(Protocol.NewsBegin());
        foreach (var item in Rss.Items)
        {
            session.Send(Protocol.NewsItem(item.Title, item.Source, item.Hhmm));
        }

        session.Send(Protocol.NewsEnd);
        session.Send(Playback.CurrentFrame);

        _ = Weather.RefreshIfStaleAsync(WeatherRefreshInterval, CancellationToken.None);
        _ = Rss.RefreshIfStaleAsync(RssRefreshInterval, CancellationToken.None);
    }

    private void HandlePing(ClientSession session, string[] parts)
    {
        var tick = parts.Length > 1 ? parts[1].Trim() : "0";
        session.Send(Protocol.Pong(tick, Protocol.EpochSeconds()));
    }

    private void HandleCalendarRequest(ClientSession session, string[] parts)
    {
        if (parts.Length < 3 || !Protocol.TryParseInt(parts[1], out var year) || !Protocol.TryParseInt(parts[2], out var month)
            || year is < 1970 or > 2200 || month is < 1 or > 12)
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: некорректный CAL_REQ");
            session.Send(Protocol.CalendarBegin(0, 0));
            session.Send(Protocol.CalendarEnd);
            return;
        }

        var events = Calendar.ForMonth(year, month);
        session.Send(Protocol.CalendarBegin(year, month));
        if (session.SupportsExtensions)
        {
            // v102: один CAL_DAY на занятый день (объединённый текст)
            foreach (var group in events.GroupBy(item => item.Day))
            {
                var text = string.Join("; ", group.Select(item => item.Text).Where(text => text.Length > 0));
                session.Send(Protocol.CalendarDay(group.Key, Protocol.Truncate(text, 127)));
            }
        }
        else
        {
            // v101: как раньше, CAL_DAY может повторяться для одного дня
            foreach (var item in events)
            {
                session.Send(Protocol.CalendarDay(item.Day, item.Text));
            }
        }

        session.Send(Protocol.CalendarEnd);
        Log.Add("СИСТЕМА", $"{session.Tag}: календарь {year:0000}-{month:00} — событий: {events.Count}");

        if (!string.IsNullOrWhiteSpace(Calendar.IcsUrl))
        {
            _ = Calendar.RefreshRemoteIfStaleAsync(TimeSpan.FromSeconds(60), CancellationToken.None);
        }
    }

    /// <summary>Список событий выбранного дня с постраничным offset (v102): до 8 CAL_EVENT.</summary>
    private void HandleCalendarEventsRequest(ClientSession session, string[] parts)
    {
        // CAL_EVENTS_REQ|<year>|<month>|<day>|<offset>
        if (parts.Length < 5 ||
            !Protocol.TryParseInt(parts[1], out var year) ||
            !Protocol.TryParseInt(parts[2], out var month) ||
            !Protocol.TryParseInt(parts[3], out var day) ||
            !Protocol.TryParseInt(parts[4], out var offset) ||
            year is < 1970 or > 2200 || month is < 1 or > 12 || day is < 1 or > 31 || offset < 0)
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: некорректный CAL_EVENTS_REQ");
            return;
        }

        var events = Calendar.ForMonth(year, month).Where(item => item.Day == day).ToList();
        var total = events.Count;
        if (offset > total) offset = total;

        session.Send(Protocol.CalendarEventsBegin(year, month, day, offset, total));
        for (var i = offset; i < Math.Min(total, offset + 8); i++)
        {
            session.Send(Protocol.CalendarEvent(events[i].Text));
        }

        session.Send(Protocol.CalendarEventsEnd);
        Log.Add("СИСТЕМА", $"{session.Tag}: события {year:0000}-{month:00}-{day:00} — {total}, страница с {offset}");
    }

    /// <summary>Команда проигрывателя PLAYER|generation|seek|секунды либо PLAYER|generation|toggle/prev/next.</summary>
    private void HandlePlayer(ClientSession session, string[] parts)
    {
        if (parts.Length < 3 || !Protocol.TryParseInt(parts[1], out var generation) || generation < 0)
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: некорректный PLAYER");
            return;
        }

        var action = parts[2].Trim().ToLowerInvariant();
        var seconds = parts.Length > 3 ? parts[3].Trim() : null;
        Playback.HandleCommand(generation, action, seconds);
    }

    // ----- Передача файлов (FILE_SEND / FILE_RESULT с планшета) -----

    /// <summary>FILE_SEND|id|size|sha256|name — планшет предлагает загрузку файла на ПК.</summary>
    private void HandleFileSend(ClientSession session, string line)
    {
        if (!session.SupportsFiles)
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: FILE_SEND от клиента без поддержки файлов проигнорирован");
            return;
        }

        if (!FileTransferProtocol.TryParseFileSend(line, out var id, out var size, out var sha256, out var name))
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: некорректный FILE_SEND — отказ");
            return;
        }

        var proposal = Files.HandleFileSend(session.RemoteIp ?? string.Empty, id, size, sha256, name);
        if (proposal == null)
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: FILE_SEND отклонён сервисом файлов");
        }
    }

    /// <summary>
    /// FILE_RESULT|&lt;token&gt;|ok/error/declined|&lt;text&gt; — подтверждение приёма, ошибка или отказ.
    /// Токен передаётся целиком (32 hex, docs/file-transfer.md): разбор модуля обрезает его до 20
    /// символов, поэтому здесь строка разбирается по спецификации, а сервису отдаётся полный токен.
    /// </summary>
    private void HandleFileResult(ClientSession session, string line)
    {
        if (!session.SupportsFiles)
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: FILE_RESULT от клиента без поддержки файлов проигнорирован");
            return;
        }

        var parts = line.Split('|');
        if (parts.Length != 4 ||
            parts[0] != FileTransferProtocol.ResultCommand ||
            parts[2] is not (FileTransferProtocol.OutcomeOk or FileTransferProtocol.OutcomeError or FileTransferProtocol.OutcomeDeclined))
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: некорректный FILE_RESULT");
            return;
        }

        var tokenOrId = parts[1].Trim();
        if (tokenOrId.Length == 0)
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: FILE_RESULT с пустым токеном");
            return;
        }

        Files.HandleFileResult(tokenOrId, parts[2], parts[3]);
    }

    // ----- Заметки (NOTE_BEGIN / NOTE_DATA / NOTE_END) -----

    private void HandleNoteBegin(ClientSession session, string[] parts)
    {
        var idText = parts.Length > 1 ? parts[1].Trim() : string.Empty;
        if (!Protocol.TryParseInt(idText, out var id) || id <= 0)
        {
            Log.Add("СИСТЕМА", $"{session.Tag}: некорректный NOTE_BEGIN «{idText}»");
            session.Send(Protocol.NoteResult(idText, false, "неверный идентификатор"));
            return;
        }

        lock (_noteGate)
        {
            if (!_noteBuffers.TryGetValue(session, out var list))
            {
                list = new List<NoteTransfer>();
                _noteBuffers[session] = list;
            }

            list.RemoveAll(transfer => transfer.Id == id);

            while (list.Count >= NoteMaxConcurrent)
            {
                var dropped = list[0];
                list.RemoveAt(0);
                session.Send(Protocol.NoteResult(
                    dropped.Id.ToString(CultureInfo.InvariantCulture), false, "буфер переполнен: передача отменена"));
                Log.Add("СИСТЕМА", $"{session.Tag}: заметка {dropped.Id} отменена — буфер переполнен");
            }

            list.Add(new NoteTransfer { Id = id });
        }

        Log.Add("СИСТЕМА", $"{session.Tag}: приём заметки {id} начат");
    }

    private void HandleNoteData(ClientSession session, string[] parts)
    {
        if (parts.Length < 4) return;
        if (!Protocol.TryParseInt(parts[1], out var id) || id <= 0) return;
        if (!Protocol.TryParseInt(parts[2], out var index) || index < 0 || index >= NoteChunkCount) return;

        var hex = parts[3].Trim();
        var chunk = new byte[NoteChunkBytes];
        if (hex.Length != NoteChunkBytes * 2)
        {
            DropNoteTransfer(session, id, "неверные данные: ожидались 320 hex-символов");
            return;
        }

        for (var i = 0; i < NoteChunkBytes; i++)
        {
            var hi = HexValue(hex[i * 2]);
            var lo = HexValue(hex[i * 2 + 1]);
            if (hi < 0 || lo < 0)
            {
                DropNoteTransfer(session, id, "неверные данные: не hex-символы");
                return;
            }

            chunk[i] = (byte)(hi * 16 + lo);
        }

        lock (_noteGate)
        {
            if (!_noteBuffers.TryGetValue(session, out var list)) return;
            var transfer = list.FirstOrDefault(item => item.Id == id);
            if (transfer == null) return;

            if (transfer.Received[index]) return; // повторный кусок — пропускаем
            transfer.Received[index] = true;
            Array.Copy(chunk, 0, transfer.Data, index * NoteChunkBytes, NoteChunkBytes);
            transfer.Chunks++;
        }
    }

    private void HandleNoteEnd(ClientSession session, string[] parts)
    {
        var idText = parts.Length > 1 ? parts[1].Trim() : string.Empty;
        if (!Protocol.TryParseInt(idText, out var id) || id <= 0) return;

        NoteTransfer? transfer;
        lock (_noteGate)
        {
            if (!_noteBuffers.TryGetValue(session, out var list)) return;
            transfer = list.FirstOrDefault(item => item.Id == id);
            if (transfer == null) return;
            list.Remove(transfer);
        }

        if (transfer.Chunks < NoteChunkCount)
        {
            session.Send(Protocol.NoteResult(idText, false,
                string.Format(CultureInfo.InvariantCulture, "неполные данные: {0} из {1}", transfer.Chunks, NoteChunkCount)));
            Log.Add("СИСТЕМА", $"{session.Tag}: заметка {id} отклонена — неполные данные ({transfer.Chunks} из {NoteChunkCount})");
            return;
        }

        try
        {
            var fileName = Notes.Save(transfer.Data, transfer.Id);
            session.Send(Protocol.NoteResult(idText, true, $"сохранено: {fileName}"));
            Log.Add("СИСТЕМА", $"{session.Tag}: заметка {id} сохранена — {fileName}");
        }
        catch (Exception ex)
        {
            session.Send(Protocol.NoteResult(idText, false, "не удалось сохранить: " + ex.Message));
            Log.Add("СИСТЕМА", $"{session.Tag}: ошибка сохранения заметки {id} — {ex.Message}");
        }
    }

    private void DropNoteTransfer(ClientSession session, int id, string reason)
    {
        lock (_noteGate)
        {
            if (!_noteBuffers.TryGetValue(session, out var list)) return;
            list.RemoveAll(transfer => transfer.Id == id);
        }

        session.Send(Protocol.NoteResult(id.ToString(CultureInfo.InvariantCulture), false, reason));
        Log.Add("СИСТЕМА", $"{session.Tag}: заметка {id} отклонена — {reason}");
    }

    void ISessionHandler.SessionClosed(ClientSession session)
    {
        lock (_noteGate)
        {
            _noteBuffers.Remove(session); // незавершённые заметки отбрасываются
        }
    }

    private static int HexValue(char c) =>
        c is >= '0' and <= '9' ? c - '0' :
        c is >= 'a' and <= 'f' ? c - 'a' + 10 :
        c is >= 'A' and <= 'F' ? c - 'A' + 10 : -1;

    private void HandleMacro(ClientSession session, string[] parts)
    {
        var id = parts.Length > 1 ? parts[1].Trim() : string.Empty;
        Log.Add("СИСТЕМА", $"{session.Tag}: запрос макроса «{id}»");

        _ = Task.Run(async () =>
        {
            MacroResult result;
            try
            {
                result = await RunMacroAsync(id, CancellationToken.None).ConfigureAwait(false);
            }
            catch (Exception ex)
            {
                Log.Add("СИСТЕМА", $"макрос «{id}»: внутренняя ошибка — {ex.Message}");
                result = new MacroResult(false, "внутренняя ошибка хоста");
            }

            session.Send(Protocol.MacroResult(id, result.Ok, result.Text));
        });
    }

    private void HandleAlarmAck(ClientSession session, string[] parts)
    {
        var epoch = parts.Length > 1 && Protocol.TryParseLong(parts[1], out var parsed) ? parsed : 0;
        string when;
        try
        {
            when = epoch > 0
                ? DateTimeOffset.FromUnixTimeSeconds(epoch).ToLocalTime().ToString("dd.MM.yyyy HH:mm:ss", CultureInfo.InvariantCulture)
                : "время не указано";
        }
        catch (ArgumentOutOfRangeException)
        {
            when = "время вне диапазона";
        }

        Log.Add("СИСТЕМА", $"{session.Tag}: ALARM_ACK — планшет сообщил о срабатывании ({when})");
    }

    private void OnAlarmChanged()
    {
        Settings.Current.Alarm = Alarm.ToSettings();
        SaveSettings();

        var message = Alarm.Enabled
            ? $"будильник включён на {Alarm.DisplayTime}, действует с {Alarm.StartDate:dd.MM.yyyy}"
            : "будильник выключен";
        Log.Add("СИСТЕМА", message);

        BroadcastAlarm();
        BroadcastTime();
    }
}
