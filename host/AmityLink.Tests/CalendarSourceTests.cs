using System.Net;
using System.Net.Http;
using System.Text;
using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Интеграционные тесты CalendarSource: многострочный список адресов, фоновая загрузка,
/// сохранение последнего удачного снимка при ошибке, отсутствие URL в журнале.
/// </summary>
public class CalendarSourceTests
{
    private const string Moscow = "Europe/Moscow";
    private const string UrlOne = "https://calendar.example.com/private/one.ics";
    private const string UrlTwo = "https://calendar.example.com/private/two.ics";

    private sealed class StubHandler : HttpMessageHandler
    {
        private readonly Func<HttpRequestMessage, HttpResponseMessage> _responder;

        public StubHandler(Func<HttpRequestMessage, HttpResponseMessage> responder) => _responder = responder;

        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
            => Task.FromResult(_responder(request));
    }

    private static CalendarSource CreateSource(LogBuffer log, Func<HttpRequestMessage, HttpResponseMessage> responder)
        => new(log, new StubHandler(responder), Moscow);

    private static HttpResponseMessage OkResponse(string ics)
        => new(HttpStatusCode.OK) { Content = new StringContent(ics, Encoding.UTF8) };

    private static string Fixture()
        => File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "Fixtures", "GoogleSample.ics"));

    [Fact]
    public void SetIcsUrl_accepts_multiline_and_rejects_invalid_lines()
    {
        var log = new LogBuffer(500);
        var source = new CalendarSource(log);

        Assert.True(source.SetIcsUrl(UrlOne + "\r\n" + UrlTwo));
        Assert.Equal(2, source.IcsUrlCount);
        Assert.Equal(UrlOne, source.IcsUrl);

        // Некорректные адреса не меняют список.
        Assert.False(source.SetIcsUrl("не-адрес\nftp://x"));
        Assert.Equal(2, source.IcsUrlCount);

        // Один адрес — прежнее поведение.
        Assert.True(source.SetIcsUrl(UrlOne));
        Assert.Equal(1, source.IcsUrlCount);
        Assert.Equal(UrlOne, source.IcsUrl);

        // Пустой список выключает внешние календари.
        Assert.True(source.SetIcsUrl(string.Empty));
        Assert.Equal(0, source.IcsUrlCount);
        Assert.Equal(string.Empty, source.IcsUrl);
    }

    [Fact]
    public void SetIcsUrls_dedups_duplicate_addresses()
    {
        var log = new LogBuffer(500);
        var source = new CalendarSource(log);

        Assert.True(source.SetIcsUrls(new[] { UrlOne, UrlOne, UrlTwo }));
        Assert.Equal(2, source.IcsUrlCount);
    }

    [Fact]
    public async Task Refresh_loads_fixture_and_ForMonth_serves_it()
    {
        var log = new LogBuffer(500);
        var source = CreateSource(log, _ => OkResponse(Fixture()));
        source.SetIcsUrl(UrlOne);

        Assert.True(await source.RefreshRemoteAsync(CancellationToken.None));
        Assert.NotNull(source.LastSync);
        Assert.Contains("загружено", source.RemoteStatus);
        var status = Assert.Single(source.SourceStatuses);
        Assert.Contains("загружено", status.Status);

        var events = source.ForMonth(2026, 12);
        Assert.Contains(events, e => e.Day == 4 && e.Text == "Одновременное A");
        Assert.Contains(events, e => e.Day == 4 && e.Text == "Одновременное B");
        Assert.Equal(2, events.Count(e => e.Day == 4));
        Assert.Contains(events, e => e.Day == 7 && e.Text == "UTC вечер");
        Assert.Contains(events, e => e.Day == 31 && e.Text == "Последнее число");
    }

    [Fact]
    public async Task Failure_keeps_last_good_snapshot_and_url_is_not_logged()
    {
        var log = new LogBuffer(500);
        var calls = 0;
        var source = CreateSource(log, _ =>
        {
            calls++;
            return calls == 1 ? OkResponse(Fixture()) : new HttpResponseMessage(HttpStatusCode.InternalServerError);
        });
        source.SetIcsUrl(UrlOne);

        Assert.True(await source.RefreshRemoteAsync(CancellationToken.None));
        Assert.False(await source.RefreshRemoteAsync(CancellationToken.None));
        Assert.False(await source.RefreshRemoteAsync(CancellationToken.None));

        // Прежний удачный снимок сохранился.
        var events = source.ForMonth(2026, 12);
        Assert.Contains(events, e => e.Text == "Ежегодная");

        Assert.Contains("ошибка", Assert.Single(source.SourceStatuses).Status);
        Assert.Contains("ошибок: 1", source.RemoteStatus);

        // URL и токены в журнал не попадают.
        var joined = string.Join("\n", log.Snapshot().Select(e => e.Text));
        Assert.DoesNotContain("calendar.example.com", joined, StringComparison.OrdinalIgnoreCase);
    }

    [Fact]
    public async Task One_failing_source_does_not_break_others()
    {
        var log = new LogBuffer(500);
        var source = CreateSource(log, req =>
        {
            if (req.RequestUri!.ToString().Contains("two", StringComparison.OrdinalIgnoreCase))
            {
                return new HttpResponseMessage(HttpStatusCode.Forbidden);
            }

            return OkResponse(Fixture());
        });
        source.SetIcsUrls(new[] { UrlOne, UrlTwo });

        Assert.True(await source.RefreshRemoteAsync(CancellationToken.None));
        Assert.Equal(2, source.SourceStatuses.Count);
        Assert.Contains("загружено: 1", source.RemoteStatus);
        Assert.Contains("ошибок: 1", source.RemoteStatus);

        var events = source.ForMonth(2026, 12);
        Assert.Contains(events, e => e.Text == "Ежегодная");
    }

    [Fact]
    public async Task ForMonth_outside_horizon_expands_recurrence()
    {
        var log = new LogBuffer(500);
        var source = CreateSource(log, _ => OkResponse(Fixture()));
        source.SetIcsUrl(UrlOne);
        await source.RefreshRemoteAsync(CancellationToken.None);

        // 2029 — за пределами материализованного горизонта (текущий месяц ± 12).
        var events = source.ForMonth(2029, 12);
        Assert.Contains(events, e => e.Day == 25 && e.Text == "Ежегодная");
        Assert.Contains(events, e => e.Day == 31 && e.Text == "Последнее число");
        Assert.DoesNotContain(events, e => e.Text == "Ежедневная серия");
    }

    [Fact]
    public async Task Replacing_urls_keeps_old_snapshot_only_for_the_same_url()
    {
        var log = new LogBuffer(500);
        var source = CreateSource(log, req =>
            req.RequestUri!.ToString().Contains("one", StringComparison.OrdinalIgnoreCase)
                ? OkResponse(Fixture())
                : OkResponse("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//EN\r\nEND:VCALENDAR\r\n"));
        source.SetIcsUrl(UrlOne);
        await source.RefreshRemoteAsync(CancellationToken.None);

        // Тот же адрес плюс новый: прежний снимок не сбрасывается до повторной загрузки.
        source.SetIcsUrls(new[] { UrlOne, UrlTwo });
        Assert.Equal(2, source.IcsUrlCount);
        Assert.Contains("адреса сохранены", source.RemoteStatus);

        Assert.True(await source.RefreshRemoteAsync(CancellationToken.None));
        var events = source.ForMonth(2026, 12);
        Assert.Contains(events, e => e.Text == "Ежегодная");
    }

    [Fact]
    public async Task Local_events_merge_with_remote_and_sort_by_time()
    {
        var log = new LogBuffer(500);
        var source = CreateSource(log, _ => OkResponse(Fixture()));
        source.SetLocalEvents(new[]
        {
            new CalendarEventDefinition { Year = 2026, Month = 12, Day = 4, Text = "Локальное событие" },
        });
        source.SetIcsUrl(UrlOne);
        await source.RefreshRemoteAsync(CancellationToken.None);

        var events = source.ForMonth(2026, 12);
        var day4 = events.Where(e => e.Day == 4).ToList();

        // Локальное (без времени) идёт раньше удалённых того же дня.
        Assert.Equal("Локальное событие", day4[0].Text);
        Assert.False(day4[0].Remote);
        Assert.Equal(2, day4.Count(e => e.Remote));
    }

    [Fact]
    public async Task Concurrent_refresh_is_serialized_by_gate()
    {
        var log = new LogBuffer(500);
        var release = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var entered = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var source = CreateSource(log, _ =>
        {
            entered.TrySetResult();
            release.Task.Wait();
            return OkResponse(Fixture());
        });
        source.SetIcsUrl(UrlOne);

        // Первая загрузка выполняется на отдельной рабочей нити: обработчик-заглушка
        // блокируется в Wait() внутри SendAsync, и этот вызов выполняется синхронно на
        // вызывающей нити HttpClient — иначе застряла бы сама нить теста.
        var first = Task.Run(async () => await source.RefreshRemoteAsync(CancellationToken.None));

        // Ждём, пока первая попытка гарантированно окажется внутри gate (обработчик
        // вызывается только владельцем gate), а не ещё в разгоне: иначе вторая попытка
        // сама может занять gate и зависнуть на release.
        await entered.Task.WaitAsync(TimeSpan.FromSeconds(10));

        // Вторая попытка, пока первая висит в gate, отбрасывается сразу.
        Assert.False(await source.RefreshRemoteAsync(CancellationToken.None));

        release.SetResult();
        Assert.True(await first);
    }

    [Fact]
    public async Task RefreshRemoteIfStale_respects_min_interval()
    {
        var log = new LogBuffer(500);
        var calls = 0;
        var source = CreateSource(log, _ =>
        {
            calls++;
            return OkResponse(Fixture());
        });
        source.SetIcsUrl(UrlOne);

        Assert.True(await source.RefreshRemoteIfStaleAsync(TimeSpan.FromSeconds(60), CancellationToken.None));
        Assert.Equal(1, calls);
        Assert.False(await source.RefreshRemoteIfStaleAsync(TimeSpan.FromSeconds(60), CancellationToken.None));
        Assert.Equal(1, calls);
    }
}
