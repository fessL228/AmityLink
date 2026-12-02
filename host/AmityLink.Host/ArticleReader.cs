using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Net.Sockets;
using System.Text;
using System.Text.RegularExpressions;

namespace AmityLink.Host;

/// <summary>
/// Чтение текста статей для клиентов 105+ (NEWS_OPEN … NEWS_TEXT_*).
/// Полный текст берётся из ленты (content:encoded / Atom content); если лента даёт
/// только описание, хост пробует загрузить известную публичную ссылку статьи и
/// извлечь читаемый текст без скриптов. Любые адреса принимаются только из кэша лент
/// (по стабильному id), с планшета URL не принимается вовсе; переходы и адреса
/// внутренних сетей исключаются, HTTP ограничен размером, временем и параллелизмом.
/// </summary>
public sealed class ArticleReader
{
    public const int LinesPerPage = Protocol.NewsLinesPerPage;
    public const int MaxLineLength = Protocol.NewsLineLength;

    private const int MaxFetchBytes = 128 * 1024;
    private const int MaxArticleChars = 30 * 1024;
    private const int MaxRedirects = 5;
    private const int MaxPages = 20;
    private const int FetchTimeoutSeconds = 15;
    private const int CacheCapacity = 32;
    private static readonly TimeSpan CacheTtl = TimeSpan.FromMinutes(30);

    /// <summary>Признак типа текста в ответе: полный/краткий/нет.</summary>
    public const string KindFull = "full";
    public const string KindSummary = "summary";
    public const string KindNone = "none";

    private readonly LogBuffer _log;
    private readonly HttpClient _http;
    private readonly SemaphoreSlim _fetchSlots = new(2, 2);
    private readonly object _gate = new();
    private readonly Dictionary<string, CacheEntry> _cache = new();
    private readonly Queue<string> _cacheOrder = new();

    private sealed class CacheEntry
    {
        public CacheEntry(string text, string kind)
        {
            Text = text;
            Kind = kind;
        }

        public string Text { get; }

        public string Kind { get; }

        public DateTime FetchedUtc { get; } = DateTime.UtcNow;
    }

    /// <summary>Одна страница статьи для NEWS_TEXT_BEGIN/LINE/END.</summary>
    public sealed class ArticlePage
    {
        public required string Id { get; init; }

        public int Page { get; init; }

        /// <summary>Всего страниц; 0 — текст недоступен (kind == none).</summary>
        public int TotalPages { get; init; }

        public string Kind { get; init; } = KindNone;

        public IReadOnlyList<string> Lines { get; init; } = Array.Empty<string>();
    }

    public ArticleReader(LogBuffer log)
        : this(log, null)
    {
    }

    /// <summary>Внутренний конструктор для тестов: свой обработчик HTTP.</summary>
    internal ArticleReader(LogBuffer log, HttpMessageHandler? handler)
    {
        _log = log;
        _http = new HttpClient(handler ?? CreateSafeHandler())
        {
            Timeout = TimeSpan.FromSeconds(FetchTimeoutSeconds),
        };
        _http.DefaultRequestHeaders.UserAgent.ParseAdd("AmityLink/1.0");
        _http.DefaultRequestHeaders.Accept.ParseAdd("text/html,application/xhtml+xml;q=0.9,*/*;q=0.5");
    }

    /// <summary>
    /// Прямой обработчик для дочитки статей: без системного прокси, с ручной проверкой
    /// перехода. Публичность адреса проверяется не по имени, а при установке соединения
    /// (ConnectPublicOnlyAsync): DNS разрешается один раз, и подключаться разрешено только
    /// к адресам, заведомо не принадлежащим внутренним сетям.
    /// </summary>
    private static HttpMessageHandler CreateSafeHandler()
    {
        var handler = new SocketsHttpHandler
        {
            // Статьи часто отдаются сжатыми; без распаковки текст не извлечётся.
            AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate,
            // Переходы проверяются вручную (см. TryFetchArticleAsync), чтобы не пустить
            // клиента на внутренний адрес через редирект.
            AllowAutoRedirect = false,
            // Автоматическая дочитка не должна уходить через локальный прокси.
            UseProxy = false,
        };
        handler.ConnectCallback = ConnectPublicOnlyAsync;
        return handler;
    }

