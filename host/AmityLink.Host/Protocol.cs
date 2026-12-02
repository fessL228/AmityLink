using System.Globalization;
using System.Text;

namespace AmityLink.Host;

/// <summary>
/// Сборка и разбор строк протокола AmityLink v1 (docs/protocol.md).
/// Разделитель полей — «|», конец строки — CRLF, команды и числа — ASCII,
/// русский текст — CP1251.
/// </summary>
public static class Protocol
{
    public const int Version = 1;
    public const int DefaultTcpPort = 47891;
    public const int DefaultDiscoveryPort = 47890;
    public const int MaxLineBytes = 4096;
    public const string LineSeparator = "\r\n";
    public const string DiscoverRequest = "AMITY-DISCOVER|1";
    public const string CalendarEnd = "CAL_END";
    public const string MacrosEnd = "MACROS_END";

    /// <summary>Минимальная версия клиента, включающая расширения (FEATURE, WX, NEWS, PLAYBACK, CAL_EVENTS_*, NOTE_*).</summary>
    public const int ClientMinVersion = 102;

    /// <summary>Битовая маска расширений, отправляется после WELCOME клиентам версии 102+.</summary>
    public const string Feature = "FEATURE|1";

    /// <summary>Минимальная версия клиента, включающая передачу файлов (FILES|1, FILE_*).</summary>
    public const int ClientMinFilesVersion = 103;

    /// <summary>Признак поддержки передачи файлов, отправляется после FEATURE клиентам версии 103+.</summary>
    public const string FilesFeature = "FILES|1";

    /// <summary>Минимальная версия клиента, включающая детали: DETAILS|1, WX_DETAIL_*, NEWS_REF, NEWS_TEXT_*, ALARM_SET.</summary>
    public const int ClientMinDetailsVersion = 105;

    /// <summary>Признак деталей, отправляется после FEATURE клиентам версии 105+.</summary>
    public const string DetailsFeature = "DETAILS|1";

    public const string NewsEnd = "NEWS_END";
    public const string CalendarEventsEnd = "CAL_EVENTS_END";
    public const string WeatherDetailsEnd = "WX_DETAIL_END";
    public const string NewsTextEnd = "NEWS_TEXT_END";

    /// <summary>Максимум строк текста статьи на одну страницу (NEWS_TEXT_LINE).</summary>
    public const int NewsLinesPerPage = 12;

    /// <summary>Максимальная длина строки текста статьи в байтах CP1251.</summary>
    public const int NewsLineLength = 76;

    static Protocol()
    {
        // Регистрация провайдера кодовых страниц: без неё GetEncoding(1251) не работает
        // на .NET Core / .NET 5+.
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
        Cp1251 = Encoding.GetEncoding(1251);
    }

    /// <summary>Кодировка русского текста протокола.</summary>
    public static Encoding Cp1251 { get; }

    /// <summary>Текущее время в секундах UTC от 1970-01-01.</summary>
    public static long EpochSeconds() => DateTimeOffset.UtcNow.ToUnixTimeSeconds();

    /// <summary>Смещение локального пояса Windows в минутах (например, +180 для UTC+3).</summary>
    public static int UtcOffsetMinutes()
    {
        var now = DateTimeOffset.Now;
        return (int)TimeZoneInfo.Local.GetUtcOffset(now).TotalMinutes;
    }

    /// <summary>Будильник в протоколе передаётся четырьмя цифрами без двоеточия: «0730».</summary>
    public static string FormatAlarmHhmm(TimeSpan value)
    {
        var hours = Math.Clamp(value.Hours, 0, 23);
        var minutes = Math.Clamp(value.Minutes, 0, 59);
        return string.Format(CultureInfo.InvariantCulture, "{0:00}{1:00}", hours, minutes);
    }

    /// <summary>Понимает «07:30», «7:30», «0730», «730» и «7 30».</summary>
    public static bool TryParseAlarmText(string? text, out TimeSpan value)
    {
        value = default;
        if (string.IsNullOrWhiteSpace(text)) return false;

        var parts = text.Trim()
            .Replace(':', ' ')
            .Replace('.', ' ')
            .Split(' ', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);

        int hours;
        int minutes;

        if (parts.Length == 1)
        {
            var digits = parts[0];
            if (digits.Length == 3)
            {
                if (!int.TryParse(digits[..1], NumberStyles.None, CultureInfo.InvariantCulture, out hours)) return false;
                if (!int.TryParse(digits[1..], NumberStyles.None, CultureInfo.InvariantCulture, out minutes)) return false;
            }
            else if (digits.Length == 4)
            {
                if (!int.TryParse(digits[..2], NumberStyles.None, CultureInfo.InvariantCulture, out hours)) return false;
                if (!int.TryParse(digits[2..], NumberStyles.None, CultureInfo.InvariantCulture, out minutes)) return false;
            }
            else
            {
                return false;
            }
        }
        else if (parts.Length == 2)
        {
            if (!int.TryParse(parts[0], NumberStyles.None, CultureInfo.InvariantCulture, out hours)) return false;
            if (!int.TryParse(parts[1], NumberStyles.None, CultureInfo.InvariantCulture, out minutes)) return false;
        }
        else
        {
            return false;
        }

        if (hours is < 0 or > 23 || minutes is < 0 or > 59) return false;
        value = new TimeSpan(hours, minutes, 0);
        return true;
    }

