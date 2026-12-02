using System.Net;
using System.Net.Http;
using System.Text;
using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Читатель статей: извлечение читаемого текста из HTML без скриптов, перенос строк,
/// постраничная выдача NEWS_TEXT_*, запасной вариант «кратко», защита от устаревших id
/// и от загрузки внутренних адресов (только публичные ссылки из лент).
/// </summary>
public class ArticleReaderTests
{
    private const string FeedUrl = "https://news.example.com/feed.xml";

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

    private static RssItem Item(
        string? link = null,
        string content = "",
        bool isSummary = false,
        string id = "0123456789abcdef0123456789abcdef") =>
        new(id, "Заголовок", "Источник", "10:00", link, content, isSummary);

    private static HttpResponseMessage HtmlResponse(string body) =>
        new(HttpStatusCode.OK)
        {
            Content = new StringContent(body, Encoding.UTF8, "text/html"),
        };

    [Fact]
    public void HtmlToText_strips_scripts_tags_and_decodes_entities()
    {
        var html = """
            <html><head><style>body { color: red }</style></head><body>
            <script>alert("x")</script>
            <h1>Заголовок</h1>
            <p>Первый&nbsp;абзац&nbsp;текста.</p>
            <p>Второй абзац.</p>
            <!-- комментарий -->
            <ul><li>Пункт один</li><li>Пункт два</li></ul>
            </body></html>
            """;

        var text = ArticleReader.HtmlToText(html);

        Assert.DoesNotContain("script", text, StringComparison.OrdinalIgnoreCase);
        Assert.DoesNotContain("alert", text, StringComparison.OrdinalIgnoreCase);
        Assert.DoesNotContain("color: red", text, StringComparison.OrdinalIgnoreCase);
        Assert.DoesNotContain("комментарий", text, StringComparison.OrdinalIgnoreCase);
        Assert.Contains("Заголовок", text);
        Assert.Contains("Первый абзац текста.", text);   // &nbsp; → пробел
        Assert.Contains("Второй абзац.", text);
        Assert.Contains("Пункт один", text);
    }

    [Fact]
    public void WrapText_limits_lines_and_splits_long_words()
    {
        var lines = ArticleReader.WrapText(string.Join("\n", Enumerable.Repeat("слово", 30)), 10);
        Assert.All(lines, line => Assert.True(line.Length <= 10));

        var longWord = ArticleReader.WrapText(new string('д', 25), 10);
        Assert.Equal(3, longWord.Count);
        Assert.Equal(10, longWord[0].Length);
    }

    [Fact]
    public async Task Full_feed_content_serves_pages_without_fetch()
    {
        var reader = new ArticleReader(new LogBuffer(500));
        var longText = string.Join("\n", Enumerable.Range(0, 25).Select(i => $"Строка {i:00}"));
        var item = Item(content: longText, isSummary: false);

        var page0 = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindFull, page0.Kind);
        Assert.Equal(3, page0.TotalPages); // 25 строк / 12
        Assert.Equal(12, page0.Lines.Count);

        var page1 = await reader.GetPageAsync(item.Id, item, 1, CancellationToken.None);
        Assert.Equal(12, page1.Lines.Count);
        Assert.Equal("Строка 12", page1.Lines[0]);