    /// <summary>
    /// Разрешает имя один раз и соединяется только с публичными адресами. Имя, дающее
    /// лишь приватные адреса, либо адрес, не разрешающийся вовсе, соединение не получает.
    /// </summary>
    private static async ValueTask<Stream> ConnectPublicOnlyAsync(
        SocketsHttpConnectionContext context, CancellationToken cancellationToken)
    {
        var host = context.DnsEndPoint.Host;
        var port = context.DnsEndPoint.Port;

        IPAddress[] addresses;
        if (IPAddress.TryParse(host, out var literal))
        {
            addresses = new[] { literal };
        }
        else
        {
            try
            {
                addresses = await Dns.GetHostAddressesAsync(host).ConfigureAwait(false);
            }
            catch (SocketException)
            {
                throw new SocketException((int)SocketError.HostNotFound, "статья: адрес не разрешается");
            }
        }

        SocketException? last = null;
        foreach (var address in addresses)
        {
            if (!IsPublicIp(address)) continue;

            var socket = new Socket(address.AddressFamily, SocketType.Stream, ProtocolType.Tcp);
            try
            {
                await socket.ConnectAsync(address, port, cancellationToken).ConfigureAwait(false);
                return new NetworkStream(socket, ownsSocket: true);
            }
            catch (Exception ex) when (ex is SocketException or OperationCanceledException)
            {
                socket.Dispose();
                if (ex is OperationCanceledException) throw;
                last = (SocketException)ex;
            }
        }

        throw last ?? new SocketException((int)SocketError.ConnectionRefused, "статья: нет публичного адреса");
    }

    /// <summary>
    /// Страница статьи по стабильному id. item == null или несовпадение id — устаревший
    /// id: ответ «нет текста» (total 0, kind none). Запрос страницы вне диапазона
    /// ограничивается последней страницей.
    /// </summary>
    public async Task<ArticlePage> GetPageAsync(string id, RssItem? item, int page, CancellationToken cancellationToken)
    {
        var requestedPage = Math.Max(0, page);
        if (item == null || !string.Equals(item.Id, id, StringComparison.OrdinalIgnoreCase))
        {
            return new ArticlePage { Id = id, Page = requestedPage, TotalPages = 0, Kind = KindNone };
        }

        var (text, kind) = await GetArticleTextAsync(item, cancellationToken).ConfigureAwait(false);
        return BuildPage(id, requestedPage, text, kind);
    }

    /// <summary>Текст статьи с кэшем по id: полное содержимое ленты либо загрузка ссылки.</summary>
    private async Task<(string Text, string Kind)> GetArticleTextAsync(RssItem item, CancellationToken cancellationToken)
    {
        lock (_gate)
        {
            if (_cache.TryGetValue(item.Id, out var cached) && DateTime.UtcNow - cached.FetchedUtc < CacheTtl)
            {
                return (cached.Text, cached.Kind);
            }
        }

        var result = await ResolveTextAsync(item, cancellationToken).ConfigureAwait(false);

        lock (_gate)
        {
            if (_cache.TryGetValue(item.Id, out _))
            {
                _cache[item.Id] = new CacheEntry(result.Text, result.Kind);
            }
            else
            {
                _cache[item.Id] = new CacheEntry(result.Text, result.Kind);
                _cacheOrder.Enqueue(item.Id);
                while (_cache.Count > CacheCapacity)
                {
                    _cache.Remove(_cacheOrder.Dequeue());
                }
            }
        }

        return result;
    }

    /// <summary>
    /// Полный текст: содержимое ленты; иначе загрузка публичной ссылки статьи; иначе
    /// описание как «краткое»; пусто — «нет текста». Содержимое ленты — HTML (content:encoded,
    /// Atom content или описание), поэтому перед переносом оно превращается в читаемый текст.
    /// </summary>
    private async Task<(string Text, string Kind)> ResolveTextAsync(RssItem item, CancellationToken cancellationToken)
    {
        if (!item.ContentIsSummary)
        {
            return (Limit(HtmlToText(item.Content)), KindFull);
        }

        if (!string.IsNullOrWhiteSpace(item.Link) && IsPublicHttpUrl(item.Link))
        {
            var fetched = await TryFetchArticleAsync(item.Link, cancellationToken).ConfigureAwait(false);
            if (fetched != null)
            {
                return (fetched, KindFull);
            }
        }

        if (!string.IsNullOrWhiteSpace(item.Content))
        {
            return (Limit(HtmlToText(item.Content)), KindSummary);
        }

        return (string.Empty, KindNone);
    }

    private static string Limit(string text) =>
        text.Length <= MaxArticleChars ? text : text[..MaxArticleChars];

