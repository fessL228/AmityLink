using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Xml;
using System.Xml.Linq;

namespace AmityLink.Host;

/// <summary>Одна новость для экрана планшета.</summary>
public sealed class RssItem
{
    public RssItem(string id, string title, string source, string hhmm, string? link, string content, bool contentIsSummary)
    {
        Id = id;
        Title = title;
        Source = source;
        Hhmm = hhmm;
        Link = link;
        Content = content;
        ContentIsSummary = contentIsSummary;
    }

    /// <summary>Стабильный идентификатор новости: 32 символа нижнего регистра hex (NEWS_REF/NEWS_OPEN).</summary>
    public string Id { get; }

    public string Title { get; }

    public string Source { get; }

    /// <summary>Время публикации ЧЧ:ММ (локальное); пусто — время неизвестно.</summary>
    public string Hhmm { get; }

    /// <summary>Публичный адрес статьи из ленты (link); null — ссылки нет.</summary>
    public string? Link { get; }

    /// <summary>
    /// Текст статьи: полное содержимое ленты (content:encoded / Atom content) либо,
    /// если полного нет, описание/краткое содержание. Может содержать HTML-разметку.
    /// </summary>
    public string Content { get; }

    /// <summary>true — Content содержит только описание/краткое содержание, не полный текст.</summary>
    public bool ContentIsSummary { get; }
}

/// <summary>
/// Новости из выбранных пользователем RSS-лент. Запросы ограничены числом лент
/// (не более 8), таймаутом и параллелизмом; результат кэшируется и обновляется
/// не чаще заданного интервала. Хост рассылает NEWS_BEGIN … NEWS_END клиентам 102+.
/// </summary>
public sealed class RssService
{
    public const int MaxItems = 6;

    /// <summary>Пауза автоматического повтора после полного сбоя загрузки (вместо 15 минут).</summary>
    private static readonly TimeSpan FailureBackoff = TimeSpan.FromSeconds(60);

    static RssService()
    {
        // Кодовые страницы (windows-1251, koi8-r) нужны для декодирования лент
        // по кодировке из декларации XML.
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
    }

    private readonly SettingsStore _settings;
    private readonly LogBuffer _log;
    private readonly HttpClient _http;
    private readonly SemaphoreSlim _refreshGate = new(1, 1);
    private readonly SemaphoreSlim _fetchSlots = new(4, 4);
    private readonly object _gate = new();
    private DateTime _lastSuccessUtc = DateTime.MinValue;
    private DateTime _lastFailedUtc = DateTime.MinValue;
    private bool _fetchInFlight;
    private List<RssItem> _items = new();
    private string _status = "новости выключены";

    public RssService(SettingsStore settings, LogBuffer log)
        : this(settings, log, null)
    {
    }

    /// <summary>Внутренний конструктор для тестов: свой обработчик HTTP.</summary>
    internal RssService(SettingsStore settings, LogBuffer log, HttpMessageHandler? handler)
    {
        _settings = settings;
        _log = log;
        _http = new HttpClient(handler ?? new HttpClientHandler
        {
            // Часть серверов отдаёт gzip/deflate даже без запроса Accept-Encoding:
            // без распаковки тело не разбирается и лента молча даёт ноль новостей.
            AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate,
        })
        {
            Timeout = TimeSpan.FromSeconds(15),
        };
        _http.DefaultRequestHeaders.UserAgent.ParseAdd("AmityLink/1.0");
    }

    /// <summary>Новости изменились: нужно переслать NEWS_* клиентам расширений.</summary>
    public event Action? Changed;

    public string StatusText
    {
        get
        {
            lock (_gate) return _status;
        }
    }

    public IReadOnlyList<RssItem> Items
    {
        get
        {
            lock (_gate) return _items.ToArray();
        }
    }

    /// <summary>
    /// Обновляет новости, если с прошлой успешной попытки прошло не меньше minInterval;
    /// после полного сбоя повтор разрешён уже через FailureBackoff. Идущая попытка не
    /// накапливает очередь.
    /// </summary>
    public Task<bool> RefreshIfStaleAsync(TimeSpan minInterval, CancellationToken cancellationToken)
    {
        lock (_gate)
        {
            var now = DateTime.UtcNow;
            if (_fetchInFlight) return Task.FromResult(false);
            if (now - _lastFailedUtc < FailureBackoff) return Task.FromResult(false);
            if (now - _lastSuccessUtc < minInterval) return Task.FromResult(false);
        }

        return RefreshAsync(cancellationToken);
    }

