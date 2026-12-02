using System.Globalization;
using System.Net;
using System.Net.Http;
using System.Text.Json;

namespace AmityLink.Host;

/// <summary>
/// Погода из Open-Meteo (https://open-meteo.com) без ключа API. Координаты берутся
/// из настроек либо определяются по названию места через геокодирующий API.
/// Клиентам расширений хост рассылает WX|0/1|температура|состояние, а клиентам 105+
/// отдаёт детальный прогноз WX_DETAIL_BEGIN … WX_SLOT … WX_DETAIL_END по часовым
/// данным того же запроса (forecast_days=2, локальный пояс точки).
/// </summary>
public sealed class WeatherService
{
    private const string ForecastUrl = "https://api.open-meteo.com/v1/forecast";
    private const string GeocodeUrl = "https://geocoding-api.open-meteo.com/v1/search";

    /// <summary>Слоты детального прогноза: день 0/1 и часы 0/6/12/18.</summary>
    private static readonly (int Day, int Hour)[] DetailGrid =
    {
        (0, 0), (0, 6), (0, 12), (0, 18),
        (1, 0), (1, 6), (1, 12), (1, 18),
    };

    private static readonly Dictionary<int, string> Conditions = new()
    {
        [0] = "ясно",
        [1] = "преимущественно ясно",
        [2] = "переменная облачность",
        [3] = "пасмурно",
        [45] = "туман",
        [48] = "туман с изморозью",
        [51] = "лёгкая морось",
        [53] = "морось",
        [55] = "сильная морось",
        [56] = "ледяная морось",
        [57] = "сильная ледяная морось",
        [61] = "небольшой дождь",
        [63] = "дождь",
        [65] = "сильный дождь",
        [66] = "ледяной дождь",
        [67] = "сильный ледяной дождь",
        [71] = "небольшой снег",
        [73] = "снег",
        [75] = "сильный снег",
        [77] = "снежные зёрна",
        [80] = "небольшой ливень",
        [81] = "ливень",
        [82] = "сильный ливень",
        [85] = "небольшой снегопад",
        [86] = "снегопад",
        [95] = "гроза",
        [96] = "гроза с градом",
        [99] = "гроза с сильным градом",
    };

    private readonly SettingsStore _settings;
    private readonly LogBuffer _log;
    private readonly HttpClient _http;
    private readonly SemaphoreSlim _refreshGate = new(1, 1);
    private readonly object _gate = new();
    private DateTime _lastAttempt = DateTime.MinValue;
    private int _available;
    private string _temp = string.Empty;
    private string _condition = string.Empty;
    private string _status = "погода выключена";
    private string _geocodeLocation = string.Empty;
    private (double Latitude, double Longitude)? _geocode;
    private List<HourlyPoint> _hourly = new();
    private DateTime _hourlyBaseDate;

    /// <summary>UTC-смещение пояса точки прогноза из ответа Open-Meteo (utc_offset_seconds); null — неизвестно.</summary>
    private TimeSpan? _forecastOffset;

    /// <summary>Одна часовая точка прогноза (локальное время точки, температура °C, код WMO).</summary>
    private sealed class HourlyPoint
    {
        public DateTime Time;
        public int TempC;
        public int Wmo;
    }

    public WeatherService(SettingsStore settings, LogBuffer log)
        : this(settings, log, null)
    {
    }

    /// <summary>Внутренний конструктор для тестов: свой обработчик HTTP.</summary>
    internal WeatherService(SettingsStore settings, LogBuffer log, HttpMessageHandler? handler)
    {
        _settings = settings;
        _log = log;
        _http = new HttpClient(handler ?? new HttpClientHandler
        {
            AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate,
        })
        {
            Timeout = TimeSpan.FromSeconds(15),
        };
        _http.DefaultRequestHeaders.UserAgent.ParseAdd("AmityLink/1.0");
    }

    /// <summary>Состояние погоды изменилось: нужно переслать WX клиентам расширений.</summary>
    public event Action? Changed;

    /// <summary>Текущее состояние для окна хоста.</summary>
    public string StatusText
    {
        get
        {
            lock (_gate) return _status;
        }
    }

    /// <summary>Готовая строка протокола для моментального снимка.</summary>
    public string CurrentFrame
    {
        get
        {
            lock (_gate) return Protocol.Weather(_available, _temp, _condition);
        }
    }

