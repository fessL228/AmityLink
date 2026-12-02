using Ical.Net;
using Ical.Net.CalendarComponents;
using Ical.Net.DataTypes;
using Ical.Net.Evaluation;
using NodaTime;

namespace AmityLink.Host;

/// <summary>
/// Чистый разбор фида Google iCalendar (.ics) в события AmityLink: без сети и без журнала,
/// ошибки возвращаются списком предупреждений (без URL и секретов).
/// Обрабатывает VTIMEZONE/TZID (IANA), RRULE/RDATE/EXDATE, переносы и отмены экземпляров
/// (RECURRENCE-ID + STATUS:CANCELLED), круглосуточные и многодневные события.
/// </summary>
public static class GoogleIcsParser
{
    private const int MaxUnmatchedIncrements = 20_000;
    private const int MaxWarnings = 32;
    private const int MaxWarningLength = 200;
    private const string DefaultSummary = "Событие";

    /// <summary>Результат разбора одного фида.</summary>
    public sealed class FeedSnapshot
    {
        /// <summary>Разобранные календари — нужны для развёртки месяцев за пределами горизонта.</summary>
        public required IReadOnlyList<Calendar> Calendars { get; init; }

        /// <summary>События, материализованные в окне [windowStart; windowEndExclusive).</summary>
        public required IReadOnlyList<CalendarEventItem> Items { get; init; }

        /// <summary>Предупреждения разбора (без URL).</summary>
        public required IReadOnlyList<string> Warnings { get; init; }

        /// <summary>Число VEVENT в фиде.</summary>
        public required int EventCount { get; init; }
    }

    /// <summary>Разбирает фид и материализует события в окне [windowStart; windowEndExclusive).</summary>
    public static FeedSnapshot BuildSnapshot(string icsText, DateTime windowStart, DateTime windowEndExclusive, string? localTzId)
    {
        var warnings = new List<string>();
        var tzId = ResolveTzId(localTzId);
        var calendars = LoadCalendars(icsText, warnings);
        var occurrences = new List<Occurrence>();

        foreach (var calendar in calendars)
        {
            CollectOccurrences(calendar, windowStart, windowEndExclusive, tzId, occurrences, warnings);
        }

        var items = MapToItems(occurrences, ToUnspecified(windowStart).Date, ToUnspecified(windowEndExclusive).Date, tzId, warnings);

        return new FeedSnapshot
        {
            Calendars = calendars,
            Items = items,
            Warnings = warnings.ToArray(),
            EventCount = calendars.Sum(c => c.Events.Count),
        };
    }

    /// <summary>
    /// Разворачивает повторения для одного месяца из уже разобранных календарей
    /// (используется для месяцев за пределами материализованного горизонта).
    /// </summary>
    public static List<CalendarEventItem> ExpandMonth(IReadOnlyList<Calendar> calendars, int year, int month, string? localTzId)
    {
        var warnings = new List<string>();
        var tzId = ResolveTzId(localTzId);
        var monthStart = new DateTime(year, month, 1, 0, 0, 0, DateTimeKind.Unspecified);
        var monthEndExclusive = monthStart.AddMonths(1);
        var occurrences = new List<Occurrence>();

        foreach (var calendar in calendars)
        {
            CollectOccurrences(calendar, monthStart, monthEndExclusive, tzId, occurrences, warnings);
        }

        return MapToItems(occurrences, monthStart, monthEndExclusive, tzId, warnings);
    }

    /// <summary>Разбивает текст на блоки VCALENDAR и разбирает каждый блок.</summary>
    private static List<Calendar> LoadCalendars(string icsText, List<string> warnings)
    {
        var calendars = new List<Calendar>();
        foreach (var block in SplitVCalendarBlocks(icsText))
        {
            try
            {
                var calendar = Calendar.Load(block);
                if (calendar != null)
                {
                    calendars.Add(calendar);
                }
                else
                {
                    AddWarning(warnings, "не удалось разобрать блок VCALENDAR");
                }
            }
            catch (Exception ex)
            {
                AddWarning(warnings, "не удалось разобрать .ics: " + SafeText(ex.Message));
            }
        }

        return calendars;
    }