    /// <summary>
    /// Текст для поля протокола: символ «|» заменяется на «/», переводы строк и
    /// прочие управляющие символы убираются — сообщение всегда занимает одну строку.
    /// </summary>
    public static string CleanText(string? text)
    {
        if (string.IsNullOrEmpty(text)) return string.Empty;

        var builder = new StringBuilder(text.Length);
        foreach (var ch in text)
        {
            if (ch == '|')
            {
                builder.Append('/');
                continue;
            }

            if (char.IsControl(ch))
            {
                if (ch is '\r' or '\n' or '\t') builder.Append(' ');
                continue;
            }

            builder.Append(ch);
        }

        return builder.ToString().Trim();
    }

    /// <summary>Строго ASCII-поле (имя ПК): непечатаемые и не-ASCII символы заменяются.</summary>
    public static string Ascii(string? text, int maxLength)
    {
        if (string.IsNullOrEmpty(text) || maxLength <= 0) return string.Empty;

        var builder = new StringBuilder(Math.Min(text.Length, maxLength));
        foreach (var ch in text)
        {
            if (builder.Length >= maxLength) break;
            if (ch == '|') builder.Append('/');
            else if (ch is >= ' ' and <= '~') builder.Append(ch);
            else builder.Append('?');
        }

        return builder.ToString();
    }

    /// <summary>
    /// Строка текста для поля протокола: проходит CleanText, символы, непредставимые
    /// в CP1251 (эмодзи и прочие), заменяются на «?», затем текст усекается до maxLength.
    /// Применяется к строкам текста статьи.
    /// </summary>
    public static string CleanLine(string? text, int maxLength)
    {
        var cleaned = CleanText(text);
        if (cleaned.Length == 0 || maxLength <= 0) return string.Empty;
        cleaned = Cp1251.GetString(Cp1251.GetBytes(cleaned));
        return Truncate(cleaned, maxLength);
    }

    public static string HostReply(string hostName, int tcpPort) =>
        FormattableString.Invariant($"AMITY-HOST|{Version}|{tcpPort}|{Ascii(hostName, 32)}");

    public static string Welcome(string hostName, int tcpPort) =>
        FormattableString.Invariant($"WELCOME|AmityLink|{Version}|{Ascii(hostName, 32)}|{tcpPort}");

    public static string Time(long epochSeconds, int utcOffsetMinutes, string alarmHhmm, bool alarmEnabled) =>
        FormattableString.Invariant($"TIME|{epochSeconds}|{utcOffsetMinutes}|{alarmHhmm}|{(alarmEnabled ? 1 : 0)}");

    public static string Alarm(long epochSeconds, int utcOffsetMinutes, string alarmHhmm, DateTime startDate) =>
        FormattableString.Invariant(
            $"ALARM|{epochSeconds}|{utcOffsetMinutes}|{alarmHhmm}|{startDate.Year}|{startDate.Month}|{startDate.Day}");

    public static string CalendarBegin(int year, int month) =>
        FormattableString.Invariant($"CAL_BEGIN|{year}|{month}");

    public static string CalendarDay(int day, string text) =>
        FormattableString.Invariant($"CAL_DAY|{day}|{CleanText(text)}");

    public static string MacrosBegin(int count) =>
        FormattableString.Invariant($"MACROS_BEGIN|{count}");

    public static string MacroDefinition(string id, string label, string icon) =>
        FormattableString.Invariant($"MACRO_DEF|{CleanText(id)}|{CleanText(label)}|{CleanText(icon)}");

    public static string MacroResult(string id, bool ok, string text) =>
        FormattableString.Invariant($"MACRO_RESULT|{CleanText(id)}|{(ok ? "ok" : "error")}|{CleanText(text)}");

    public static string Pong(string clientTick, long epochSeconds) =>
        FormattableString.Invariant($"PONG|{CleanText(clientTick)}|{epochSeconds}");

    /// <summary>Усекает текст до максимума символов (поле уже прошло CleanText).</summary>
    public static string Truncate(string? text, int maxLength)
    {
        if (string.IsNullOrEmpty(text) || maxLength <= 0) return string.Empty;
        return text.Length <= maxLength ? text : text[..maxLength];
    }

