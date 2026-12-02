using System.Globalization;
using System.Net.Http;
using System.Text;
using Ical.Net.CalendarComponents;

namespace AmityLink.Host;

/// <summary>Событие календаря для отправки клиенту и показа в интерфейсе.</summary>
public sealed class CalendarEventItem
{
    public CalendarEventItem(int year, int month, int day, string text, bool remote)
        : this(year, month, day, text, remote, 0, false)
    {
    }

    public CalendarEventItem(int year, int month, int day, string text, bool remote, long startTickUtc, bool allDay)
    {
        Year = year;
        Month = month;
        Day = day;
        Text = text;
        Remote = remote;
        StartTickUtc = startTickUtc;
        AllDay = allDay;
    }

    public int Year { get; }

    public int Month { get; }

    public int Day { get; }

    public string Text { get; }

    /// <summary>true — событие получено из внешнего .ics.</summary>
    public bool Remote { get; }

    /// <summary>Тики UTC начала события; 0 — у локальных событий. Используется для устойчивого порядка.</summary>
    public long StartTickUtc { get; }

    /// <summary>Круглосуточное событие (без времени начала).</summary>
    public bool AllDay { get; }

    public string DateText => string.Format(CultureInfo.InvariantCulture, "{0:0000}-{1:00}-{2:00}", Year, Month, Day);

    public string SourceText => Remote ? "ics" : "локальное";
}

/// <summary>Состояние одного внешнего календаря для интерфейса (без URL).</summary>
public sealed class RemoteCalendarStatus
{
    public RemoteCalendarStatus(string status, DateTime? lastSync, int eventCount)
    {
        Status = status;
        LastSync = lastSync;
        EventCount = eventCount;
    }

    /// <summary>Краткое состояние: «не настроен», «загружено событий: N», «ошибка загрузки: …».</summary>
    public string Status { get; }

    public DateTime? LastSync { get; }

    public int EventCount { get; }
}

/// <summary>
/// Источник событий календаря: локальный список из settings.json и внешние Google-календари
/// (один приватный адрес iCalendar на календарь). Внешние источники обновляются в фоновом
/// режиме; при ошибке одного источника остальные и прежний снимок сохраняются.
/// </summary>
public sealed class CalendarSource
{
    private const int MonthCacheLimit = 12;

    private readonly LogBuffer _log;
    private readonly HttpClient _http;
    private readonly SemaphoreSlim _refreshGate = new(1, 1);
    private readonly object _gate = new();
    private readonly string? _localTzId;
    private List<CalendarEventItem> _local = new();
    private List<CalendarEventItem> _remote = new();
    private string _icsUrl = string.Empty;
    private List<string> _configuredUrls = new();
    private List<SourceSnapshot> _sources = new();
    private string _remoteStatus = "внешний календарь не настроен";
    private DateTime? _lastSync;
    private DateTime _lastAttempt = DateTime.MinValue;
    private readonly Dictionary<(int Year, int Month), List<CalendarEventItem>> _monthCache = new();
    private readonly List<(int Year, int Month)> _monthCacheOrder = new();

    /// <summary>Последний удачный разбор одного источника: сохраняется при ошибках.</summary>
    private sealed class SourceSnapshot
    {
        public string Url = string.Empty;
        public IReadOnlyList<Ical.Net.Calendar>? Calendars;
        public IReadOnlyList<CalendarEventItem>? Items;
        public string Status = string.Empty;
        public DateTime? LastSync;
        public int EventCount;
    }

    private sealed class FetchOutcome
    {
        public bool Ok;
        public IReadOnlyList<Ical.Net.Calendar> Calendars = Array.Empty<Ical.Net.Calendar>();
        public IReadOnlyList<CalendarEventItem>? Items;
        public int EventCount;
        public string Status = string.Empty;

        public static FetchOutcome Success(IReadOnlyList<Ical.Net.Calendar> calendars, IReadOnlyList<CalendarEventItem> items, int eventCount)
            => new() { Ok = true, Calendars = calendars, Items = items, EventCount = eventCount };

        public static FetchOutcome Failure(string status)
            => new() { Ok = false, Status = status };
    }

    public CalendarSource(LogBuffer log)
        : this(log, null, null)
    {
    }