    /// <summary>
    /// Собирает вхождения событий календаря, пересекающие окно [windowStart; windowEndExclusive).
    /// Переносы и отмены экземпляров обрабатываются по (UID, RECURRENCE-ID), как в ical.net:
    /// исходное вхождение заменяется правкой, отменённые экземпляры не показываются.
    /// </summary>
    private static void CollectOccurrences(Calendar calendar, DateTime windowStart, DateTime windowEndExclusive, string tzId, List<Occurrence> target, List<string> warnings)
    {
        var start = new CalDateTime(ToUnspecified(windowStart), tzId, hasTime: true);
        var end = new CalDateTime(ToUnspecified(windowEndExclusive), tzId, hasTime: true);
        var options = new EvaluationOptions { MaxUnmatchedIncrementsLimit = MaxUnmatchedIncrements };

        // (UID, RECURRENCE-ID) -> компонент с последней правкой экземпляра.
        // Дефолтный компаратор кортежа сравнивает строки по Ordinal — как и раньше с StringComparer.Ordinal.
        var overrides = new Dictionary<(string Uid, long RecurrenceIdUtcTicks), CalendarEvent>();
        foreach (var ev in calendar.Events)
        {
            var rid = RecurrenceIdOf(ev);
            if (rid == null || !TryUtcTicks(rid, out var ticks)) continue;

            var key = (ev.Uid ?? string.Empty, ticks);
            if (overrides.TryGetValue(key, out var existing))
            {
                if (existing.Sequence < ev.Sequence) overrides[key] = ev;
            }
            else
            {
                overrides[key] = ev;
            }
        }

        // Основные события (без RECURRENCE-ID): серии и разовые.
        foreach (var ev in calendar.Events)
        {
            if (RecurrenceIdOf(ev) != null) continue;
            if (!ev.IsActive) continue; // серия полностью отменена

            foreach (var occurrence in SafeGetOccurrences(ev, start, end, options, warnings))
            {
                if (!TryUtcTicks(occurrence.Period.StartTime, out var ticks)) continue;
                if (overrides.ContainsKey((ev.Uid ?? string.Empty, ticks))) continue; // экземпляр заменён правкой
                target.Add(occurrence);
            }
        }

        // Экземпляры с правками: заменяют исходные, если не отменены.
        foreach (var pair in overrides)
        {
            var ev = pair.Value;
            if (!ev.IsActive) continue; // отмена экземпляра

            foreach (var occurrence in SafeGetOccurrences(ev, start, end, options, warnings))
            {
                target.Add(occurrence);
            }
        }
    }

    /// <summary>RECURRENCE-ID конкретного экземпляра (без THISANDFUTURE — это отдельная серия).</summary>
    private static CalDateTime? RecurrenceIdOf(CalendarEvent ev)
        => ev.RecurrenceIdentifier is { Range: RecurrenceRange.ThisInstance } r ? r.StartTime : null;

    private static IEnumerable<Occurrence> SafeGetOccurrences(CalendarEvent ev, CalDateTime start, CalDateTime end, EvaluationOptions options, List<string> warnings)
    {
        try
        {
            // GetOccurrences возвращает упорядоченные вхождения (включая пересекающие начало окна);
            // TakeWhileBefore ограничивает развёртку бесконечных серий.
            return ev.GetOccurrences(start, options).TakeWhileBefore(end).ToList();
        }
        catch (Exception ex)
        {
            AddWarning(warnings, "событие пропущено: " + SafeText(ex.Message));
            return Array.Empty<Occurrence>();
        }
    }

    /// <summary>Превращает вхождения в события по дням: по одному элементу на каждый день, который покрывает событие.</summary>
    private static List<CalendarEventItem> MapToItems(IEnumerable<Occurrence> occurrences, DateTime windowStartDate, DateTime windowEndExclusiveDate, string tzId, List<string> warnings)
    {
        var items = new List<CalendarEventItem>();
        // Дедупликация по (UID, экземпляр, день): повторяющиеся VEVENT в фиде схлопываются,
        // независимые одновременные события (разные UID) не теряются.
        var seen = new HashSet<(string Uid, long InstanceUtcTicks, long DayTicks)>();

        foreach (var occurrence in occurrences)
        {
            if (occurrence.Source is not CalendarEvent source) continue;
            if (!source.IsActive) continue;
            if (!TryUtcTicks(occurrence.Period.StartTime, out var instanceTicks)) continue;

            DateTime startLocal;
            DateTime endLocal;
            try
            {
                startLocal = ToLocalWallClock(occurrence.Period.StartTime, tzId);
                endLocal = occurrence.Period.EffectiveEndTime is { } endCal
                    ? ToLocalWallClock(endCal, tzId)
                    : startLocal;
            }
            catch (Exception ex)
            {
                AddWarning(warnings, "событие пропущено (пояс времени): " + SafeText(ex.Message));
                continue;
            }

            var uid = source.Uid ?? string.Empty;
            var summary = CleanSummary(source.Summary);
            var allDay = source.IsAllDay;

            var day = startLocal.Date;
            var endDay = endLocal.Date;
            var includeEndDay = endLocal.TimeOfDay != TimeSpan.Zero;

            while (day < endDay || (day == endDay && includeEndDay))
            {
                if (day >= windowStartDate && day < windowEndExclusiveDate)
                {
                    var key = (uid, instanceTicks, day.Ticks);
                    if (seen.Add(key))
                    {
                        items.Add(new CalendarEventItem(day.Year, day.Month, day.Day, summary, remote: true, instanceTicks, allDay));
                    }
                }

                if (day >= endDay) break; // защита от бесконечного цикла при испорченных данных
                day = day.AddDays(1);
            }
        }

        items.Sort(CalendarEventOrder.Compare);
        return items;
    }

