using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Формат строк деталей протокола v1 для клиентов 105+: DETAILS|1, NEWS_REF,
/// NEWS_TEXT_*, WX_DETAIL_* и ALARM_SET_ACK.
/// </summary>
public class ProtocolDetailTests
{
    [Fact]
    public void Details_feature_is_announced_only_after_feature()
    {
        Assert.Equal("DETAILS|1", Protocol.DetailsFeature);
        Assert.True(Protocol.ClientMinDetailsVersion > Protocol.ClientMinFilesVersion);
    }

    [Fact]
    public void NewsRef_formats_row_and_32_hex_id()
    {
        var id = "0123456789abcdef0123456789abcdef";
        Assert.Equal($"NEWS_REF|0|{id}", Protocol.NewsRef(0, id));
        Assert.Equal($"NEWS_REF|3|{id}", Protocol.NewsRef(3, id));
        Assert.Equal("NEWS_REF|0|", Protocol.NewsRef(0, null));
        // Отрицательный номер позиции заменяется на ноль, id сохраняется.
        Assert.Equal($"NEWS_REF|0|{id}", Protocol.NewsRef(-1, id));
    }

    [Fact]
    public void NewsTextBegin_formats_id_page_total_and_kind()
    {
        Assert.Equal("NEWS_TEXT_BEGIN|abc|0|1|summary", Protocol.NewsTextBegin("abc", 0, 1, "summary"));
        Assert.Equal("NEWS_TEXT_BEGIN|abc|2|5|full", Protocol.NewsTextBegin("abc", 2, 5, "full"));
        Assert.Equal("NEWS_TEXT_BEGIN|abc|0|0|none", Protocol.NewsTextBegin("abc", 0, 0, "none"));
        // Защита от отрицательных номеров страниц и всего страниц.
        Assert.Equal("NEWS_TEXT_BEGIN|abc|0|0|none", Protocol.NewsTextBegin("abc", -3, -1, "none"));
        // Символ «|» в id не ломает строку.
        Assert.Equal("NEWS_TEXT_BEGIN|a/b|0|1|full", Protocol.NewsTextBegin("a|b", 0, 1, "full"));
    }

    [Fact]
    public void NewsTextLine_cleans_and_truncates_to_76_chars()
    {
        Assert.Equal("NEWS_TEXT_LINE|Привет, планшет!", Protocol.NewsTextLine("Привет, планшет!"));
        // «|», переводы строк и табы заменяются.
        Assert.Equal("NEWS_TEXT_LINE|a/b c d", Protocol.NewsTextLine("a|b\nc\td"));
        // Длинная строка усекается до 76 байт CP1251.
        var longLine = new string('x', 200);
        var line = Protocol.NewsTextLine(longLine);
        Assert.StartsWith("NEWS_TEXT_LINE|", line);
        Assert.True(Protocol.Cp1251.GetByteCount(line) - "NEWS_TEXT_LINE|".Length <= 76, line);
        // Непредставимые в CP1251 символы заменяются на «?» (суррогатная пара — двумя знаками).
        Assert.Equal("NEWS_TEXT_LINE|а??б", Protocol.NewsTextLine("а\uD83D\uDE00б"));
    }

    [Fact]
    public void WeatherDetail_frames_format_slots()
    {
        Assert.Equal("WX_DETAIL_BEGIN|8", Protocol.WeatherDetailsBegin(8));
        Assert.Equal("WX_DETAIL_BEGIN|0", Protocol.WeatherDetailsBegin(0));
        // Число слотов ограничено восемью.
        Assert.Equal("WX_DETAIL_BEGIN|8", Protocol.WeatherDetailsBegin(99));
        Assert.Equal("WX_SLOT|0|6|-5|61", Protocol.WeatherSlot(0, 6, -5, 61));
        Assert.Equal("WX_SLOT|1|18|12|3", Protocol.WeatherSlot(1, 18, 12, 3));
        Assert.Equal("WX_DETAIL_END", Protocol.WeatherDetailsEnd);
    }

    [Fact]
    public void AlarmSetAck_formats_ok_and_error()
    {
        Assert.Equal("ALARM_SET_ACK|ok", Protocol.AlarmSetAck(true));
        Assert.Equal("ALARM_SET_ACK|error", Protocol.AlarmSetAck(false));
    }

    [Fact]
    public void CleanLine_is_idempotent_within_limits()
    {
        var text = "  Краткая  строка  ";
        var once = Protocol.CleanLine(text, 76);
        Assert.Equal("Краткая  строка", once);
        Assert.Equal(once, Protocol.CleanLine(once, 76));
    }
}
