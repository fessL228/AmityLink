using AmityLink.Host;
using Ical.Net;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Тесты чистого разбора Google .ics. Ожидания построены для пояса Europe/Moscow
/// (UTC+3 круглый год), чтобы не зависеть от пояса машины.
/// </summary>
public class GoogleIcsParserTests
{
    private const string Moscow = "Europe/Moscow";

    private static string LoadFixture(string name)
        => File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "Fixtures", name));

    private static Dictionary<int, List<string>> ByDay(IEnumerable<CalendarEventItem> items)
    {
        var map = new Dictionary<int, List<string>>();
        foreach (var item in items)
        {
            if (!map.TryGetValue(item.Day, out var list))
            {
                map.Add(item.Day, list = new List<string>());
            }

            list.Add(item.Text);
        }

        return map;
    }

    [Fact]
    public void December_2026_has_expected_days()
    {
        var snapshot = GoogleIcsParser.BuildSnapshot(
            LoadFixture("GoogleSample.ics"),
            new DateTime(2026, 12, 1),
            new DateTime(2027, 1, 1),
            Moscow);

        var byDay = ByDay(snapshot.Items);

        Assert.Equal(new[] { "Через месяц", "Ежедневная серия", "Разовая встреча" }, byDay[1]);
        Assert.Equal(new[] { "Через месяц", "Перенесённая встреча" }, byDay[2]);
        Assert.Equal(new[] { "Ежедневная серия", "Серия с отменой" }, byDay[3]);
        Assert.Equal(new[] { "Одновременное A", "Одновременное B" }, byDay[4]);
        Assert.Equal(new[] { "Целый день", "Серия с отменой" }, byDay[5]);
        Assert.Equal(new[] { "UTC вечер" }, byDay[7]);
        Assert.Equal(new[] { "Плавающее время" }, byDay[8]);
        Assert.Equal(new[] { "Многодневный" }, byDay[10]);
        Assert.Equal(new[] { "Многодневный" }, byDay[11]);
        Assert.Equal(new[] { "Многодневный" }, byDay[12]);
        Assert.Equal(new[] { "Ежегодная" }, byDay[25]);
        Assert.Equal(new[] { "Последнее число" }, byDay[31]);

        // Событий на этих днях быть не должно.
        Assert.DoesNotContain(6, byDay.Keys);
        Assert.DoesNotContain(9, byDay.Keys);
        Assert.DoesNotContain(13, byDay.Keys); // DTEND исключителен: многодневный заканчивается 12-го
    }

    [Fact]
    public void Simultaneous_events_are_not_lost_and_duplicates_collapse()
    {
        var snapshot = GoogleIcsParser.BuildSnapshot(
            LoadFixture("GoogleSample.ics"),
            new DateTime(2026, 12, 1),
            new DateTime(2027, 1, 1),
            Moscow);

        var day4 = snapshot.Items.Where(e => e.Day == 4).ToList();

        // «Дубль A» — повторный VEVENT с тем же UID, что «Одновременное A»: схлопывается.
        Assert.Equal(2, day4.Count);
        Assert.Single(day4, e => e.Text == "Одновременное A");
        Assert.Single(day4, e => e.Text == "Одновременное B");
        Assert.DoesNotContain(day4, e => e.Text == "Дубль A");
    }

    [Fact]
    public void Overrides_replace_and_cancelled_instances_disappear()
    {
        var snapshot = GoogleIcsParser.BuildSnapshot(
            LoadFixture("GoogleSample.ics"),
            new DateTime(2026, 12, 1),
            new DateTime(2027, 1, 1),
            Moscow);

        // Перенос: 2-го числа в 09:00 заменён на 18:00 — «Ежедневная серия» 2-го отсутствует.
        Assert.DoesNotContain(snapshot.Items, e => e.Day == 2 && e.Text == "Ежедневная серия");
        Assert.Contains(snapshot.Items, e => e.Day == 2 && e.Text == "Перенесённая встреча");

        // Отмена экземпляра: 4-го числа «Серия с отменой» отсутствует, 3-го и 5-го — есть.
        Assert.DoesNotContain(snapshot.Items, e => e.Day == 4 && e.Text == "Серия с отменой");
        Assert.Contains(snapshot.Items, e => e.Day == 3 && e.Text == "Серия с отменой");
        Assert.Contains(snapshot.Items, e => e.Day == 5 && e.Text == "Серия с отменой");

        // Полностью отменённая серия не показывается вовсе.
        Assert.DoesNotContain(snapshot.Items, e => e.Text == "Отменённая серия");
        Assert.DoesNotContain(snapshot.Items, e => e.Text == "Отменённый экземпляр");
    }

    [Fact]
    public void All_day_and_multi_day_events_span_correct_days()
    {
        var snapshot = GoogleIcsParser.BuildSnapshot(
            LoadFixture("GoogleSample.ics"),
            new DateTime(2026, 12, 1),
            new DateTime(2027, 1, 1),
            Moscow);

        Assert.Contains(snapshot.Items, e => e.Day == 5 && e.Text == "Целый день" && e.AllDay);
        Assert.Equal(3, snapshot.Items.Count(e => e.Text == "Многодневный" && e.AllDay));
        Assert.Contains(snapshot.Items, e => e.Day == 1 && e.Text == "Разовая встреча" && !e.AllDay);
    }

    [Fact]
    public void Utc_event_shifts_to_host_day()
    {
        // 2026-12-06 21:00 UTC = 2026-12-07 00:00 в Москве.
        var snapshot = GoogleIcsParser.BuildSnapshot(
            LoadFixture("GoogleSample.ics"),
            new DateTime(2026, 12, 1),
            new DateTime(2027, 1, 1),
            Moscow);

        Assert.DoesNotContain(snapshot.Items, e => e.Day == 6 && e.Text == "UTC вечер");
        Assert.Contains(snapshot.Items, e => e.Day == 7 && e.Text == "UTC вечер");
    }

    [Fact]
    public void Month_overlap_event_appears_in_both_months()
    {
        var fixture = LoadFixture("GoogleSample.ics");

        // Ноябрь: событие 30-го числа (22:00 — 02:00 следующего дня).
        var november = GoogleIcsParser.BuildSnapshot(fixture, new DateTime(2026, 11, 1), new DateTime(2026, 12, 1), Moscow);
        Assert.Contains(november.Items, e => e.Day == 30 && e.Text == "Через месяц");

        // Декабрь: то же событие 1-го и 2-го числа.
        var december = GoogleIcsParser.BuildSnapshot(fixture, new DateTime(2026, 12, 1), new DateTime(2027, 1, 1), Moscow);
        Assert.Contains(december.Items, e => e.Day == 1 && e.Text == "Через месяц");
        Assert.Contains(december.Items, e => e.Day == 2 && e.Text == "Через месяц");
    }

    [Fact]
    public void Recurrence_monthly_bymonthday_skips_short_months()
    {
        var snapshot = GoogleIcsParser.BuildSnapshot(
            LoadFixture("GoogleSample.ics"),
            new DateTime(2026, 12, 1),
            new DateTime(2027, 1, 1),
            Moscow);

        // BYMONTHDAY=31: в декабре есть 31-е — событие показывается.
        Assert.Contains(snapshot.Items, e => e.Day == 31 && e.Text == "Последнее число");
    }

    [Fact]
    public void ExpandMonth_expands_far_months_on_demand()
    {
        var snapshot = GoogleIcsParser.BuildSnapshot(
            LoadFixture("GoogleSample.ics"),
            new DateTime(2026, 12, 1),
            new DateTime(2027, 1, 1),
            Moscow);

        // Декабрь 2027 — далеко за горизонтом: серия с COUNT уже закончилась, годовые остались.
        var items = GoogleIcsParser.ExpandMonth(snapshot.Calendars, 2027, 12, Moscow);

        Assert.Contains(items, e => e.Day == 25 && e.Text == "Ежегодная");
        Assert.Contains(items, e => e.Day == 31 && e.Text == "Последнее число");
        Assert.DoesNotContain(items, e => e.Text == "Ежедневная серия");
        Assert.DoesNotContain(items, e => e.Text == "Разовая встреча");
    }

    [Fact]
    public void Feed_with_multiple_vcalendars_is_merged()
    {
        const string ics =
            "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//EN\r\n" +
            "BEGIN:VEVENT\r\nDTSTART;TZID=Europe/Moscow:20261201T090000\r\nDTEND;TZID=Europe/Moscow:20261201T100000\r\n" +
            "UID:one@test\r\nSUMMARY:Первый календарь\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n" +
            "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//EN\r\n" +
            "BEGIN:VEVENT\r\nDTSTART;TZID=Europe/Moscow:20261201T110000\r\nDTEND;TZID=Europe/Moscow:20261201T120000\r\n" +
            "UID:two@test\r\nSUMMARY:Второй календарь\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";

        var snapshot = GoogleIcsParser.BuildSnapshot(ics, new DateTime(2026, 12, 1), new DateTime(2027, 1, 1), Moscow);

        Assert.Contains(snapshot.Items, e => e.Text == "Первый календарь");
        Assert.Contains(snapshot.Items, e => e.Text == "Второй календарь");
    }

    [Fact]
    public void Unknown_timezone_skips_only_that_event()
    {
        const string ics =
            "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//EN\r\n" +
            "BEGIN:VEVENT\r\nDTSTART;TZID=Europe/Moscow:20261201T090000\r\nDTEND;TZID=Europe/Moscow:20261201T100000\r\n" +
            "UID:good@test\r\nSUMMARY:Хорошее\r\nEND:VEVENT\r\n" +
            "BEGIN:VEVENT\r\nDTSTART;TZID=Europe/NonExistent:20261202T090000\r\nDTEND;TZID=Europe/NonExistent:20261202T100000\r\n" +
            "UID:bad@test\r\nSUMMARY:Плохое\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";

        var snapshot = GoogleIcsParser.BuildSnapshot(ics, new DateTime(2026, 12, 1), new DateTime(2027, 1, 1), Moscow);

        Assert.Contains(snapshot.Items, e => e.Text == "Хорошее");
        Assert.DoesNotContain(snapshot.Items, e => e.Text == "Плохое");
        Assert.NotEmpty(snapshot.Warnings);
    }

    [Fact]
    public void Dst_zones_are_converted_to_host_wall_clock()
    {
        // Берлин летом (CEST, UTC+2) и в дни перехода на зимнее/летнее время.
        const string ics =
            "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//EN\r\n" +
            "BEGIN:VEVENT\r\nDTSTART;TZID=Europe/Berlin:20260715T100000\r\nDTEND;TZID=Europe/Berlin:20260715T110000\r\n" +
            "UID:summer@test\r\nSUMMARY:Летнее\r\nEND:VEVENT\r\n" +
            "BEGIN:VEVENT\r\nDTSTART;TZID=Europe/Berlin:20260329T003000\r\nDTEND;TZID=Europe/Berlin:20260329T010000\r\n" +
            "UID:spring@test\r\nSUMMARY:Переход на летнее\r\nEND:VEVENT\r\n" +
            "BEGIN:VEVENT\r\nDTSTART;TZID=Europe/Berlin:20261025T023000\r\nDTEND;TZID=Europe/Berlin:20261025T033000\r\n" +
            "UID:fall@test\r\nSUMMARY:Переход на зимнее\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";

        var snapshot = GoogleIcsParser.BuildSnapshot(ics, new DateTime(2026, 1, 1), new DateTime(2027, 1, 1), Moscow);

        // 15.07 10:00 CEST = 11:00 MSK — тот же день.
        Assert.Contains(snapshot.Items, e => e.Day == 15 && e.Month == 7 && e.Text == "Летнее");
        // 29.03 00:30 CET = 02:30 MSK — тот же день.
        Assert.Contains(snapshot.Items, e => e.Day == 29 && e.Month == 3 && e.Text == "Переход на летнее");
        // 25.10 02:30 (часы переводятся назад) = 03:30 MSK — тот же день.
        Assert.Contains(snapshot.Items, e => e.Day == 25 && e.Month == 10 && e.Text == "Переход на зимнее");
    }
}
