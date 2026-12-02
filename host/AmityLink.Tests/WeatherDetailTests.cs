using System.Globalization;
using System.Net;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Детальный прогноз WeatherService: часовые данные запрашиваются с forecast_days=2,
/// слоты WX_SLOT строятся по сетке 0/6/12/18 для сегодня и завтра в локальном поясе
/// точки, при выключенной погоде ответ пустой.
/// </summary>
public class WeatherDetailTests
{
    private sealed class StubHandler : HttpMessageHandler
    {
        private readonly Func<HttpRequestMessage, CancellationToken, Task<HttpResponseMessage>> _responder;

        public StubHandler(Func<HttpRequestMessage, Task<HttpResponseMessage>> responder)
            => _responder = (request, _) => responder(request);

        public StubHandler(Func<HttpRequestMessage, CancellationToken, Task<HttpResponseMessage>> responder)
            => _responder = responder;

        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
            => _responder(request, cancellationToken);
    }

    private static SettingsStore CreateSettings(bool enabled)
    {
        var path = Path.Combine(Path.GetTempPath(), "amity-weather-detail-" + Guid.NewGuid().ToString("N") + ".json");
        var store = new SettingsStore(path);
        store.Load();
        store.Current.Weather.Enabled = enabled;
        store.Current.Weather.Latitude = 55.75;
        store.Current.Weather.Longitude = 37.61;
        return store;
    }

    /// <summary>Ответ Open-Meteo: current + часовой прогноз на два дня (сегодня с 06:00, завтра целиком).</summary>
    private static string ForecastJson(int year, int month, int day, int? utcOffsetSeconds = null)
    {
        var times = new List<string>();
        var temps = new List<double>();
        var codes = new List<int>();

        void AddDay(int dayOffset, int startHour)
        {
            for (var hour = startHour; hour < 24; hour++)
            {
                times.Add(string.Format(CultureInfo.InvariantCulture, "{0:0000}-{1:00}-{2:00}T{3:00}:00",
                    year, month, day + dayOffset, hour));
                temps.Add(10 + dayOffset * 5 + hour / 6.0);
                codes.Add(hour % 2 == 0 ? 61 : 3);
            }
        }

        AddDay(0, 6);   // сегодня: с 06:00 (как при обновлении утром)
        AddDay(1, 0);   // завтра: целиком

        var payload = new Dictionary<string, object?>
        {
            ["current"] = new { temperature_2m = 12.4, weather_code = 3 },
            ["hourly"] = new { time = times, temperature_2m = temps, weather_code = codes },
        };
        if (utcOffsetSeconds.HasValue) payload["utc_offset_seconds"] = utcOffsetSeconds.Value;

        return JsonSerializer.Serialize(payload);
    }