    /// <summary>
    /// Загружает статью по публичной ссылке и извлекает читаемый текст. Возвращает null
    /// при любой недоступности: неподходящий адрес, внутренний адрес или редирект на
    /// него, ошибка HTTP, превышение размера или таймаута.
    /// </summary>
    private async Task<string?> TryFetchArticleAsync(string link, CancellationToken cancellationToken)
    {
        await _fetchSlots.WaitAsync(cancellationToken).ConfigureAwait(false);

        try
        {
            // Общий бюджет на всю цепочку (переходы + тело), чтобы «висящий» сервер
            // не занимал слот загрузки бесконечно.
            using var overall = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            overall.CancelAfter(TimeSpan.FromSeconds(30));

            var current = link;
            for (var hop = 0; hop <= MaxRedirects; hop++)
            {
                if (!IsPublicHttpUrl(current)) return null;

                using var request = new HttpRequestMessage(HttpMethod.Get, current);
                // Заголовки получаем сразу и решаем по ContentLength до чтения тела;
                // тело читается с лимитом, поэтому ответ целиком не буферизуется.
                using var response = await _http.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, overall.Token)
                    .ConfigureAwait(false);

                if ((int)response.StatusCode is >= 300 and < 400)
                {
                    var location = response.Headers.Location;
                    if (location == null ||
                        !Uri.TryCreate(current, UriKind.Absolute, out var baseUri) ||
                        !Uri.TryCreate(baseUri, location, out var next) ||
                        !IsPublicHttpUrl(next.ToString()))
                    {
                        return null;
                    }

                    current = next.ToString();
                    continue;
                }

                if (!response.IsSuccessStatusCode) return null;

                var bytes = await ReadBoundedAsync(response, overall.Token).ConfigureAwait(false);
                if (bytes == null) return null;

                var html = DecodeHttpBody(bytes, response.Content.Headers.ContentType?.CharSet);
                return Limit(HtmlToText(html));
            }

            return null;
        }
        catch (OperationCanceledException)
        {
            return null;
        }
        catch (Exception ex)
        {
            // Без текста ошибки: он может содержать адрес статьи, который не логируем.
            _log.Add("СИСТЕМА", "статья: недоступна (" + ex.GetType().Name + ")");
            return null;
        }
        finally
        {
            _fetchSlots.Release();
        }
    }

    /// <summary>Читает тело ответа с жёстким пределом размера; null — тело больше лимита.</summary>
    private static async Task<byte[]?> ReadBoundedAsync(HttpResponseMessage response, CancellationToken cancellationToken)
    {
        var expected = response.Content.Headers.ContentLength;
        if (expected.HasValue && expected.Value > MaxFetchBytes) return null;

        await using var stream = await response.Content.ReadAsStreamAsync(cancellationToken).ConfigureAwait(false);
        using var buffer = new MemoryStream();
        var chunk = new byte[8192];
        var total = 0;
        while (true)
        {
            var read = await stream.ReadAsync(chunk.AsMemory(0, chunk.Length), cancellationToken).ConfigureAwait(false);
            if (read <= 0) break;
            total += read;
            if (total > MaxFetchBytes) return null;
            buffer.Write(chunk, 0, read);
        }

        return buffer.ToArray();
    }

    /// <summary>Декодирует тело страницы по charset из заголовка, иначе строгий UTF-8, иначе CP1251.</summary>
    private static string DecodeHttpBody(byte[] bytes, string? charset)
    {
        if (!string.IsNullOrWhiteSpace(charset))
        {
            try
            {
                return Encoding.GetEncoding(charset!).GetString(bytes);
            }
            catch (ArgumentException)
            {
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

    /// <summary>
    /// Приемлем ли адрес для загрузки статьи: http/https, стандартный веб-порт, без
    /// учётных данных в адресе. Имена проверяются статически (localhost, .local, одно
    /// имя, приватные IP); окончательная проверка публичности — при установке соединения
    /// (ConnectPublicOnlyAsync), поэтому результат здесь не является гарантией от SSRF.
    /// </summary>
    public static bool IsPublicHttpUrl(string url)
    {
        if (!Uri.TryCreate(url, UriKind.Absolute, out var uri)) return false;
        if (uri.Scheme != Uri.UriSchemeHttp && uri.Scheme != Uri.UriSchemeHttps) return false;
        if (!string.IsNullOrEmpty(uri.UserInfo)) return false;
        // Только веб-порты: 80/443 по умолчанию и распространённые альтернативы.
        if (!uri.IsDefaultPort && uri.Port is not (8080 or 8443)) return false;
        return IsPublicHost(uri.Host);
    }

    private static bool IsPublicHost(string host)
    {
        if (host.Length == 0) return false;
        if (host.Equals("localhost", StringComparison.OrdinalIgnoreCase)) return false;
        if (host.EndsWith(".localhost", StringComparison.OrdinalIgnoreCase)) return false;
        if (host.EndsWith(".local", StringComparison.OrdinalIgnoreCase)) return false;

        if (IPAddress.TryParse(host, out var ip)) return IsPublicIp(ip);

        // Однокомпонентные имена (например, «intranet») — внутренние.
        // Полные имена пропускаются: их адреса проверяются при соединении.
        return host.IndexOf('.') >= 0;
    }

    private static bool IsPublicIp(IPAddress ip)
    {
        if (ip.AddressFamily == AddressFamily.InterNetwork)
        {
            var bytes = ip.GetAddressBytes();
            var first = bytes[0];
            var second = bytes[1];
            if (first == 0 || first == 10 || first == 127) return false;
            if (first == 100 && second is >= 64 and <= 127) return false;   // CGNAT
            if (first == 169 && second == 254) return false;                // link-local
            if (first == 172 && second is >= 16 and <= 31) return false;    // приватные 172.16/12
            if (first == 192 && second == 168) return false;                // приватные 192.168/16
            if (first >= 224) return false;                                 // multicast/reserved
            return true;
        }

        if (ip.AddressFamily == AddressFamily.InterNetworkV6)
        {
            if (ip.IsIPv6Multicast || ip.IsIPv6LinkLocal || ip.IsIPv6SiteLocal) return false;
            if (ip.Equals(IPAddress.IPv6Loopback) || ip.Equals(IPAddress.IPv6None)) return false;
            var bytes = ip.GetAddressBytes();
            if (bytes[0] == 0xFC || bytes[0] == 0xFD) return false;         // ULA fc00::/7
            if (bytes[0] == 0xFE && (bytes[1] & 0xC0) == 0x80) return false; // fe80::/10
            return true;
        }

        return false;
    }

    /// <summary>
    /// Читаемый текст из HTML: скрипты и стили исключаются целиком, блочные границы
    /// становятся переводами строк, сущности раскодируются, пробелы схлопываются.
    /// </summary>
    public static string HtmlToText(string? html)
    {
        if (string.IsNullOrWhiteSpace(html)) return string.Empty;

        var text = html;
        text = Regex.Replace(text, "<script\\b[^>]*>.*?</script>", " ",
            RegexOptions.IgnoreCase | RegexOptions.Singleline);
        text = Regex.Replace(text, "<style\\b[^>]*>.*?</style>", " ",
            RegexOptions.IgnoreCase | RegexOptions.Singleline);
        text = Regex.Replace(text, "<!--.*?-->", " ", RegexOptions.Singleline);

        text = Regex.Replace(text, "<(?:br\\s*/?|/p|/div|/li|/tr|/h[1-6]|/blockquote|/section|/article|/table|/ul|/ol)\\b[^>]*>", "\n",
            RegexOptions.IgnoreCase);
        text = Regex.Replace(text, "<[^>]+>", string.Empty, RegexOptions.Singleline);

        text = WebUtility.HtmlDecode(text);

        var paragraphs = text.Split('\n')
            .Select(paragraph => Regex.Replace(paragraph, "\\s+", " ").Trim())
            .Where(paragraph => paragraph.Length > 0);
        return string.Join("\n", paragraphs);
    }

    /// <summary>Переносит текст по словам на строки длиной не больше maxLine (длинные слова режутся).</summary>
    public static List<string> WrapText(string? text, int maxLine = MaxLineLength)
    {
        var result = new List<string>();
        if (string.IsNullOrEmpty(text)) return result;

        foreach (var paragraph in text.Split('\n'))
        {
            WrapParagraph(paragraph, maxLine, result);
        }

        return result;
    }

    private static void WrapParagraph(string paragraph, int maxLine, List<string> lines)
    {
        var words = paragraph.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        var current = string.Empty;
        foreach (var word in words)
        {
            if (word.Length > maxLine)
            {
                if (current.Length > 0)
                {
                    lines.Add(current);
                    current = string.Empty;
                }

                var rest = word;
                while (rest.Length > maxLine)
                {
                    lines.Add(rest[..maxLine]);
                    rest = rest[maxLine..];
                }

                current = rest;
                continue;
            }

            var candidate = current.Length == 0 ? word : current + " " + word;
            if (candidate.Length <= maxLine)
            {
                current = candidate;
            }
            else
            {
                lines.Add(current);
                current = word;
            }
        }

        if (current.Length > 0) lines.Add(current);
    }

    /// <summary>Собирает страницу: перенос, чистка CP1251, постраничный срез с пределами.</summary>
    private static ArticlePage BuildPage(string id, int page, string text, string kind)
    {
        if (string.IsNullOrWhiteSpace(text))
        {
            return new ArticlePage { Id = id, Page = Math.Max(0, page), TotalPages = 0, Kind = KindNone };
        }

        var wrapped = WrapText(text, MaxLineLength)
            .Select(line => Protocol.CleanLine(line, MaxLineLength))
            .Where(line => line.Length > 0)
            .Take(MaxPages * LinesPerPage)
            .ToList();

        var totalPages = Math.Max(1, (wrapped.Count + LinesPerPage - 1) / LinesPerPage);
        var clampedPage = Math.Clamp(page, 0, totalPages - 1);
        var pageLines = wrapped
            .Skip(clampedPage * LinesPerPage)
            .Take(LinesPerPage)
            .ToList();

        return new ArticlePage
        {
            Id = id,
            Page = clampedPage,
            TotalPages = totalPages,
            Kind = kind,
            Lines = pageLines,
        };
    }
}
