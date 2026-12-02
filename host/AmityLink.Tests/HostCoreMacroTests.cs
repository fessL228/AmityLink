using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Интеграционный тест пути сохранения макросов в HostCore: запись в settings.json
/// через SettingsStore, обновление MacroRunner и рассылка определений (без запуска).
/// </summary>
public class HostCoreMacroTests
{
    private static (SettingsStore Store, HostCore Core, LogBuffer Log) Create(string directory)
    {
        var store = new SettingsStore(Path.Combine(directory, "settings.json"));
        store.Load();
        var log = new LogBuffer(500);
        var core = new HostCore(store, log);
        return (store, core, log);
    }

    [Fact]
    public void SaveMacros_persists_through_settings_store_and_updates_runner()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amitylink-macro-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (store, core, _) = Create(directory);
            var macros = new List<MacroDefinition>
            {
                new() { Id = "1", Label = "Блокнот", Icon = "term", Kind = "process", File = "notepad.exe", Args = "" },
                new() { Id = "2", Label = "Калькулятор", Icon = "play", Kind = "process", File = "calc.exe", Args = "" },
            };

            var error = core.SaveMacros(macros);
            Assert.Null(error);

            Assert.Equal(2, store.Current.Macros.Count);
            Assert.Equal(2, core.Macros.Macros.Count);
            Assert.Equal("Блокнот", core.Macros.Macros[0].Label);

            // Запись реально попала на диск рядом с файлом настроек.
            Assert.True(File.Exists(store.FilePath));
            var json = File.ReadAllText(store.FilePath);
            Assert.Contains("notepad.exe", json);
        }
        finally
        {
            Directory.Delete(directory, true);
        }
    }

    [Fact]
    public void SaveMacros_rejects_invalid_list_and_keeps_previous_settings()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amitylink-macro-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (store, core, _) = Create(directory);
            var previous = store.Current.Macros.Count;

            var error = core.SaveMacros(new List<MacroDefinition>
            {
                new() { Id = "1", Label = "Дубликат", Icon = "play", Kind = "process", File = "a.exe" },
                new() { Id = "1", Label = "Дубликат", Icon = "play", Kind = "process", File = "b.exe" },
            });

            Assert.NotNull(error);
            Assert.Equal(previous, store.Current.Macros.Count); // прежний список не тронут
        }
        finally
        {
            Directory.Delete(directory, true);
        }
    }

    [Fact]
    public void SaveMacros_preserves_legacy_non_canonical_id_present_in_settings()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amitylink-macro-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (store, core, _) = Create(directory);
            // Legacy-запись с нечисловым id уже лежит в settings.json — её сохраняют как есть.
            store.Current.Macros.Add(new MacroDefinition
            {
                Id = "legacy-9", Label = "Старая", Icon = "x", Kind = "", File = "tool.exe", Args = "-v",
            });

            var error = core.SaveMacros(new List<MacroDefinition>
            {
                new() { Id = "legacy-9", Label = "Старая", Icon = "x", Kind = "", File = "tool.exe", Args = "-v" },
                new() { Id = "1", Label = "Блокнот", Icon = "play", Kind = "process", File = "notepad.exe", Args = "" },
            });

            Assert.Null(error);
            Assert.Equal(2, store.Current.Macros.Count);
            Assert.Equal("legacy-9", store.Current.Macros[0].Id); // id не переименован
            Assert.Equal("x", store.Current.Macros[0].Icon); // legacy-иконка сохранена
            Assert.Equal("process", store.Current.Macros[0].Kind);
        }
        finally
        {
            Directory.Delete(directory, true);
        }
    }

    [Fact]
    public void SaveMacros_rejects_new_non_canonical_id_and_keeps_previous_settings()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amitylink-macro-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (store, core, _) = Create(directory);
            var previous = store.Current.Macros.Count;

            // Новый id, которого не было в settings.json: «abc» планшет не примет,
            // «001» планшет превратит в «1» и кнопка станет неактивной.
            var error = core.SaveMacros(new List<MacroDefinition>
            {
                new() { Id = "abc", Label = "Плохой", Icon = "play", Kind = "process", File = "a.exe" },
            });

            Assert.NotNull(error);
            Assert.Contains("0..99999", error);

            var error2 = core.SaveMacros(new List<MacroDefinition>
            {
                new() { Id = "001", Label = "Плохой", Icon = "play", Kind = "process", File = "a.exe" },
            });
            Assert.NotNull(error2);

            Assert.Equal(previous, store.Current.Macros.Count); // прежний список не тронут
        }
        finally
        {
            Directory.Delete(directory, true);
        }
    }

    [Fact]
    public void SaveMacros_rejects_edited_legacy_id_to_non_canonical()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amitylink-macro-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (store, core, _) = Create(directory);
            store.Current.Macros.Add(new MacroDefinition
            {
                Id = "legacy-9", Label = "Старая", Icon = "x", Kind = "process", File = "tool.exe",
            });

            // Пользователь изменил id legacy-записи на «xyz»: это уже новая строка,
            // id обязан быть каноническим.
            var error = core.SaveMacros(new List<MacroDefinition>
            {
                new() { Id = "xyz", Label = "Старая", Icon = "x", Kind = "process", File = "tool.exe" },
            });

            Assert.NotNull(error);
        }
        finally
        {
            Directory.Delete(directory, true);
        }
    }

    [Fact]
    public void TabletMacros_filters_non_canonical_ids_and_caps_at_six()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amitylink-macro-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (_, core, _) = Create(directory);
            var macros = new List<MacroDefinition>
            {
                new() { Id = "1", Label = "Один", Icon = "play", Kind = "process", File = "a.exe" },
                new() { Id = "abc", Label = "Плохой", Icon = "play", Kind = "process", File = "b.exe" },
                new() { Id = "001", Label = "С нулём", Icon = "play", Kind = "process", File = "c.exe" },
                new() { Id = "2", Label = "Два", Icon = "play", Kind = "process", File = "d.exe" },
            };
            core.Macros.SetMacros(macros); // внутренний путь минуя валидацию — как legacy-настройки

            var tablet = core.TabletMacros();

            Assert.Equal(2, tablet.Count);
            Assert.All(tablet, macro => Assert.True(MacroEditing.IsCanonicalId(macro.Id)));
            Assert.Equal(new[] { "1", "2" }, tablet.Select(m => m.Id));
        }
        finally
        {
            Directory.Delete(directory, true);
        }
    }

    [Fact]
    public void TabletMacros_caps_usable_ids_at_six()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amitylink-macro-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (_, core, _) = Create(directory);
            var macros = Enumerable.Range(0, 8)
                .Select(i => new MacroDefinition
                {
                    Id = i.ToString(System.Globalization.CultureInfo.InvariantCulture),
                    Label = "Кнопка",
                    Icon = "play",
                    Kind = "process",
                    File = "a.exe",
                })
                .ToList();
            core.Macros.SetMacros(macros);

            var tablet = core.TabletMacros();

            Assert.Equal(6, tablet.Count);
            Assert.Equal("0", tablet[0].Id);
            Assert.Equal("5", tablet[^1].Id);
        }
        finally
        {
            Directory.Delete(directory, true);
        }
    }
}