    /// <summary>
    /// Слоты детального прогноза для WX_DETAIL (не более 8): день 0 — сегодня, 1 — завтра
    /// в локальном поясе точки прогноза; час берётся из сетки 0/6/12/18, значение — из
    /// ближайшей часовой точки этого дня. Пусто — прогноз недоступен или выключен.
    /// </summary>
    public IReadOnlyList<(int Day, int Hour, int TempC, int Wmo)> DetailSlots
    {
        get
        {
            lock (_gate)
            {
                if (_available == 0 || _hourly.Count == 0) return Array.Empty<(int, int, int, int)>();
                return ComputeSlots(_hourly, _hourlyBaseDate);
            }
        }
    }

    /// <summary>
    /// Прогноз для деталей устарел: данных ещё нет либо часовой ряд начинается не
    /// сегодняшним днём (например, прогноз получен до полуночи и «день 0» уже вчера).
    /// «Сегодня» считается в локальном поясе точки прогноза (utc_offset_seconds из
    /// ответа Open-Meteo), а не в поясе хоста: при переходе через полночь в поясе
    /// точки или при разнице поясов хоста и точки оценка остаётся осмысленной.
    /// </summary>
    public bool DetailSlotsStale
    {
        get
        {
            lock (_gate)
            {
                if (_hourly.Count == 0) return true;
                var forecastToday = _forecastOffset.HasValue
                    ? (DateTime.UtcNow + _forecastOffset.Value).Date
                    : DateTime.Today;
                return _hourlyBaseDate.Date != forecastToday;
            }
        }
    }

    private static List<(int Day, int Hour, int TempC, int Wmo)> ComputeSlots(
        List<HourlyPoint> hourly, DateTime baseDate)
    {
        var result = new List<(int, int, int, int)>(DetailGrid.Length);
        foreach (var (day, hour) in DetailGrid)
        {
            var targetDate = baseDate.Date.AddDays(day);
            HourlyPoint? best = null;
            var bestDelta = int.MaxValue;
            foreach (var point in hourly)
            {
                if (point.Time.Date != targetDate) continue;
                var delta = Math.Abs(point.Time.Hour - hour);
                if (delta < bestDelta || (delta == bestDelta && best != null && point.Time < best.Time))
                {
                    best = point;
                    bestDelta = delta;
                }
            }

            if (best != null) result.Add((day, hour, best.TempC, best.Wmo));
        }

        return result;
    }

    /// <summary>Обновляет погоду, если с прошлой попытки прошло не меньше minInterval.</summary>
    public Task<bool> RefreshIfStaleAsync(TimeSpan minInterval, CancellationToken cancellationToken)
    {
        lock (_gate)
        {
            if (DateTime.UtcNow - _lastAttempt < minInterval) return Task.FromResult(false);
            _lastAttempt = DateTime.UtcNow;
        }

        return RefreshAsync(cancellationToken);
    }

    /// <summary>Принудительно обновляет погоду. Возвращает true при успехе.</summary>
    public async Task<bool> RefreshAsync(CancellationToken cancellationToken)
    {
        if (!await _refreshGate.WaitAsync(0, cancellationToken).ConfigureAwait(false))
        {
            return false;
        }

        try
        {
            return await RefreshCoreAsync(cancellationToken).ConfigureAwait(false);
        }
        finally
        {
            _refreshGate.Release();
        }
    }

    /// <summary>
    /// Обеспечивает свежие слоты детального прогноза для WX_DETAIL_REQ: если обновление
    /// уже идёт (фоновое при старте хоста, по таймеру или от другого клиента), ждёт его
    /// завершения и перепроверяет кэш — дублирующий запрос к сети не выполняется.
    /// Собственный запрос делается только если после ожидания кэш всё ещё пуст или
    /// устарел. Ожидание ограничено cancellationToken вызывающего, поток не блокируется.
    /// </summary>
    public async Task<bool> EnsureDetailSlotsAsync(CancellationToken cancellationToken)
    {
        if (!DetailSlotsStale) return DetailSlots.Count > 0;

        var acquired = false;
        try
        {
            // Бесконечное ожидание по времени, но ограниченное cancellationToken
            // вызывающего; при успехе gate захвачен (acquired = true).
            await _refreshGate.WaitAsync(cancellationToken).ConfigureAwait(false);
            acquired = true;
            // Пока ждали, обновление могло завершиться — повторный запрос не нужен.
            if (!DetailSlotsStale) return DetailSlots.Count > 0;
            return await RefreshCoreAsync(cancellationToken).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            return false;
        }
        finally
        {
            if (acquired) _refreshGate.Release();
        }
    }