    /// <summary>Внутренний конструктор для тестов: свой обработчик HTTP и фиксированный пояс хоста.</summary>
    internal CalendarSource(LogBuffer log, HttpMessageHandler? handler, string? localTzId = null)
    {
        _log = log;
        _localTzId = localTzId;
        _http = new HttpClient(handler ?? new HttpClientHandler()) { Timeout = TimeSpan.FromSeconds(20) };
        _http.DefaultRequestHeaders.UserAgent.ParseAdd("AmityLink/1.0");
    }

    /// <summary>Изменился локальный список событий.</summary>
    public event Action? LocalChanged;

    /// <summary>Изменилось состояние или содержимое внешних календарей.</summary>
    public event Action? RemoteChanged;

    /// <summary>Первый настроенный адрес .ics (пусто — внешние календари не настроены).</summary>
    public string IcsUrl
    {
        get
        {
            lock (_gate) return _icsUrl;
        }
    }

    /// <summary>Число настроенных адресов .ics.</summary>
    public int IcsUrlCount
    {
        get
        {
            lock (_gate) return _configuredUrls.Count;
        }
    }

    public string RemoteStatus
    {
        get
        {
            lock (_gate) return _remoteStatus;
        }
    }

    public DateTime? LastSync
    {
        get
        {
            lock (_gate) return _lastSync;
        }
    }

    /// <summary>Состояния источников по одному на календарь (URL не входят).</summary>
    public IReadOnlyList<RemoteCalendarStatus> SourceStatuses
    {
        get
        {
            lock (_gate)
            {
                return _sources
                    .Select(s => new RemoteCalendarStatus(s.Status, s.LastSync, s.EventCount))
                    .ToArray();
            }
        }
    }

    public IReadOnlyList<CalendarEventItem> LocalEvents
    {
        get
        {
            lock (_gate) return _local.ToArray();
        }
    }

    /// <summary>Внешние события материализованного горизонта (текущий месяц ±).</summary>
    public IReadOnlyList<CalendarEventItem> RemoteEvents
    {
        get
        {
            lock (_gate) return _remote.ToArray();
        }
    }

    public void SetLocalEvents(IEnumerable<CalendarEventDefinition> events)
    {
        var list = new List<CalendarEventItem>();
        foreach (var item in events)
        {
            if (string.IsNullOrWhiteSpace(item.Text)) continue;
            if (item.Year is < 1970 or > 2200 || item.Month is < 1 or > 12 || item.Day is < 1 or > 31) continue;
            list.Add(new CalendarEventItem(item.Year, item.Month, item.Day, Protocol.CleanText(item.Text), false));
        }

        list.Sort(CalendarEventOrder.Compare);
        lock (_gate) _local = list;
        LocalChanged?.Invoke();
    }

    /// <summary>
    /// Задаёт адреса .ics. Принимает многострочный текст: каждый непустой адрес — отдельный
    /// календарь. Некорректный адрес отбрасывается с записью в журнал.
    /// </summary>
    public bool SetIcsUrl(string? url)
    {
        var lines = new List<string>();
        if (!string.IsNullOrWhiteSpace(url))
        {
            var normalized = url.Replace("\r\n", "\n").Replace('\r', '\n');
            foreach (var raw in normalized.Split('\n'))
            {
                var line = raw.Trim();
                if (line.Length > 0) lines.Add(line);
            }
        }

        return SetUrls(lines);
    }

    /// <summary>Задаёт список адресов .ics (по одному на включённый Google-календарь).</summary>
    public bool SetIcsUrls(IEnumerable<string>? urls)
    {
        var lines = new List<string>();
        foreach (var url in urls ?? Array.Empty<string>())
        {
            var line = (url ?? string.Empty).Trim();
            if (line.Length > 0) lines.Add(line);
        }

        return SetUrls(lines);
    }

    private bool SetUrls(List<string> requested)
    {
        var normalized = new List<string>();
        var invalid = false;
        foreach (var line in requested)
        {
            if (!Uri.TryCreate(line, UriKind.Absolute, out var uri) ||
                (uri.Scheme != Uri.UriSchemeHttp && uri.Scheme != Uri.UriSchemeHttps))
            {
                invalid = true;
                continue;
            }

            if (!normalized.Contains(line, StringComparer.OrdinalIgnoreCase)) normalized.Add(line);
        }

        if (invalid)
        {
            _log.Add("СИСТЕМА", "адрес календаря .ics должен начинаться с http:// или https://");
            return false;
        }

        lock (_gate)
        {
            if (UrlsEqual(_configuredUrls, normalized)) return true;

            _configuredUrls = normalized;
            _sources = MergeSnapshots(_sources, normalized);
            _remote = new List<CalendarEventItem>();
            _monthCache.Clear();
            _monthCacheOrder.Clear();
            _remoteStatus = normalized.Count == 0
                ? "внешний календарь не настроен"
                : "адреса сохранены, данные ещё не загружены";
            _lastSync = null;
            _lastAttempt = DateTime.MinValue;
            _icsUrl = normalized.Count == 0 ? string.Empty : normalized[0];
        }

        RemoteChanged?.Invoke();
        return true;
    }