        var page2 = await reader.GetPageAsync(item.Id, item, 2, CancellationToken.None);
        Assert.Single(page2.Lines);
        Assert.Equal("Строка 24", page2.Lines[0]);
    }

    [Fact]
    public async Task Out_of_range_page_is_clamped_to_last()
    {
        var reader = new ArticleReader(new LogBuffer(500));
        var item = Item(content: string.Join("\n", Enumerable.Repeat("строка", 13)), isSummary: false);

        var page = await reader.GetPageAsync(item.Id, item, 99, CancellationToken.None);
        Assert.Equal(2, page.TotalPages);
        Assert.Equal(1, page.Page); // последняя страница
        Assert.Single(page.Lines);
    }

    [Fact]
    public async Task Summary_only_without_link_is_marked_summary()
    {
        var reader = new ArticleReader(new LogBuffer(500));
        var item = Item(content: "Подробности тестовой новости AmityLink.", isSummary: true);

        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindSummary, page.Kind);
        Assert.Equal(1, page.TotalPages);
        Assert.Equal("NEWS_TEXT_LINE|Подробности тестовой новости AmityLink.",
            Protocol.NewsTextLine(Assert.Single(page.Lines)));
    }

    [Fact]
    public async Task Html_feed_description_is_rendered_as_plain_text()
    {
        // Регрессия featuretest: описание ленты — CDATA с тегами <p>, а NEWS_TEXT_LINE
        // должен содержать чистый текст без тегов.
        var reader = new ArticleReader(new LogBuffer(500));
        var item = Item(content: "<p>Подробности тестовой новости AmityLink.</p>", isSummary: true);

        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindSummary, page.Kind);
        Assert.Contains("NEWS_TEXT_LINE|Подробности тестовой новости AmityLink.",
            page.Lines.Select(line => Protocol.NewsTextLine(line)));
        Assert.DoesNotContain(page.Lines, line => line.Contains("<p>"));
    }

    [Fact]
    public async Task Html_feed_full_content_is_rendered_as_plain_text()
    {
        var reader = new ArticleReader(new LogBuffer(500));
        var item = Item(
            content: "<p>Полный текст второй новости AmityLink.</p><p>Второй абзац.</p>",
            isSummary: false);

        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindFull, page.Kind);
        Assert.Contains("Полный текст второй новости AmityLink.", page.Lines);
        Assert.Contains("Второй абзац.", page.Lines);
        Assert.DoesNotContain(page.Lines, line => line.Contains("<p>"));
    }

    [Fact]
    public async Task Html_feed_content_with_scripts_and_entities_is_cleaned()
    {
        var reader = new ArticleReader(new LogBuffer(500));
        var item = Item(
            content: "<div><script>bad()</script><p>Первый&nbsp;абзац&nbsp;текста.</p></div>",
            isSummary: false);

        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindFull, page.Kind);
        Assert.Contains("Первый абзац текста.", page.Lines); // &nbsp; → пробел
        Assert.DoesNotContain(page.Lines, line => line.Contains("bad"));
    }

    [Fact]
    public async Task Empty_content_without_link_is_none()
    {
        var reader = new ArticleReader(new LogBuffer(500));
        var item = Item(content: string.Empty, isSummary: true);

        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindNone, page.Kind);
        Assert.Equal(0, page.TotalPages);
        Assert.Empty(page.Lines);
    }

    [Fact]
    public async Task Stale_id_yields_none_even_if_item_matches_other_id()
    {
        var reader = new ArticleReader(new LogBuffer(500));
        var item = Item(content: "Текст", isSummary: false);

        var page = await reader.GetPageAsync(new string('f', 32), item, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindNone, page.Kind);
        Assert.Equal(0, page.TotalPages);
    }

    [Fact]
    public async Task Unknown_item_is_none()
    {
        var reader = new ArticleReader(new LogBuffer(500));
        var page = await reader.GetPageAsync(new string('0', 32), null, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindNone, page.Kind);
        Assert.Equal(0, page.TotalPages);
    }

    [Fact]
    public async Task Summary_with_public_link_fetches_full_text()
    {
        var log = new LogBuffer(500);
        var fetched = new List<string>();
        var reader = new ArticleReader(log, new StubHandler(request =>
        {
            lock (fetched) fetched.Add(request.RequestUri!.ToString());
            return Task.FromResult(HtmlResponse("""
                <html><body><script>bad()</script>
                <p>Полный текст из сети.</p>
                <p>Второй абзац из сети.</p></body></html>
                """));
        }));

        var item = Item(link: "https://news.example.com/story/1", content: "Кратко.", isSummary: true);
        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);

        Assert.Equal(ArticleReader.KindFull, page.Kind);
        Assert.Equal(1, page.TotalPages);
        Assert.Contains(page.Lines, line => line == "Полный текст из сети.");
        Assert.Single(fetched);
        Assert.DoesNotContain("Кратко.", page.Lines);
    }

    [Fact]
    public async Task Internal_link_is_not_fetched_and_falls_back_to_summary()
    {
        var log = new LogBuffer(500);
        var fetched = new List<string>();
        var reader = new ArticleReader(log, new StubHandler(request =>
        {
            lock (fetched) fetched.Add(request.RequestUri!.ToString());
            return Task.FromResult(HtmlResponse("<p>Внутренний сервер.</p>"));
        }));

        var item = Item(link: "http://127.0.0.1:8080/admin", content: "Кратко.", isSummary: true);
        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);

        Assert.Equal(ArticleReader.KindSummary, page.Kind);
        Assert.Empty(fetched); // внутренний адрес не запрашивается
        Assert.Contains(page.Lines, line => line == "Кратко.");
    }

    [Fact]
    public async Task Redirect_to_internal_address_is_refused()
    {
        var log = new LogBuffer(500);
        var fetched = new List<string>();
        var reader = new ArticleReader(log, new StubHandler(request =>
        {
            lock (fetched) fetched.Add(request.RequestUri!.ToString());
            var response = new HttpResponseMessage(HttpStatusCode.Found);
            response.Headers.Location = new Uri("http://192.168.1.1/admin");
            return Task.FromResult(response);
        }));

        var item = Item(link: "https://news.example.com/redirect", content: "Кратко.", isSummary: true);
        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);

        Assert.Equal(ArticleReader.KindSummary, page.Kind);
        Assert.Single(fetched); // только первый запрос; редирект внутрь сети отклонён
    }

    [Fact]
    public async Task Http_error_falls_back_to_summary()
    {
        var log = new LogBuffer(500);
        var reader = new ArticleReader(log, new StubHandler(_ =>
            Task.FromResult(new HttpResponseMessage(HttpStatusCode.NotFound))));

        var item = Item(link: "https://news.example.com/missing", content: "Кратко.", isSummary: true);
        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindSummary, page.Kind);
        Assert.Contains("Кратко.", page.Lines);
    }

    [Fact]
    public async Task Oversized_body_is_refused()
    {
        var log = new LogBuffer(500);
        var reader = new ArticleReader(log, new StubHandler(_ =>
        {
            var response = new HttpResponseMessage(HttpStatusCode.OK);
            // Заголовок Content-Length сразу сообщает о размере больше лимита.
            var content = new ByteArrayContent(new byte[1024 * 1024]);
            content.Headers.ContentType = new System.Net.Http.Headers.MediaTypeHeaderValue("text/html");
            response.Content = content;
            return Task.FromResult(response);
        }));

        var item = Item(link: "https://news.example.com/big", content: "Кратко.", isSummary: true);
        var page = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);
        Assert.Equal(ArticleReader.KindSummary, page.Kind);
    }

    [Fact]
    public void Public_url_validation_rejects_internal_targets()
    {
        Assert.True(ArticleReader.IsPublicHttpUrl("https://news.example.com/story/1"));
        Assert.True(ArticleReader.IsPublicHttpUrl("http://93.184.216.34/story"));
        Assert.True(ArticleReader.IsPublicHttpUrl("http://news.example.com:8080/story"));

        Assert.False(ArticleReader.IsPublicHttpUrl("http://localhost/x"));
        Assert.False(ArticleReader.IsPublicHttpUrl("http://router.local/x"));
        Assert.False(ArticleReader.IsPublicHttpUrl("http://127.0.0.1/x"));
        Assert.False(ArticleReader.IsPublicHttpUrl("http://10.0.0.5/x"));
        Assert.False(ArticleReader.IsPublicHttpUrl("http://172.16.4.4/x"));
        Assert.False(ArticleReader.IsPublicHttpUrl("http://192.168.1.1/x"));
        Assert.False(ArticleReader.IsPublicHttpUrl("http://169.254.1.1/x"));
        Assert.False(ArticleReader.IsPublicHttpUrl("ftp://news.example.com/x"));
        Assert.False(ArticleReader.IsPublicHttpUrl("file:///etc/passwd"));
        Assert.False(ArticleReader.IsPublicHttpUrl("http://intranet/x")); // одно имя — внутреннее
        Assert.False(ArticleReader.IsPublicHttpUrl("not a url"));
        // Не веб-порт и учётные данные в адресе — отклоняются.
        Assert.False(ArticleReader.IsPublicHttpUrl("http://news.example.com:22/x"));
        Assert.False(ArticleReader.IsPublicHttpUrl("http://news.example.com:8443:extra"));
        Assert.False(ArticleReader.IsPublicHttpUrl("http://user:pass@news.example.com/x"));
    }

    [Fact]
    public async Task Fetch_results_are_cached_by_id()
    {
        var log = new LogBuffer(500);
        var fetched = new List<string>();
        var reader = new ArticleReader(log, new StubHandler(request =>
        {
            lock (fetched) fetched.Add(request.RequestUri!.ToString());
            return Task.FromResult(HtmlResponse("<p>Один запрос.</p>"));
        }));

        var item = Item(link: "https://news.example.com/cached", content: "Кратко.", isSummary: true);
        _ = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);
        _ = await reader.GetPageAsync(item.Id, item, 0, CancellationToken.None);

        Assert.Single(fetched); // вторая страница из кэша, без нового запроса
    }
}