    /// <summary>Тело обновления: вызывается только при удержании <see cref="_refreshGate"/>.</summary>
    private async Task<bool> RefreshCoreAsync(CancellationToken cancellationToken)
    {
        try
        {
            var settings = _settings.Current.Weather;
            if (!settings.Enabled)
            {
                lock (_gate) _hourly = new List<HourlyPoint>();
                SetData(0, string.Empty, string.Empty, "погода выключена");
                return true;
            }

            var (latitude, longitude) = await ResolveCoordinatesAsync(settings, cancellationToken).ConfigureAwait(false);
            if (double.IsNaN(latitude) || double.IsNaN(longitude))
            {
                SetStatus(string.IsNullOrWhiteSpace(settings.Location)
                    ? "задайте координаты или название места"
                    : $"место «{Protocol.CleanText(settings.Location)}» не найдено");
                return false;
            }

            var url = string.Format(CultureInfo.InvariantCulture,
                "{0}?latitude={1}&longitude={2}&current=temperature_2m,weather_code&hourly=temperature_2m,weather_code&forecast_days=2&timezone=auto",
                ForecastUrl, latitude, longitude);

            using var response = await _http.GetAsync(url, cancellationToken).ConfigureAwait(false);
            if (!response.IsSuccessStatusCode)
            {
                SetStatus($"погода: HTTP {(int)response.StatusCode}");
                _log.Add("СИСТЕМА", $"погода Open-Meteo: HTTP {(int)response.StatusCode}");
                return false;
            }

            await using var stream = await response.Content.ReadAsStreamAsync(cancellationToken).ConfigureAwait(false);
            using var doc = await JsonDocument.ParseAsync(stream, cancellationToken: cancellationToken).ConfigureAwait(false);

            if (!doc.RootElement.TryGetProperty("current", out var current))
            {
                SetStatus("погода: в ответе нет данных current");
                return false;
            }

            var temperature = current.TryGetProperty("temperature_2m", out var jTemp) ? jTemp.GetDouble() : double.NaN;
            var code = current.TryGetProperty("weather_code", out var jCode) ? jCode.GetInt32() : -1;
            if (double.IsNaN(temperature))
            {
                SetStatus("погода: нет температуры");
                return false;
            }

            var hourly = ParseHourly(doc.RootElement);

            // Пояс точки прогноза (timezone=auto): «сегодня/завтра» слотов считаются по нему.
            TimeSpan? forecastOffset = null;
            if (doc.RootElement.TryGetProperty("utc_offset_seconds", out var jOffset) &&
                jOffset.ValueKind == JsonValueKind.Number)
            {
                forecastOffset = TimeSpan.FromSeconds(jOffset.GetDouble());
            }

            var tempText = ((int)Math.Round(temperature, MidpointRounding.AwayFromZero)).ToString(CultureInfo.InvariantCulture);
            var condition = Conditions.TryGetValue(code, out var c) ? c : "погодные условия неизвестны";
            var locationSuffix = string.IsNullOrWhiteSpace(settings.Location)
                ? string.Empty
                : " · " + Protocol.CleanText(settings.Location);
            lock (_gate)
            {
                _hourly = hourly;
                if (hourly.Count > 0)
                {
                    _hourlyBaseDate = hourly[0].Time.Date;
                    _forecastOffset = forecastOffset;
                }
            }

            SetData(1, tempText, condition,
                $"погода: {tempText} °C, {condition}{locationSuffix}, обновлено {DateTime.Now:HH:mm}");
            return true;
        }
        catch (OperationCanceledException)
        {
            return false;
        }
        catch (Exception ex)
        {
            SetStatus("ошибка погоды: " + ex.Message);
            _log.Add("СИСТЕМА", "погода Open-Meteo: " + ex.Message);
            return false;
        }
    }

