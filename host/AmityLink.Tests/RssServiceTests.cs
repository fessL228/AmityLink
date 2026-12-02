using System.Globalization;
using System.IO.Compression;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Net.Sockets;
using System.Text;
using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Фокусные тесты приёма новостей: распаковка gzip, кодировки (UTF-16 BOM, windows-1251
/// из декларации XML), честный статус при ошибках, сохранение прежних новостей и
/// непотерянное ручное «Обновить» во время фоновой попытки.
/// </summary>
public class RssServiceTests
{
    private const string FeedA = "https://news.example.com/a.xml";
    private const string FeedB = "https://news.example.com/b.xml";

    private const string RssSample = """
        <?xml version="1.0" encoding="utf-8"?>
        <rss version="2.0">
          <channel>
            <title>Тестовый канал</title>
            <item><title>Первая новость</title><pubDate>Mon, 01 Dec 2026 10:00:00 +0300</pubDate></item>
            <item><title>Вторая новость</title><pubDate>Tue, 02 Dec 2026 11:00:00 +0300</pubDate></item>
          </channel>
        </rss>
        """;

    static RssServiceTests()
    {
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
    }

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

    private static SettingsStore CreateSettings(params string[] feeds)
    {
        var path = Path.Combine(Path.GetTempPath(), "amity-rss-test-" + Guid.NewGuid().ToString("N") + ".json");
        var store = new SettingsStore(path);
        store.Load();
        store.Current.Rss.Feeds.Clear();
        store.Current.Rss.Feeds.AddRange(feeds);
        return store;
    }

    private static HttpResponseMessage OkResponse(string body)
        => new(HttpStatusCode.OK) { Content = new StringContent(body, Encoding.UTF8, "application/xml") };

    private static HttpResponseMessage RawResponse(byte[] bytes, string contentType, string? contentEncoding = null)
    {
        var content = new ByteArrayContent(bytes);
        content.Headers.ContentType = MediaTypeHeaderValue.Parse(contentType);
        if (contentEncoding != null)
        {
            content.Headers.ContentEncoding.Add(contentEncoding);
        }

        return new HttpResponseMessage(HttpStatusCode.OK) { Content = content };
    }

    private static byte[] GzipBytes(byte[] data)
    {
        using var output = new MemoryStream();
        using (var gzip = new GZipStream(output, CompressionMode.Compress, leaveOpen: true))
        {
            gzip.Write(data, 0, data.Length);
        }

        return output.ToArray();
    }

    [Fact]
    public async Task Gzip_response_is_decompressed_and_parsed()
    {
        // Реальный HttpClientHandler распаковывает gzip; проверяем через локальный сервер.
        // UseProxy=false — чтобы окружение с прокси не влияло на адрес 127.0.0.1.
        var body = GzipBytes(Encoding.UTF8.GetBytes(RssSample));
        var (url, server) = StartGzipServer(body);
        try
        {
            var log = new LogBuffer(500);
            var handler = new HttpClientHandler
            {
                AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate,
                UseProxy = false,
            };
            var service = new RssService(CreateSettings(url), log, handler);

            Assert.True(await service.RefreshAsync(CancellationToken.None), "status: " + service.StatusText + " | log: " + string.Join(" / ", log.Snapshot().Select(e => e.Text)));
            Assert.Equal(2, service.Items.Count);
            Assert.Contains("новостей: 2", service.StatusText);
        }
        finally
        {
            await server;
        }
    }

    /// <summary>Однокомнатная HTTP-заглушка: отдаёт сжатый gzip ответ ровно один раз.</summary>
    private static (string Url, Task Server) StartGzipServer(byte[] gzipBody)
    {
        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        var port = ((IPEndPoint)listener.LocalEndpoint).Port;
        var server = Task.Run(async () =>
        {
            try
            {
                using var client = await listener.AcceptTcpClientAsync();
                await using var stream = client.GetStream();

                // Прочитать запрос до конца заголовков, чтобы клиент не сбросил соединение.
                var buffer = new byte[4096];
                var total = 0;
                while (total < buffer.Length)
                {
                    var n = await stream.ReadAsync(buffer.AsMemory(total, buffer.Length - total));
                    if (n <= 0) break;
                    total += n;
                    if (total >= 4 && Encoding.ASCII.GetString(buffer, total - 4, 4) == "\r\n\r\n") break;
                }

                var date = DateTime.UtcNow.ToString("R", CultureInfo.InvariantCulture);
                var header = $"HTTP/1.1 200 OK\r\nDate: {date}\r\nContent-Type: application/xml\r\n" +
                             $"Content-Encoding: gzip\r\nContent-Length: {gzipBody.Length}\r\n" +
                             "Connection: close\r\n\r\n";
                await stream.WriteAsync(Encoding.ASCII.GetBytes(header));
                await stream.WriteAsync(gzipBody);
                await stream.FlushAsync();
            }
            finally
            {
                listener.Stop();
            }
        });

        return ($"http://127.0.0.1:{port}/feed.xml", server);
    }

    [Fact]
    public async Task Utf16_feed_with_bom_is_parsed()
    {
        var log = new LogBuffer(500);
        var bytes = Encoding.Unicode.GetPreamble()
            .Concat(Encoding.Unicode.GetBytes(RssSample))
            .ToArray();
        var service = new RssService(
            CreateSettings(FeedA),
            log,
            new StubHandler(_ => Task.FromResult(RawResponse(bytes, "text/xml"))));

        Assert.True(await service.RefreshAsync(CancellationToken.None));
        Assert.Equal(2, service.Items.Count);
    }

    [Fact]
    public async Task Cp1251_feed_from_xml_declaration_is_decoded()
    {
        var log = new LogBuffer(500);
        var xml = """
            <?xml version="1.0" encoding="windows-1251"?>
            <rss version="2.0">
              <channel>
                <title>Новости</title>
                <item><title>Привет, мир!</title><pubDate>Mon, 01 Dec 2026 10:00:00 +0300</pubDate></item>
              </channel>
            </rss>
            """;
        var bytes = Encoding.GetEncoding(1251).GetBytes(xml);
        var service = new RssService(
            CreateSettings(FeedA),
            log,
            new StubHandler(_ => Task.FromResult(RawResponse(bytes, "application/xml"))));

        Assert.True(await service.RefreshAsync(CancellationToken.None));
        var item = Assert.Single(service.Items);
        Assert.Equal("Привет, мир!", item.Title);
    }

    [Fact]
    public async Task Http_error_is_reported_in_status_instead_of_silent_zero()
    {
        var log = new LogBuffer(500);
        var service = new RssService(
            CreateSettings(FeedA),
            log,
            new StubHandler(_ => Task.FromResult(new HttpResponseMessage(HttpStatusCode.Forbidden))));

        Assert.False(await service.RefreshAsync(CancellationToken.None));
        Assert.Empty(service.Items);
        Assert.Contains("ошибка обновления RSS", service.StatusText);
        Assert.Contains("HTTP 403", service.StatusText);
    }

    [Fact]
    public async Task Empty_feed_is_reported_in_status()
    {
        var log = new LogBuffer(500);
        var empty = """<?xml version="1.0" encoding="utf-8"?><rss version="2.0"><channel><title>Пусто</title></channel></rss>""";
        var service = new RssService(
            CreateSettings(FeedA),
            log,
            new StubHandler(_ => Task.FromResult(OkResponse(empty))));

        Assert.False(await service.RefreshAsync(CancellationToken.None));
        Assert.Empty(service.Items);
        Assert.Contains("в ленте нет новостей", service.StatusText);
    }

    [Fact]
    public async Task Full_failure_keeps_previous_items_and_stays_visible()
    {
        var log = new LogBuffer(500);
        var calls = 0;
        var service = new RssService(CreateSettings(FeedA), log, new StubHandler(_ =>
        {
            calls++;
            return Task.FromResult(calls == 1
                ? OkResponse(RssSample)
                : new HttpResponseMessage(HttpStatusCode.InternalServerError));
        }));

        Assert.True(await service.RefreshAsync(CancellationToken.None));
        Assert.Equal(2, service.Items.Count);

        Assert.False(await service.RefreshAsync(CancellationToken.None));
        Assert.Equal(2, service.Items.Count); // прежние новости сохранились
        Assert.Contains("показаны прошлые новости", service.StatusText);
    }

    [Fact]
    public async Task Partial_failure_reports_error_count_in_status()
    {
        var log = new LogBuffer(500);
        var service = new RssService(CreateSettings(FeedA, FeedB), log, new StubHandler(request =>
        {
            var url = request.RequestUri!.ToString();
            return Task.FromResult(url == FeedB
                ? OkResponse(RssSample)
                : new HttpResponseMessage(HttpStatusCode.NotFound));
        }));

        Assert.True(await service.RefreshAsync(CancellationToken.None));
        Assert.Equal(2, service.Items.Count);
        Assert.Contains("ошибок: 1", service.StatusText);
    }

    [Fact]
    public async Task Manual_refresh_is_not_lost_when_background_refresh_is_in_flight()
    {
        var log = new LogBuffer(500);
        var requested = new List<string>();
        var gotFirst = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
        var releaseFirst = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);

        var handler = new StubHandler(async (request, cancellationToken) =>
        {
            var url = request.RequestUri!.ToString();
            lock (requested) requested.Add(url);
            if (url == FeedA)
            {
                gotFirst.TrySetResult(true);
                await releaseFirst.Task.WaitAsync(cancellationToken);
            }

            return OkResponse(RssSample);
        });

        var store = CreateSettings(FeedA);
        var service = new RssService(store, log, handler);

        // Фоновая попытка уже идёт (таймер или подключение планшета).
        var background = service.RefreshAsync(CancellationToken.None);
        await gotFirst.Task.WaitAsync(TimeSpan.FromSeconds(10));

        // Пользователь сохранил другую ленту и нажал «Обновить» в этот момент.
        store.Current.Rss.Feeds.Clear();
        store.Current.Rss.Feeds.Add(FeedB);
        var manual = service.RefreshAsync(CancellationToken.None);

        releaseFirst.TrySetResult(true);
        Assert.True(await background);
        Assert.True(await manual);

        lock (requested) Assert.Contains(FeedB, requested);
    }
}