    private static bool UrlsEqual(List<string> left, List<string> right)
    {
        if (left.Count != right.Count) return false;
        for (var i = 0; i < left.Count; i++)
        {
            if (!string.Equals(left[i], right[i], StringComparison.OrdinalIgnoreCase)) return false;
        }

        return true;
    }

    /// <summary>Сохраняет последние удачные снимки за источниками с теми же адресами.</summary>
    private static List<SourceSnapshot> MergeSnapshots(List<SourceSnapshot> old, List<string> newUrls)
    {
        var result = new List<SourceSnapshot>(newUrls.Count);
        foreach (var url in newUrls)
        {
            var existing = old.FirstOrDefault(s => string.Equals(s.Url, url, StringComparison.OrdinalIgnoreCase));
            var snap = new SourceSnapshot { Url = url };
            if (existing != null)
            {
                snap.Calendars = existing.Calendars;
                snap.Items = existing.Items;
                snap.Status = existing.Status;
                snap.LastSync = existing.LastSync;
                snap.EventCount = existing.EventCount;
            }

            result.Add(snap);
        }

        return result;
    }

    /// <summary>Скачивает и разбирает все источники, если с прошлой попытки прошло не меньше minInterval.</summary>
    public Task<bool> RefreshRemoteIfStaleAsync(TimeSpan minInterval, CancellationToken cancellationToken)
    {
        lock (_gate)
        {
            if (_configuredUrls.Count == 0) return Task.FromResult(false);
            if (DateTime.UtcNow - _lastAttempt < minInterval) return Task.FromResult(false);
            _lastAttempt = DateTime.UtcNow;
        }

        return RefreshRemoteAsync(cancellationToken);
    }

    /// <summary>Принудительно обновляет все внешние календари. Возвращает true, если удачно хотя бы один.</summary>
    public async Task<bool> RefreshRemoteAsync(CancellationToken cancellationToken)
    {
        if (!await _refreshGate.WaitAsync(0, cancellationToken).ConfigureAwait(false))
        {
            return false;
        }

        try
        {
            List<string> urls;
            lock (_gate) urls = new List<string>(_configuredUrls);

            if (urls.Count == 0)
            {
                lock (_gate)
                {
                    _remote = new List<CalendarEventItem>();
                    _remoteStatus = "внешний календарь не настроен";
                    _monthCache.Clear();
                    _monthCacheOrder.Clear();
                }

                RemoteChanged?.Invoke();
                return true;
            }

            var horizon = ComputeHorizon(DateTime.Now);
            var okCount = 0;
            var failCount = 0;
            var anyOk = false;

            for (var i = 0; i < urls.Count; i++)
            {
                if (cancellationToken.IsCancellationRequested) break;
                _log.Add("СИСТЕМА", $"загрузка календаря {i + 1} из {urls.Count}");

                var outcome = await FetchAndParseAsync(urls[i], horizon, cancellationToken).ConfigureAwait(false);

                lock (_gate)
                {
                    if (i < _sources.Count && string.Equals(_sources[i].Url, urls[i], StringComparison.OrdinalIgnoreCase))
                    {
                        var snap = _sources[i];
                        if (outcome.Ok)
                        {
                            snap.Calendars = outcome.Calendars;
                            snap.Items = outcome.Items;
                            snap.EventCount = outcome.EventCount;
                            snap.LastSync = DateTime.Now;
                            snap.Status = $"загружено событий: {outcome.EventCount}";
                            okCount++;
                            anyOk = true;
                        }
                        else
                        {
                            snap.Status = outcome.Status;
                            failCount++;
                        }
                    }
                }
            }

            lock (_gate)
            {
                RebuildMerged();
                if (anyOk) _lastSync = DateTime.Now;
                _remoteStatus = BuildAggregateStatus(urls.Count, okCount, failCount, _lastSync);
                _monthCache.Clear();
                _monthCacheOrder.Clear();
            }

            RemoteChanged?.Invoke();
            return anyOk;
        }
        catch (OperationCanceledException)
        {
            return false;
        }
        finally
        {
            _refreshGate.Release();
        }
    }