    [Fact]
    public async Task Detail_slots_cover_two_days_by_hour_grid()
    {
        var log = new LogBuffer(500);
        var requested = new List<string>();
        var handler = new StubHandler(request =>
        {
            lock (requested) requested.Add(request.RequestUri!.ToString());
            var today = DateTime.Today;
            return Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK)
            {
                Content = new StringContent(ForecastJson(today.Year, today.Month, today.Day), Encoding.UTF8, "application/json"),
            });
        });

        var service = new WeatherService(CreateSettings(enabled: true), log, handler);
        Assert.True(await service.RefreshAsync(CancellationToken.None));

        // Запрос требует часовые данные и два дня прогноза.
        var url = Assert.Single(requested);
        Assert.Contains("hourly=temperature_2m,weather_code", url);
        Assert.Contains("forecast_days=2", url);

        var slots = service.DetailSlots;
        Assert.Equal(8, slots.Count); // 2 дня × 4 часа

        var byKey = slots.ToDictionary(s => (s.Day, s.Hour));
        Assert.Contains((0, 0), byKey);
        Assert.Contains((0, 6), byKey);
        Assert.Contains((0, 12), byKey);
        Assert.Contains((0, 18), byKey);
        Assert.Contains((1, 0), byKey);
        Assert.Contains((1, 18), byKey);

        // Полдень сегодня: ровно час 12, температура 10 + 12/6 = 12°C, код чётного часа 61.
        var noon = byKey[(0, 12)];
        Assert.Equal(12, noon.TempC);
        Assert.Equal(61, noon.Wmo);

        // Ночь сегодня (час 0) отсутствует в данных: берётся ближайшая точка 06:00
        // (температура 10 + 6/6 = 11°C, код чётного часа 61).
        var night = byKey[(0, 0)];
        Assert.Equal(11, night.TempC);
        Assert.Equal(61, night.Wmo);

        // Завтра утро: ровно час 6, температура 10 + 5 + 6/6 = 16°C.
        var tomorrowMorning = byKey[(1, 6)];
        Assert.Equal(16, tomorrowMorning.TempC);
        Assert.Equal(61, tomorrowMorning.Wmo);
    }

    [Fact]
    public async Task Disabled_weather_yields_no_detail_slots()
    {
        var log = new LogBuffer(500);
        var service = new WeatherService(CreateSettings(enabled: false), log,
            new StubHandler(_ => Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK))));

        Assert.True(await service.RefreshAsync(CancellationToken.None));
        Assert.Empty(service.DetailSlots);
        Assert.Equal("WX_DETAIL_BEGIN|0", Protocol.WeatherDetailsBegin(service.DetailSlots.Count));
    }

    [Fact]
    public async Task Failed_refresh_keeps_previous_slots()
    {
        var log = new LogBuffer(500);
        var calls = 0;
        var today = DateTime.Today;
        var handler = new StubHandler(_ =>
        {
            calls++;
            return Task.FromResult(calls == 1
                ? new HttpResponseMessage(HttpStatusCode.OK)
                {
                    Content = new StringContent(ForecastJson(today.Year, today.Month, today.Day), Encoding.UTF8, "application/json"),
                }
                : new HttpResponseMessage(HttpStatusCode.ServiceUnavailable));
        });

        var service = new WeatherService(CreateSettings(enabled: true), log, handler);
        Assert.True(await service.RefreshAsync(CancellationToken.None));
        Assert.Equal(8, service.DetailSlots.Count);

        Assert.False(await service.RefreshAsync(CancellationToken.None));
        Assert.Equal(8, service.DetailSlots.Count); // прежний прогноз сохранён
    }

    [Fact]
    public async Task Detail_slots_stale_until_fresh_data_of_today()
    {
        var log = new LogBuffer(500);
        var today = DateTime.Today;
        var handler = new StubHandler(_ => Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK)
        {
            Content = new StringContent(ForecastJson(today.Year, today.Month, today.Day), Encoding.UTF8, "application/json"),
        }));

        var service = new WeatherService(CreateSettings(enabled: true), log, handler);
        Assert.True(service.DetailSlotsStale); // данных ещё нет

        Assert.True(await service.RefreshAsync(CancellationToken.None));
        Assert.False(service.DetailSlotsStale); // часовой ряд начинается сегодня
    }

    [Fact]
    public async Task Disabled_weather_detail_slots_are_stale()
    {
        var log = new LogBuffer(500);
        var service = new WeatherService(CreateSettings(enabled: false), log,
            new StubHandler(_ => Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK))));

        Assert.True(await service.RefreshAsync(CancellationToken.None));
        Assert.True(service.DetailSlotsStale); // выключено — деталей нет и они «устарели»
    }

    /// <summary>
    /// Первый WX_DETAIL_REQ после старта хоста: стартовое фоновое обновление ещё идёт
    /// (gate занят), детальный запрос ждёт его завершения, перепроверяет кэш и отвечает
    /// слотами, не запуская дублирующий запрос к сети (регресс BEGIN|0).
    /// </summary>
    [Fact]
    public async Task Detail_request_waits_for_running_refresh_without_duplicate_request()
    {
        var log = new LogBuffer(500);
        var today = DateTime.Today;
        var requestCount = 0;
        var firstRequestStarted = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);

        // Задержанный фикстурный HTTP: первое обновление «висит в сети» и держит gate.
        var handler = new StubHandler(async (request, ct) =>
        {
            var n = Interlocked.Increment(ref requestCount);
            if (n == 1)
            {
                firstRequestStarted.TrySetResult();
                await Task.Delay(300, ct);
            }

            return new HttpResponseMessage(HttpStatusCode.OK)
            {
                Content = new StringContent(ForecastJson(today.Year, today.Month, today.Day), Encoding.UTF8, "application/json"),
            };
        });

        var service = new WeatherService(CreateSettings(enabled: true), log, handler);

        // Стартовое фоновое обновление (как в HostCore.StartAsync) занимает gate.
        var startup = service.RefreshAsync(CancellationToken.None);
        await firstRequestStarted.Task.WaitAsync(TimeSpan.FromSeconds(5));

        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(5));
        Assert.True(await service.EnsureDetailSlotsAsync(cts.Token));

        Assert.True(await startup);
        Assert.Equal(8, service.DetailSlots.Count);
        Assert.Equal(1, requestCount); // повторного запроса к сети не было
    }

    [Fact]
    public async Task Detail_slots_stale_uses_forecast_utc_offset_when_provided()
    {
        var log = new LogBuffer(500);

        // Точка прогноза на 11 часов впереди UTC: «сегодня» по точке определяется её
        // поясом (utc_offset_seconds), а не поясом хоста.
        var offset = TimeSpan.FromHours(11);
        var forecastToday = (DateTime.UtcNow + offset).Date;
        var handler = new StubHandler(_ => Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK)
        {
            Content = new StringContent(ForecastJson(forecastToday.Year, forecastToday.Month, forecastToday.Day,
                (int)offset.TotalSeconds), Encoding.UTF8, "application/json"),
        }));

        var service = new WeatherService(CreateSettings(enabled: true), log, handler);
        Assert.True(await service.RefreshAsync(CancellationToken.None));

        // Ряд начинается с сегодняшнего дня в поясе точки — детали свежие даже если
        // по поясу хоста это уже другой день (переход через полночь).
        Assert.False(service.DetailSlotsStale);
    }

    [Fact]
    public async Task Detail_slots_stale_when_base_day_not_today_in_forecast_zone()
    {
        var log = new LogBuffer(500);

        // Точка на 11 часов впереди UTC, но ряд начинается со «вчерашнего» дня по её
        // поясу — детали устарели, хост должен обновиться.
        var offset = TimeSpan.FromHours(11);
        var yesterdayInForecast = (DateTime.UtcNow + offset).Date.AddDays(-1);
        var handler = new StubHandler(_ => Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK)
        {
            Content = new StringContent(ForecastJson(yesterdayInForecast.Year, yesterdayInForecast.Month, yesterdayInForecast.Day,
                (int)offset.TotalSeconds), Encoding.UTF8, "application/json"),
        }));

        var service = new WeatherService(CreateSettings(enabled: true), log, handler);
        Assert.True(await service.RefreshAsync(CancellationToken.None));
        Assert.True(service.DetailSlotsStale);
    }
}