    /// <summary>
    /// Принудительно обновляет новости. Ждёт завершения текущего обновления, чтобы
    /// ручная кнопка «Обновить» не терялась, когда фоновая попытка уже идёт.
    /// Возвращает true, если удачно загружена хотя бы одна лента.
    /// </summary>
    public async Task<bool> RefreshAsync(CancellationToken cancellationToken)
    {
        var gateAcquired = false;
        var anyOk = false;
        var fullFailure = false;
        try
        {
            await _refreshGate.WaitAsync(cancellationToken).ConfigureAwait(false);
            gateAcquired = true;

            var feeds = _settings.Current.Rss.Feeds;
            if (feeds.Count == 0)
            {
                SetItems(new List<RssItem>(), "новости выключены: добавьте RSS-ленты в настройках");
                anyOk = true;
                return true;
            }

            MarkAttemptStarted();

            var tasks = feeds.Select(feed => FetchFeedAsync(feed, cancellationToken)).ToArray();
            var results = await Task.WhenAll(tasks).ConfigureAwait(false);

            var parsed = new List<(DateTimeOffset? Published, RssItem Item)>();
            var failed = 0;
            var errors = new List<string>();
            for (var i = 0; i < results.Length; i++)
            {
                var outcome = results[i];
                if (outcome.Items == null)
                {
                    failed++;
                    if (!string.IsNullOrEmpty(outcome.Error)) errors.Add(outcome.Error!);
                    continue;
                }

                parsed.AddRange(outcome.Items);
            }

            parsed.Sort(CompareEntries);
            var items = parsed.Take(MaxItems).Select(entry => entry.Item).ToList();

            lock (_gate)
            {
                if (items.Count == 0 && failed == feeds.Count && _items.Count > 0)
                {
                    // сеть недоступна: показываем прошлые новости
                    _status = "ошибка обновления RSS: показаны прошлые новости";
                    _log.Add("СИСТЕМА", "RSS: все ленты недоступны, показаны прошлые новости");
                    fullFailure = true;
                    Changed?.Invoke();
                    return false;
                }

                _items = items;
                _status = BuildStatus(feeds.Count, items.Count, failed, errors);
                fullFailure = failed == feeds.Count;
                anyOk = failed < feeds.Count;
                Changed?.Invoke();
                return failed < feeds.Count;
            }
        }
        catch (OperationCanceledException)
        {
            fullFailure = true;
            return false;
        }
        catch (Exception ex)
        {
            fullFailure = true;
            SetStatus("ошибка RSS: " + ex.Message);
            _log.Add("СИСТЕМА", "RSS: " + ex.Message);
            return false;
        }
        finally
        {
            MarkAttemptFinished(anyOk, fullFailure);
            if (gateAcquired) _refreshGate.Release();
        }
    }

    private void MarkAttemptStarted()
    {
        lock (_gate) _fetchInFlight = true;
    }

    private void MarkAttemptFinished(bool anyOk, bool fullFailure)
    {
        var now = DateTime.UtcNow;
        lock (_gate)
        {
            _fetchInFlight = false;
            if (anyOk) _lastSuccessUtc = now;
            if (fullFailure) _lastFailedUtc = now;
        }
    }

    /// <summary>
    /// Статус для окна хоста. Полный сбой без прежних новостей — короткая причина
    /// вместо молчаливого «новостей: 0»; частичный сбой — число ошибок.
    /// </summary>
    private static string BuildStatus(int feedCount, int itemCount, int failed, List<string> errors)
    {
        if (failed == feedCount)
        {
            var reasons = errors
                .Where(error => !string.IsNullOrWhiteSpace(error))
                .Distinct()
                .Select(ShortError)
                .Take(2);
            var detail = string.Join("; ", reasons);
            return "ошибка обновления RSS: " + (detail.Length == 0 ? "ленты недоступны" : detail);
        }

        var parts = new List<string>
        {
            string.Format(CultureInfo.InvariantCulture, "лент: {0}, новостей: {1}", feedCount, itemCount),
        };
        if (failed > 0)
        {
            parts.Add(string.Format(CultureInfo.InvariantCulture, "ошибок: {0}", failed));
        }

        parts.Add("обновлено " + DateTime.Now.ToString("HH:mm", CultureInfo.InvariantCulture));
        return string.Join(", ", parts);
    }