    /// <summary>События месяца: сначала локальные, затем внешние; по дате, времени начала и тексту.</summary>
    public IReadOnlyList<CalendarEventItem> ForMonth(int year, int month)
    {
        var horizon = ComputeHorizon(DateTime.Now);
        var monthStart = new DateTime(year, month, 1, 0, 0, 0, DateTimeKind.Unspecified);
        var inHorizon = monthStart >= horizon.Start && monthStart < horizon.EndExclusive;

        List<CalendarEventItem>? remote = null;
        var calendarsToExpand = new List<Ical.Net.Calendar>();

        lock (_gate)
        {
            if (inHorizon)
            {
                remote = _remote.Where(e => e.Year == year && e.Month == month).ToList();
            }
            else if (_monthCache.TryGetValue((year, month), out var cached))
            {
                remote = cached;
            }
            else
            {
                foreach (var snap in _sources)
                {
                    if (snap.Calendars != null) calendarsToExpand.AddRange(snap.Calendars);
                }
            }
        }

        if (remote == null)
        {
            remote = calendarsToExpand.Count == 0
                ? new List<CalendarEventItem>()
                : GoogleIcsParser.ExpandMonth(calendarsToExpand, year, month, _localTzId);

            lock (_gate)
            {
                if (!_monthCache.ContainsKey((year, month)))
                {
                    _monthCache[(year, month)] = remote;
                    _monthCacheOrder.Add((year, month));
                    while (_monthCacheOrder.Count > MonthCacheLimit)
                    {
                        var oldest = _monthCacheOrder[0];
                        _monthCacheOrder.RemoveAt(0);
                        _monthCache.Remove(oldest);
                    }
                }
            }
        }

        lock (_gate)
        {
            var result = new List<CalendarEventItem>();
            result.AddRange(_local.Where(e => e.Year == year && e.Month == month));
            result.AddRange(remote);
            result.Sort(CalendarEventOrder.Compare);
            return result;
        }
    }

    private async Task<FetchOutcome> FetchAndParseAsync(string url, (DateTime Start, DateTime EndExclusive) horizon, CancellationToken cancellationToken)
    {
        try
        {
            using var response = await _http.GetAsync(url, cancellationToken).ConfigureAwait(false);
            if (!response.IsSuccessStatusCode)
            {
                var reason = string.IsNullOrWhiteSpace(response.ReasonPhrase) ? string.Empty : " " + response.ReasonPhrase;
                _log.Add("СИСТЕМА", $"календарь: HTTP {(int)response.StatusCode}{reason}");
                return FetchOutcome.Failure($"ошибка загрузки: HTTP {(int)response.StatusCode}");
            }

            var bytes = await response.Content.ReadAsByteArrayAsync(cancellationToken).ConfigureAwait(false);
            var text = DecodeText(bytes);
            var snapshot = GoogleIcsParser.BuildSnapshot(text, horizon.Start, horizon.EndExclusive, _localTzId);

            foreach (var warning in snapshot.Warnings)
            {
                _log.Add("СИСТЕМА", "календарь: " + warning);
            }

            _log.Add("СИСТЕМА", $"календарь: событий — {snapshot.EventCount}");
            return FetchOutcome.Success(snapshot.Calendars, snapshot.Items, snapshot.EventCount);
        }
        catch (OperationCanceledException)
        {
            return FetchOutcome.Failure("загрузка отменена");
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", "календарь: " + ex.Message);
            return FetchOutcome.Failure("ошибка загрузки: " + ex.Message);
        }
    }

    /// <summary>Горизонт материализации: предыдущий месяц … текущий + 12 месяцев.</summary>
    private static (DateTime Start, DateTime EndExclusive) ComputeHorizon(DateTime now)
    {
        var first = new DateTime(now.Year, now.Month, 1, 0, 0, 0, DateTimeKind.Unspecified);
        return (first.AddMonths(-1), first.AddMonths(13));
    }

    private void RebuildMerged()
    {
        var merged = new List<CalendarEventItem>();
        foreach (var snap in _sources)
        {
            if (snap.Items == null) continue;
            merged.AddRange(snap.Items);
        }

        merged.Sort(CalendarEventOrder.Compare);
        _remote = merged;
    }