    /// <summary>
    /// Часовые точки прогноза из блока «hourly» ответа Open-Meteo. Времена приходят
    /// в локальном поясе точки (timezone=auto) как «гггг-мм-ддTЧЧ:00». Ошибки отдельных
    /// строк пропускаются; список ограничен сверху.
    /// </summary>
    private static List<HourlyPoint> ParseHourly(JsonElement root)
    {
        var result = new List<HourlyPoint>();
        if (!root.TryGetProperty("hourly", out var hourly) ||
            !hourly.TryGetProperty("time", out var times) || times.ValueKind != JsonValueKind.Array ||
            !hourly.TryGetProperty("temperature_2m", out var temps) || temps.ValueKind != JsonValueKind.Array ||
            !hourly.TryGetProperty("weather_code", out var codes) || codes.ValueKind != JsonValueKind.Array)
        {
            return result;
        }

        var count = Math.Min(times.GetArrayLength(),
            Math.Min(temps.GetArrayLength(), codes.GetArrayLength()));
        // Два дня по 24 часа плюс запас на сдвиг пояса.
        count = Math.Min(count, 64);

        for (var i = 0; i < count; i++)
        {
            if (times[i].ValueKind != JsonValueKind.String ||
                !DateTime.TryParse(times[i].GetString(), CultureInfo.InvariantCulture, DateTimeStyles.None, out var time) ||
                temps[i].ValueKind != JsonValueKind.Number ||
                codes[i].ValueKind != JsonValueKind.Number)
            {
                continue;
            }

            result.Add(new HourlyPoint
            {
                Time = time,
                TempC = (int)Math.Round(temps[i].GetDouble(), MidpointRounding.AwayFromZero),
                Wmo = codes[i].GetInt32(),
            });
        }

        return result;
    }

    /// <summary>Координаты из настроек или геокодирование названия места (с кэшем в памяти).</summary>
    private async Task<(double Latitude, double Longitude)> ResolveCoordinatesAsync(WeatherSettings settings, CancellationToken cancellationToken)
    {
        if (settings.Latitude != 0 || settings.Longitude != 0)
        {
            return (settings.Latitude, settings.Longitude);
        }

        var location = settings.Location;
        if (string.IsNullOrWhiteSpace(location))
        {
            return (double.NaN, double.NaN);
        }

        lock (_gate)
        {
            if (_geocodeLocation == location && _geocode.HasValue)
            {
                return _geocode.Value;
            }
        }

        var url = string.Format(CultureInfo.InvariantCulture,
            "{0}?name={1}&count=1&language=ru&format=json", GeocodeUrl, Uri.EscapeDataString(location));

        using var response = await _http.GetAsync(url, cancellationToken).ConfigureAwait(false);
        if (!response.IsSuccessStatusCode)
        {
            return (double.NaN, double.NaN);
        }

        await using var stream = await response.Content.ReadAsStreamAsync(cancellationToken).ConfigureAwait(false);
        using var doc = await JsonDocument.ParseAsync(stream, cancellationToken: cancellationToken).ConfigureAwait(false);

        if (!doc.RootElement.TryGetProperty("results", out var results) ||
            results.ValueKind != JsonValueKind.Array || results.GetArrayLength() == 0)
        {
            return (double.NaN, double.NaN);
        }

        var first = results[0];
        var lat = first.TryGetProperty("latitude", out var jLat) ? jLat.GetDouble() : double.NaN;
        var lon = first.TryGetProperty("longitude", out var jLon) ? jLon.GetDouble() : double.NaN;
        if (double.IsNaN(lat) || double.IsNaN(lon))
        {
            return (double.NaN, double.NaN);
        }

        lock (_gate)
        {
            _geocodeLocation = location;
            _geocode = (lat, lon);
        }

        return (lat, lon);
    }

    private void SetStatus(string status)
    {
        lock (_gate) _status = status;
        Changed?.Invoke();
    }

    private void SetData(int available, string temp, string condition, string status)
    {
        bool changed;
        lock (_gate)
        {
            changed = _available != available || _temp != temp || _condition != condition || _status != status;
            _available = available;
            _temp = temp;
            _condition = condition;
            _status = status;
        }

        if (changed)
        {
            Changed?.Invoke();
        }
    }
}
