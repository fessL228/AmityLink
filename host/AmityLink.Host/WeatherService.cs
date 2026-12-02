using System.Globalization;
using System.Net.Http;
using System.Text.Json;

namespace AmityLink.Host;

/// <summary>
/// Погода из Open-Meteo (https://open-meteo.com) без ключа API. Координаты берутся
/// из настроек либо определяются по названию места через геокодирующий API.
/// Клиентам расширений хост рассылает WX|0/1|температура|состояние.
/// </summary>
public sealed class WeatherService
{
    private const string ForecastUrl = "https://api.open-meteo.com/v1/forecast";
    private const string GeocodeUrl = "https://geocoding-api.open-meteo.com/v1/search";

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

    public WeatherService(SettingsStore settings, LogBuffer log)
    {
        _settings = settings;
        _log = log;
        _http = new HttpClient { Timeout = TimeSpan.FromSeconds(15) };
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
            var settings = _settings.Current.Weather;
            if (!settings.Enabled)
            {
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
                "{0}?latitude={1}&longitude={2}&current=temperature_2m,weather_code&timezone=auto",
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

            var tempText = ((int)Math.Round(temperature, MidpointRounding.AwayFromZero)).ToString(CultureInfo.InvariantCulture);
            var condition = Conditions.TryGetValue(code, out var c) ? c : "погодные условия неизвестны";
            var locationSuffix = string.IsNullOrWhiteSpace(settings.Location)
                ? string.Empty
                : " · " + Protocol.CleanText(settings.Location);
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
        finally
        {
            _refreshGate.Release();
        }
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