    private static string BuildAggregateStatus(int total, int ok, int fail, DateTime? lastSync)
    {
        if (total == 0) return "внешний календарь не настроен";

        var parts = new List<string> { $"календарей: {total}" };
        if (ok > 0) parts.Add($"загружено: {ok}");
        if (fail > 0) parts.Add($"ошибок: {fail}");
        var text = string.Join(" · ", parts);
        if (lastSync.HasValue) text += $" · обновлено {lastSync.Value:HH:mm}";
        return text;
    }

    private static string DecodeText(byte[] bytes)
    {
        try
        {
            return new UTF8Encoding(false, true).GetString(bytes);
        }
        catch (DecoderFallbackException)
        {
            return Protocol.Cp1251.GetString(bytes);
        }
    }

    // ----- Легаси-совместимость: минимальный разбор .ics (только DTSTART и SUMMARY, день начала). -----

    /// <summary>
    /// Легаси-разбор iCalendar: только BEGIN:VEVENT, DTSTART и SUMMARY, по одному событию на день начала.
    /// Новый импорт использует <see cref="GoogleIcsParser"/>; метод сохранён для обратной совместимости.
    /// </summary>
    public static List<CalendarEventItem> ParseIcs(string content)
    {
        var events = new List<CalendarEventItem>();
        var inEvent = false;
        DateTime? start = null;
        var summary = string.Empty;

        foreach (var rawLine in UnfoldLines(content))
        {
            var line = rawLine.TrimEnd();
            if (line.Length == 0) continue;

            if (line.Equals("BEGIN:VEVENT", StringComparison.OrdinalIgnoreCase))
            {
                inEvent = true;
                start = null;
                summary = string.Empty;
                continue;
            }

            if (line.Equals("END:VEVENT", StringComparison.OrdinalIgnoreCase))
            {
                if (inEvent && start.HasValue)
                {
                    var text = string.IsNullOrWhiteSpace(summary) ? "Событие" : summary;
                    events.Add(new CalendarEventItem(start.Value.Year, start.Value.Month, start.Value.Day, text, true));
                }

                inEvent = false;
                continue;
            }

            if (!inEvent) continue;

            var colon = line.IndexOf(':');
            if (colon <= 0) continue;

            var name = line[..colon];
            var value = line[(colon + 1)..];
            var property = name.Split(';')[0].Trim();

            if (property.Equals("DTSTART", StringComparison.OrdinalIgnoreCase))
            {
                start = ParseIcsDate(value);
            }
            else if (property.Equals("SUMMARY", StringComparison.OrdinalIgnoreCase))
            {
                summary = UnescapeIcsText(value);
            }
        }

        events.Sort(CalendarEventOrder.Compare);
        return events;
    }

    private static DateTime? ParseIcsDate(string value)
    {
        var text = value.Trim();
        if (text.Length == 0) return null;

        if (text.EndsWith('Z') || text.EndsWith('z'))
        {
            if (DateTime.TryParseExact(text[..^1], "yyyyMMdd'T'HHmmss", CultureInfo.InvariantCulture,
                    DateTimeStyles.None, out var utc))
            {
                return DateTime.SpecifyKind(utc, DateTimeKind.Utc).ToLocalTime().Date;
            }
        }

        if (text.Length >= 8 &&
            DateTime.TryParseExact(text[..8], "yyyyMMdd", CultureInfo.InvariantCulture, DateTimeStyles.None, out var date))
        {
            return date.Date;
        }

        return null;
    }

    private static string UnescapeIcsText(string value)
    {
        var builder = new StringBuilder(value.Length);
        for (var i = 0; i < value.Length; i++)
        {
            var ch = value[i];
            if (ch == '\\' && i + 1 < value.Length)
            {
                var next = value[++i];
                builder.Append(next switch
                {
                    'n' or 'N' => ' ',
                    ',' => ',',
                    ';' => ';',
                    '\\' => '\\',
                    _ => next,
                });
                continue;
            }

            builder.Append(ch);
        }

        return Protocol.CleanText(builder.ToString());
    }

    private static List<string> UnfoldLines(string content)
    {
        var result = new List<string>();
        var normalized = content.Replace("\r\n", "\n").Replace('\r', '\n');
        foreach (var line in normalized.Split('\n'))
        {
            if (line.Length > 0 && (line[0] == ' ' || line[0] == '\t') && result.Count > 0)
            {
                result[^1] += line[1..];
            }
            else
            {
                result.Add(line);
            }
        }

        return result;
    }
}