    /// <summary>Локальное «настенное» время для показа: VALUE=DATE без пересчёта, плавающее — как есть, остальное — в пояс хоста.</summary>
    private static DateTime ToLocalWallClock(CalDateTime value, string tzId)
    {
        if (!value.HasTime) return value.Value.Date;
        if (value.IsFloating) return value.Value;
        return value.ToTimeZone(tzId).Value;
    }

    private static bool TryUtcTicks(CalDateTime value, out long ticks)
    {
        ticks = 0;
        try
        {
            ticks = value.AsUtc.Ticks;
            return true;
        }
        catch (Exception)
        {
            return false;
        }
    }

    private static string CleanSummary(string? summary)
    {
        var text = Protocol.CleanText(summary);
        return text.Length == 0 ? DefaultSummary : text;
    }

    private static string ResolveTzId(string? localTzId)
    {
        if (!string.IsNullOrWhiteSpace(localTzId)) return localTzId!;
        try
        {
            return DateTimeZoneProviders.Tzdb.GetSystemDefault().Id;
        }
        catch (Exception)
        {
            return "UTC";
        }
    }

    private static DateTime ToUnspecified(DateTime value)
        => value.Kind == DateTimeKind.Unspecified ? value : DateTime.SpecifyKind(value, DateTimeKind.Unspecified);

    private static void AddWarning(List<string> warnings, string text)
    {
        if (warnings.Count >= MaxWarnings) return;
        warnings.Add(SafeText(text));
    }

    private static string SafeText(string text)
        => text.Length <= MaxWarningLength ? text : text[..MaxWarningLength];

    private static IEnumerable<string> SplitVCalendarBlocks(string icsText)
    {
        var lines = UnfoldLines(icsText);
        var blocks = new List<string>();
        string? current = null;

        foreach (var rawLine in lines)
        {
            var line = rawLine.Trim();
            if (line.Length == 0) continue;

            if (line.Equals("BEGIN:VCALENDAR", StringComparison.OrdinalIgnoreCase))
            {
                current = "BEGIN:VCALENDAR";
                continue;
            }

            if (current != null)
            {
                current += "\r\n" + line;
                if (line.Equals("END:VCALENDAR", StringComparison.OrdinalIgnoreCase))
                {
                    blocks.Add(current);
                    current = null;
                }
            }
        }

        if (blocks.Count == 0 && !string.IsNullOrWhiteSpace(icsText))
        {
            // Фид без явных границ VCALENDAR — пробуем разобрать целиком.
            blocks.Add(icsText);
        }

        return blocks;
    }

    private static List<string> UnfoldLines(string content)
    {
        var result = new List<string>();
        var normalized = content.Replace("\r\n", "\n").Replace('\r', '\n');
        foreach (var line in normalized.Split('\n'))
        {
            if (line.Length > 0 && (line[0] == ' ' || line[0] == '\t') && result.Count > 0)
            {
                result[^1] += line[1..];
            }
            else
            {
                result.Add(line);
            }
        }

        return result;
    }
}

/// <summary>Устойчивый порядок событий: дата, затем время начала (тики UTC), затем текст.</summary>
internal static class CalendarEventOrder
{
    public static int Compare(CalendarEventItem left, CalendarEventItem right)
    {
        var byDate = left.Year != right.Year ? left.Year.CompareTo(right.Year)
            : left.Month != right.Month ? left.Month.CompareTo(right.Month)
            : left.Day.CompareTo(right.Day);
        if (byDate != 0) return byDate;

        var byTick = left.StartTickUtc.CompareTo(right.StartTickUtc);
        if (byTick != 0) return byTick;

        return string.Compare(left.Text, right.Text, StringComparison.CurrentCulture);
    }
}
