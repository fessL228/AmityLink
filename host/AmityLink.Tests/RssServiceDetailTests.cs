using System.Text.RegularExpressions;
using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Детали новостей RssService для клиентов 105+: полный текст из ленты (content:encoded,
/// Atom content), запасной вариант — описание с пометкой «кратко», стабильный id новости
/// (32 символа нижнего регистра hex) и ссылка статьи для дочитки на хосте.
/// </summary>
public class RssServiceDetailTests
{
    private const string FeedUrl = "https://news.example.com/feed.xml";

    [Fact]
    public void Rss_content_encoded_is_full_content()
    {
        var xml = """
            <?xml version="1.0" encoding="utf-8"?>
            <rss version="2.0"><channel><title>Канал</title>
            <item>
              <title>Новость с текстом</title>
              <link>https://news.example.com/a</link>
              <description>Кратко.</description>
              <content:encoded xmlns:content="http://purl.org/rss/1.0/modules/content/">
                <![CDATA[<p>Полный текст статьи.</p><p>Второй абзац.</p>]]>
              </content:encoded>
              <pubDate>Mon, 01 Dec 2026 10:00:00 +0300</pubDate>
            </item>
            </channel></rss>
            """;

        var parsed = RssService.ParseFeed(xml, FeedUrl);
        var entry = Assert.Single(parsed);
        var item = entry.Item;

        Assert.False(item.ContentIsSummary);
        Assert.Contains("Полный текст статьи.", item.Content);
        Assert.Equal("https://news.example.com/a", item.Link);
        Assert.Matches(new Regex("^[0-9a-f]{32}$"), item.Id);
    }

    [Fact]
    public void Rss_description_only_is_marked_summary()
    {
        var xml = """
            <?xml version="1.0" encoding="utf-8"?>
            <rss version="2.0"><channel><title>Канал</title>
            <item>
              <title>Новость без текста</title>
              <description><![CDATA[<p>Подробности новости.</p>]]></description>
              <pubDate>Mon, 01 Dec 2026 10:00:00 +0300</pubDate>
            </item>
            </channel></rss>
            """;

        var parsed = RssService.ParseFeed(xml, FeedUrl);
        var item = Assert.Single(parsed).Item;

        Assert.True(item.ContentIsSummary);
        Assert.Equal("<p>Подробности новости.</p>", item.Content);
        Assert.Null(item.Link);
    }

    [Fact]
    public void Atom_content_is_full_content_and_link_is_alternate()
    {
        var xml = """
            <?xml version="1.0" encoding="utf-8"?>
            <feed xmlns="http://www.w3.org/2005/Atom">
              <title>Лента</title>
              <entry>
                <title>Запись Atom</title>
                <link href="https://news.example.com/atom/1" rel="alternate"/>
                <link href="https://news.example.com/atom/1/comments" rel="comments"/>
                <updated>2026-12-01T10:00:00Z</updated>
                <content type="html">&lt;p&gt;Полный текст Atom.&lt;/p&gt;</content>
              </entry>
            </feed>
            """;

        var parsed = RssService.ParseFeed(xml, FeedUrl);
        var item = Assert.Single(parsed).Item;

        Assert.False(item.ContentIsSummary);
        Assert.Equal("<p>Полный текст Atom.</p>", item.Content);
        Assert.Equal("https://news.example.com/atom/1", item.Link);
    }

    [Fact]
    public void Atom_xhtml_content_is_serialized_back_to_html()
    {
        var xml = """
            <?xml version="1.0" encoding="utf-8"?>
            <feed xmlns="http://www.w3.org/2005/Atom">
              <title>Лента</title>
              <entry>
                <title>XHTML</title>
                <updated>2026-12-01T10:00:00Z</updated>
                <content type="xhtml">
                  <div xmlns="http://www.w3.org/1999/xhtml"><p>Текст XHTML</p></div>
                </content>
              </entry>
            </feed>
            """;

        var parsed = RssService.ParseFeed(xml, FeedUrl);
        var item = Assert.Single(parsed).Item;

        Assert.False(item.ContentIsSummary);
        Assert.Contains("<p>Текст XHTML</p>", item.Content);
    }

    [Fact]
    public void Atom_summary_only_is_marked_summary()
    {
        var xml = """
            <?xml version="1.0" encoding="utf-8"?>
            <feed xmlns="http://www.w3.org/2005/Atom">
              <title>Лента</title>
              <entry>
                <title>Краткая запись</title>
                <updated>2026-12-01T10:00:00Z</updated>
                <summary>Краткое описание записи.</summary>
              </entry>
            </feed>
            """;

        var parsed = RssService.ParseFeed(xml, FeedUrl);
        var item = Assert.Single(parsed).Item;

        Assert.True(item.ContentIsSummary);
        Assert.Equal("Краткое описание записи.", item.Content);
    }

    [Fact]
    public void Item_id_is_stable_across_refreshes_and_differs_by_feed()
    {
        var xml = """
            <?xml version="1.0" encoding="utf-8"?>
            <rss version="2.0"><channel><title>Канал</title>
            <item>
              <title>Та же новость</title>
              <link>https://news.example.com/same</link>
              <pubDate>Mon, 01 Dec 2026 10:00:00 +0300</pubDate>
            </item>
            </channel></rss>
            """;

        var first = Assert.Single(RssService.ParseFeed(xml, FeedUrl)).Item;
        var second = Assert.Single(RssService.ParseFeed(xml, FeedUrl)).Item;
        var otherFeed = Assert.Single(RssService.ParseFeed(xml, "https://news.example.com/other.xml")).Item;

        Assert.Equal(first.Id, second.Id);
        Assert.NotEqual(first.Id, otherFeed.Id);
        Assert.Matches(new Regex("^[0-9a-f]{32}$"), first.Id);
        Assert.Equal(Protocol.NewsRef(0, first.Id), $"NEWS_REF|0|{first.Id}");
    }

    [Fact]
    public void Item_id_changes_when_title_changes()
    {
        var baseXml = """
            <?xml version="1.0" encoding="utf-8"?>
            <rss version="2.0"><channel><title>Канал</title>
            <item><title>{0}</title><link>https://news.example.com/x</link>
            <pubDate>Mon, 01 Dec 2026 10:00:00 +0300</pubDate></item>
            </channel></rss>
            """;

        var one = Assert.Single(RssService.ParseFeed(string.Format(baseXml, "Заголовок А"), FeedUrl)).Item;
        var two = Assert.Single(RssService.ParseFeed(string.Format(baseXml, "Заголовок Б"), FeedUrl)).Item;
        Assert.NotEqual(one.Id, two.Id);
    }

    [Fact]
    public void Stale_id_is_not_found_in_items()
    {
        var xml = """
            <?xml version="1.0" encoding="utf-8"?>
            <rss version="2.0"><channel><title>Канал</title>
            <item><title>Одна</title><pubDate>Mon, 01 Dec 2026 10:00:00 +0300</pubDate></item>
            </channel></rss>
            """;

        var items = RssService.ParseFeed(xml, FeedUrl).Select(e => e.Item).ToList();
        var stale = new string('0', 32);
        Assert.DoesNotContain(items, item => item.Id == stale);
    }
}