    private static string ShortError(string message)
    {
        var text = (message ?? string.Empty).Split('\n')[0].Trim();
        return text.Length <= 60 ? text : text[..60];
    }

    private static int CompareEntries((DateTimeOffset? Published, RssItem Item) left, (DateTimeOffset? Published, RssItem Item) right)
    {
        if (left.Published.HasValue && right.Published.HasValue)
        {
            var byDate = right.Published.Value.CompareTo(left.Published.Value);
            if (byDate != 0) return byDate;
        }
        else if (left.Published.HasValue)
        {
            return -1;
        }
        else if (right.Published.HasValue)
        {
            return 1;
        }

        return string.Compare(left.Item.Title, right.Item.Title, StringComparison.CurrentCulture);
    }

    /// <summary>Результат загрузки одной ленты: элементы либо короткая причина (без URL).</summary>
    private sealed class FeedOutcome
    {
        public List<(DateTimeOffset? Published, RssItem Item)>? Items;
        public string? Error;
    }

    /// <summary>Скачивает и разбирает одну ленту. Items == null — лента недоступна или пуста.</summary>
    private async Task<FeedOutcome> FetchFeedAsync(string url, CancellationToken cancellationToken)
    {
        await _fetchSlots.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            using var response = await _http.GetAsync(url, cancellationToken).ConfigureAwait(false);
            if (!response.IsSuccessStatusCode)
            {
                _log.Add("СИСТЕМА", $"RSS {url}: HTTP {(int)response.StatusCode}");
                return new FeedOutcome { Error = $"HTTP {(int)response.StatusCode}" };
            }

            var bytes = await response.Content.ReadAsByteArrayAsync(cancellationToken).ConfigureAwait(false);
            var text = DecodeText(bytes);
            var parsed = ParseFeed(text, url);
            if (parsed.Count == 0)
            {
                _log.Add("СИСТЕМА", $"RSS {url}: в ответе нет новостей (не XML или пустая лента)");
                return new FeedOutcome { Error = "в ленте нет новостей" };
            }

            return new FeedOutcome { Items = parsed };
        }
        catch (OperationCanceledException)
        {
            return new FeedOutcome { Error = "загрузка отменена" };
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", $"RSS {url}: {ex.Message}");
            return new FeedOutcome { Error = ShortError(ex.Message) };
        }
        finally
        {
            _fetchSlots.Release();
        }
    }

    /// <summary>Разбирает RSS 2.0 или Atom. XML-сущности и DTD запрещены.</summary>
    public static List<(DateTimeOffset? Published, RssItem Item)> ParseFeed(string xml) => ParseFeed(xml, null);

    /// <summary>
    /// Разбирает RSS 2.0 или Atom. feedUrl участвует в стабильном идентификаторе новости:
    /// одна и та же новость из разных лент получает разные id.
    /// </summary>
    public static List<(DateTimeOffset? Published, RssItem Item)> ParseFeed(string xml, string? feedUrl)
    {
        var result = new List<(DateTimeOffset? Published, RssItem Item)>();

        XDocument doc;
        try
        {
            var readerSettings = new XmlReaderSettings
            {
                DtdProcessing = DtdProcessing.Prohibit,
                XmlResolver = null,
            };
            using var reader = XmlReader.Create(new StringReader(xml), readerSettings);
            doc = XDocument.Load(reader);
        }
        catch (XmlException)
        {
            return result;
        }

        var root = doc.Root;
        if (root == null) return result;

        if (root.Name.LocalName.Equals("rss", StringComparison.OrdinalIgnoreCase))
        {
            ParseRss(root, feedUrl, result);
        }
        else if (root.Name.LocalName.Equals("feed", StringComparison.OrdinalIgnoreCase))
        {
            ParseAtom(root, feedUrl, result);
        }

        return result;
    }

    private static void ParseRss(XElement root, string? feedUrl, List<(DateTimeOffset? Published, RssItem Item)> result)
    {
        var channel = LocalFirst(root, "channel");
        var channelTitle = LocalFirst(channel, "title")?.Value?.Trim() ?? string.Empty;

        foreach (var item in LocalElements(channel, "item"))
        {
            var title = LocalFirst(item, "title")?.Value?.Trim() ?? string.Empty;
            if (title.Length == 0) continue;

            var pubDate = LocalFirst(item, "pubDate")?.Value?.Trim();
            var dcDate = LocalFirst(item, "date")?.Value?.Trim();
            var published = ParseDate(pubDate) ?? ParseDate(dcDate);

            var source = LocalFirst(item, "source")?.Value?.Trim();
            if (string.IsNullOrEmpty(source))
            {
                source = channelTitle;
            }

            var link = LocalFirst(item, "link")?.Value?.Trim();
            if (string.IsNullOrEmpty(link)) link = null;

            // content:encoded — полный текст статьи; иначе описание (краткое).
            var full = LocalFirst(item, "encoded")?.Value;
            var isSummary = string.IsNullOrEmpty(full);
            var content = isSummary
                ? (LocalFirst(item, "description")?.Value ?? string.Empty)
                : full!;

            result.Add((published, MakeItem(feedUrl, title, link, source, published, content, isSummary)));
        }
    }

    private static void ParseAtom(XElement root, string? feedUrl, List<(DateTimeOffset? Published, RssItem Item)> result)
    {
        var feedTitle = LocalFirst(root, "title")?.Value?.Trim() ?? string.Empty;

        foreach (var entry in LocalElements(root, "entry"))
        {
            var title = LocalFirst(entry, "title")?.Value?.Trim() ?? string.Empty;
            if (title.Length == 0) continue;

            var updated = LocalFirst(entry, "updated")?.Value?.Trim();
            var published = ParseDate(updated);

            var source = string.Empty;
            var sourceElement = LocalFirst(entry, "source");
            if (sourceElement != null)
            {
                source = LocalFirst(sourceElement, "title")?.Value?.Trim() ?? string.Empty;
            }

            if (string.IsNullOrEmpty(source))
            {
                source = feedTitle;
            }

            // Ссылка на статью: link с rel="alternate" (по умолчанию).
            var link = LocalElements(entry, "link")
                .Where(element => ((string?)element.Attribute("rel") ?? "alternate")
                    .Equals("alternate", StringComparison.OrdinalIgnoreCase))
                .Select(element => (string?)element.Attribute("href"))
                .FirstOrDefault(value => !string.IsNullOrWhiteSpace(value));
            var linkText = string.IsNullOrWhiteSpace(link) ? null : link.Trim();

            // content — полный текст статьи; иначе summary (краткое).
            var contentElement = LocalFirst(entry, "content");
            var full = contentElement != null ? ExtractAtomContent(contentElement) : null;
            var isSummary = string.IsNullOrEmpty(full);
            var content = isSummary
                ? (LocalFirst(entry, "summary")?.Value ?? string.Empty)
                : full!;

            result.Add((published, MakeItem(feedUrl, title, linkText, source, published, content, isSummary)));
        }
    }

    /// <summary>
    /// Текст Atom-элемента content. Для type="xhtml" вложенные элементы сериализуются
    /// обратно в HTML, чтобы текст статьи не потерял разметку.
    /// </summary>
    private static string ExtractAtomContent(XElement content)
    {
        var type = ((string?)content.Attribute("type") ?? "text").Trim().ToLowerInvariant();
        if (type == "xhtml")
        {
            return string.Concat(content.Nodes().Select(node => node.ToString(SaveOptions.DisableFormatting)));
        }

        return content.Value;
    }

    private static RssItem MakeItem(string? feedUrl, string title, string? link, string source,
        DateTimeOffset? published, string content, bool isSummary)
    {
        var hhmm = published.HasValue
            ? published.Value.ToLocalTime().ToString("HH:mm", CultureInfo.InvariantCulture)
            : string.Empty;
        return new RssItem(
            MakeId(feedUrl, title, link, published),
            Protocol.Truncate(Protocol.CleanText(title), 95),
            Protocol.Truncate(Protocol.CleanText(source), 31),
            hhmm,
            link,
            content,
            isSummary);
    }

    /// <summary>
    /// Стабильный идентификатор новости: 32 символа нижнего регистра hex от SHA-256
    /// ключа (лента + ссылка + дата + заголовок). Не меняется между обновлениями ленты.
    /// </summary>
    private static string MakeId(string? feedUrl, string title, string? link, DateTimeOffset? published)
    {
        var key = string.Join("|",
            feedUrl ?? string.Empty,
            link ?? string.Empty,
            published?.ToString("O", CultureInfo.InvariantCulture) ?? string.Empty,
            title);
        var hash = SHA256.HashData(Encoding.UTF8.GetBytes(key));
        return Convert.ToHexString(hash).ToLowerInvariant()[..32];
    }

    private static IEnumerable<XElement> LocalElements(XElement? parent, string localName)
    {
        if (parent == null) return Enumerable.Empty<XElement>();
        return parent.Elements().Where(e => e.Name.LocalName == localName);
    }

    private static XElement? LocalFirst(XElement? parent, string localName) =>
        LocalElements(parent, localName).FirstOrDefault();

    private static DateTimeOffset? ParseDate(string? text)
    {
        if (string.IsNullOrWhiteSpace(text)) return null;
        if (DateTimeOffset.TryParse(text, CultureInfo.InvariantCulture, DateTimeStyles.AllowWhiteSpaces, out var parsed))
        {
            return parsed;
        }

        return null;
    }

    /// <summary>
    /// Декодирует тело ленты: BOM, кодировка из декларации XML (например, windows-1251),
    /// затем строгий UTF-8 и CP1251 как запасной вариант. Раньше ленты UTF-16 и
    /// gzip-ответы молча давали «новостей: 0».
    /// </summary>
    private static string DecodeText(byte[] bytes)
    {
        if (bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        {
            return new UTF8Encoding(false).GetString(bytes, 3, bytes.Length - 3);
        }

        if (bytes.Length >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
        {
            return Encoding.Unicode.GetString(bytes, 2, bytes.Length - 2);
        }

        if (bytes.Length >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF)
        {
            return Encoding.BigEndianUnicode.GetString(bytes, 2, bytes.Length - 2);
        }

        var declared = FindXmlEncoding(bytes);
        if (declared != null)
        {
            try
            {
                return Encoding.GetEncoding(declared).GetString(bytes);
            }
            catch (ArgumentException)
            {
                // неизвестная кодировка — пробуем дальше
            }
            catch (NotSupportedException)
            {
            }
        }

        try
        {
            return new UTF8Encoding(false, true).GetString(bytes);
        }
        catch (DecoderFallbackException)
        {
            return Protocol.Cp1251.GetString(bytes);
        }
    }

    /// <summary>Кодировка из декларации XML в первых байтах; null — декларации нет.</summary>
    private static string? FindXmlEncoding(byte[] bytes)
    {
        var limit = Math.Min(bytes.Length, 512);
        var prefix = Encoding.ASCII.GetString(bytes, 0, limit);
        var start = prefix.IndexOf("<?xml", StringComparison.Ordinal);
        if (start < 0) return null;

        var end = prefix.IndexOf("?>", start, StringComparison.Ordinal);
        if (end < 0) end = limit;
        var declaration = prefix[start..end];

        const string key = "encoding";
        var keyIndex = declaration.IndexOf(key, StringComparison.OrdinalIgnoreCase);
        if (keyIndex < 0) return null;

        var after = declaration[(keyIndex + key.Length)..];
        var equals = after.IndexOf('=');
        if (equals < 0) return null;

        var valueStart = -1;
        for (var i = equals + 1; i < after.Length; i++)
        {
            if (after[i] is '"' or '\'')
            {
                valueStart = i + 1;
                break;
            }
        }

        if (valueStart < 0) return null;
        var valueEnd = after.IndexOf(after[valueStart - 1], valueStart);
        if (valueEnd < 0) return null;

        var name = after[valueStart..valueEnd].Trim();
        return name.Length == 0 ? null : name;
    }

    private void SetItems(List<RssItem> items, string status)
    {
        lock (_gate)
        {
            _items = items;
            _status = status;
        }

        Changed?.Invoke();
    }

    private void SetStatus(string status)
    {
        lock (_gate) _status = status;
        Changed?.Invoke();
    }
}