    /// <summary>Погода: флаг доступности, целое значение температуры и состояние (CP1251, до 47 символов).</summary>
    public static string Weather(int available, string? tempText, string? condition) =>
        FormattableString.Invariant($"WX|{(available == 0 ? 0 : 1)}|{CleanText(tempText)}|{Truncate(CleanText(condition), 47)}");

    public static string NewsBegin() => "NEWS_BEGIN";

    /// <summary>Новость: заголовок (до 95), источник (до 31) и время ЧЧ:ММ (может быть пустым).</summary>
    public static string NewsItem(string? title, string? source, string? hhmm) =>
        FormattableString.Invariant($"NEWS_ITEM|{Truncate(CleanText(title), 95)}|{Truncate(CleanText(source), 31)}|{CleanText(hhmm)}");

    /// <summary>
    /// Стабильный идентификатор новости для клиентов 105+ (NEWS_OPEN): строка, номер
    /// позиции в каскаде (с нуля) и 32 символа нижнего регистра hex.
    /// </summary>
    public static string NewsRef(int row, string? id) =>
        FormattableString.Invariant($"NEWS_REF|{Math.Max(0, row)}|{CleanText(id)}");

    /// <summary>
    /// Текст статьи: id новости, запрошенная страница (с нуля), всего страниц (0 — текст
    /// недоступен) и признак полноты: full/summary/none.
    /// </summary>
    public static string NewsTextBegin(string? id, int page, int totalPages, string kind) =>
        FormattableString.Invariant($"NEWS_TEXT_BEGIN|{CleanText(id)}|{Math.Max(0, page)}|{Math.Max(0, totalPages)}|{CleanText(kind)}");

    /// <summary>Строка текста статьи: до 76 байт CP1251, без символов «|», CR и LF.</summary>
    public static string NewsTextLine(string? line) =>
        FormattableString.Invariant($"NEWS_TEXT_LINE|{CleanLine(line, NewsLineLength)}");

    /// <summary>Начало детального прогноза: число слотов (0 — прогноз недоступен).</summary>
    public static string WeatherDetailsBegin(int count) =>
        FormattableString.Invariant($"WX_DETAIL_BEGIN|{Math.Clamp(count, 0, 8)}");

    /// <summary>Слот прогноза: день (0 — сегодня, 1 — завтра), час (0/6/12/18), температура °C и код WMO.</summary>
    public static string WeatherSlot(int day, int hour, int tempC, int wmo) =>
        FormattableString.Invariant($"WX_SLOT|{day}|{hour}|{tempC}|{wmo}");

    /// <summary>Ответ на настройку будильника с планшета.</summary>
    public static string AlarmSetAck(bool ok) =>
        FormattableString.Invariant($"ALARM_SET_ACK|{(ok ? "ok" : "error")}");

    /// <summary>
    /// Состояние проигрывателя. Пустой заголовок означает «проигрыватель недоступен».
    /// generation — ручка текущего трека: устаревшие команды планшета с другим номером игнорируются.
    /// </summary>
    public static string Playback(int generation, bool playing, int elapsedSec, int durationSec, bool seekable, string? title) =>
        FormattableString.Invariant(
            $"PLAYBACK|{Math.Clamp(generation, 0, int.MaxValue)}|{(playing ? 1 : 0)}|{Math.Max(0, elapsedSec)}|{Math.Max(0, durationSec)}|{(seekable ? 1 : 0)}|{Truncate(CleanText(title), 95)}");

    /// <summary>Начало списка событий выбранного дня (страница, offset — номер первого события).</summary>
    public static string CalendarEventsBegin(int year, int month, int day, int offset, int total) =>
        FormattableString.Invariant($"CAL_EVENTS_BEGIN|{year}|{month}|{day}|{offset}|{total}");

    /// <summary>Событие дня для списка: текст до 71 символа в CP1251.</summary>
    public static string CalendarEvent(string? text) =>
        FormattableString.Invariant($"CAL_EVENT|{Truncate(CleanText(text), 71)}");

    /// <summary>Ответ на приём заметки: id повторяется как в запросе, ok/error и текст CP1251.</summary>
    public static string NoteResult(string? id, bool ok, string? text) =>
        FormattableString.Invariant($"NOTE_RESULT|{Truncate(CleanText(id), 20)}|{(ok ? "ok" : "error")}|{Truncate(CleanText(text), 200)}");

    /// <summary>Строка запроса поиска хоста с проверкой версии протокола.</summary>
    public static bool IsDiscoverRequest(string line)
    {
        if (!line.StartsWith("AMITY-DISCOVER", StringComparison.Ordinal)) return false;
        var parts = line.Split('|');
        return parts.Length >= 2 && parts[1].Trim() == Version.ToString(CultureInfo.InvariantCulture);
    }

    public static bool TryParseInt(string? text, out int value) =>
        int.TryParse(text?.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out value);

    public static bool TryParseLong(string? text, out long value) =>
        long.TryParse(text?.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out value);
}
