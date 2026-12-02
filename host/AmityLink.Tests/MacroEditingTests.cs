using System.Globalization;
using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Проверка чистой логики редактора макросов: лимит шести кнопок, уникальность id,
/// иконки, сохранение legacy-записей и выбор свободного id.
/// </summary>
public class MacroEditingTests
{
    private static MacroDefinition Macro(string id = "1", string file = "notepad.exe", string? icon = "play", string? kind = "process")
        => new()
        {
            Id = id,
            Label = "Кнопка",
            Icon = icon ?? string.Empty,
            Kind = kind ?? string.Empty,
            File = file,
            Args = string.Empty,
        };

    [Fact]
    public void Validate_accepts_up_to_six_macros()
    {
        var list = Enumerable.Range(1, 6).Select(i => Macro(i.ToString(CultureInfo.InvariantCulture))).ToList();
        Assert.Null(MacroEditing.Validate(list));
    }

    [Fact]
    public void Validate_rejects_more_than_six()
    {
        var list = Enumerable.Range(1, 7).Select(i => Macro(i.ToString(CultureInfo.InvariantCulture))).ToList();
        var error = MacroEditing.Validate(list);
        Assert.NotNull(error);
        Assert.Contains("6", error);
    }

    [Fact]
    public void Validate_rejects_empty_and_duplicate_ids()
    {
        Assert.NotNull(MacroEditing.Validate(new[] { Macro("") }));
        Assert.NotNull(MacroEditing.Validate(new[] { Macro("1"), Macro("1") }));
        // Регистр не важен: «1» и «1 » — дубликат после обрезки.
        Assert.NotNull(MacroEditing.Validate(new[] { Macro("1"), Macro(" 1") }));
    }

    [Fact]
    public void Validate_rejects_empty_file_and_unknown_kind()
    {
        Assert.NotNull(MacroEditing.Validate(new[] { Macro("1", file: string.Empty) }));
        Assert.NotNull(MacroEditing.Validate(new[] { Macro("1", kind: "shell") }));
    }

    [Fact]
    public void Validate_accepts_legacy_icon_and_empty_icon_default()
    {
        Assert.Null(MacroEditing.Validate(new[] { Macro("1", icon: "term") }));
        Assert.Null(MacroEditing.Validate(new[] { Macro("1", icon: "старая-иконка") }));
        Assert.Null(MacroEditing.Validate(new[] { Macro("1", icon: string.Empty) }));
    }

    [Fact]
    public void KnownIcons_contains_tablet_set()
    {
        Assert.Equal(
            new[] { "play", "browser", "music", "term", "light", "lock" },
            MacroEditing.KnownIcons);
    }

    [Fact]
    public void Normalize_keeps_legacy_ids_and_records()
    {
        var list = new[]
        {
            new MacroDefinition { Id = "legacy-7", Label = "Старая", Icon = "незнакомая", Kind = "process", File = "a.exe", Args = "x" },
            new MacroDefinition { Id = "1", Label = "Блокнот", Icon = "", Kind = "", File = "notepad.exe", Args = "" },
        };

        var result = MacroEditing.Normalize(list);

        Assert.Equal(2, result.Count);
        Assert.Equal("legacy-7", result[0].Id);
        Assert.Equal("незнакомая", result[0].Icon); // legacy-иконка сохраняется как была
        Assert.Equal("a.exe", result[0].File);
        Assert.Equal("x", result[0].Args);
        Assert.Equal("Блокнот", result[1].Label);
        Assert.Equal("play", result[1].Icon); // пустая иконка получает значение по умолчанию
        Assert.Equal("process", result[1].Kind);
    }

    [Fact]
    public void Normalize_removes_duplicate_ids_keeping_first()
    {
        var result = MacroEditing.Normalize(new[]
        {
            Macro("1", file: "first.exe"),
            Macro("1", file: "second.exe"),
        });

        var single = Assert.Single(result);
        Assert.Equal("first.exe", single.File);
    }

    [Theory]
    [InlineData(new int[0], "1")]
    [InlineData(new[] { 1, 2, 3 }, "4")]
    [InlineData(new[] { 2, 3, 4 }, "1")]
    [InlineData(new[] { 1, 2, 3, 4, 5, 6 }, "7")]
    public void NextFreeId_picks_smallest_free_slot(int[] used, string expected)
    {
        var macros = used.Select(i => Macro(i.ToString(CultureInfo.InvariantCulture))).ToList();
        Assert.Equal(expected, MacroEditing.NextFreeId(macros));
    }

    [Theory]
    [InlineData("0", true)]
    [InlineData("1", true)]
    [InlineData("99999", true)]
    [InlineData("100000", false)] // больше старшего id планшета
    [InlineData("abc", false)]    // не число
    [InlineData("", false)]
    [InlineData(" 1", false)]     // пробелы
    [InlineData("1 ", false)]
    [InlineData("01", false)]     // ведущий ноль: планшет ответит «1», кнопка неактивна
    [InlineData("001", false)]
    [InlineData("+1", false)]     // знак
    [InlineData("-1", false)]
    [InlineData("1.0", false)]
    public void IsCanonicalId_enforces_tablet_id_rules(string id, bool expected)
    {
        Assert.Equal(expected, MacroEditing.IsCanonicalId(id));
    }

    [Fact]
    public void ValidateIds_allows_canonical_and_legacy_ids()
    {
        var list = new[]
        {
            Macro("1", file: "a.exe"),
            new MacroDefinition { Id = "legacy-9", Label = "Старая", Icon = "x", Kind = "process", File = "b.exe" },
        };

        Assert.Null(MacroEditing.ValidateIds(list, new[] { "legacy-9" }));
    }

    [Fact]
    public void ValidateIds_rejects_new_non_canonical_id()
    {
        var error = MacroEditing.ValidateIds(
            new[] { Macro("abc", file: "a.exe") },
            legacyIds: new[] { "1" });

        Assert.NotNull(error);
        Assert.Contains("0..99999", error);

        // «001» — не канонический: планшет превратит его в «1».
        var error2 = MacroEditing.ValidateIds(
            new[] { Macro("001", file: "a.exe") },
            legacyIds: new[] { "1" });
        Assert.NotNull(error2);
    }

    [Fact]
    public void ValidateIds_rejects_case_change_of_legacy_non_canonical_id()
    {
        // «ABC» — уже не та строка, что в settings.json («abc»): это правка,
        // а правка не-канонического id запрещена.
        var error = MacroEditing.ValidateIds(
            new[] { Macro("ABC", file: "b.exe") },
            legacyIds: new[] { "abc" });
        Assert.NotNull(error);
    }
}
