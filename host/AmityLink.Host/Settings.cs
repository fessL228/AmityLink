using System.Globalization;
using System.IO;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace AmityLink.Host;

public sealed class Settings
{
    public int TcpPort { get; set; } = Protocol.DefaultTcpPort;

    public int DiscoveryPort { get; set; } = Protocol.DefaultDiscoveryPort;

    /// <summary>Пусто — используется имя компьютера из Windows.</summary>
    public string HostName { get; set; } = string.Empty;

    /// <summary>Запускать сервер сразу при старте приложения.</summary>
    public bool AutoStart { get; set; } = true;

    public AlarmSettings Alarm { get; set; } = new();

    public CalendarSettings Calendar { get; set; } = new();

    public List<MacroDefinition> Macros { get; set; } = new();

    /// <summary>Погода Open-Meteo (без ключа API). Выключена по умолчанию.</summary>
    public WeatherSettings Weather { get; set; } = new();

    /// <summary>Новости из выбранных RSS-лент. Пустой список — новости выключены.</summary>
    public RssSettings Rss { get; set; } = new();

    /// <summary>Приём заметок с планшета: папка для PNG.</summary>
    public NotesSettings Notes { get; set; } = new();

    /// <summary>Передача файлов с планшетом: папка приёма.</summary>
    public FilesSettings Files { get; set; } = new();
}

public sealed class AlarmSettings
{
    /// <summary>Время в формате ЧЧ:ММ.</summary>
    public string Time { get; set; } = "07:00";

    public bool Enabled { get; set; }

    /// <summary>Дата включения будильника, «гггг-мм-дд».</summary>
    public string StartDate { get; set; } = string.Empty;
}

public sealed class CalendarSettings
{
    /// <summary>Необязательный адрес iCalendar (.ics). Пусто — внешний календарь выключен.</summary>
    public string IcsUrl { get; set; } = string.Empty;

    public List<CalendarEventDefinition> Events { get; set; } = new();
}

public sealed class CalendarEventDefinition
{
    public int Year { get; set; }

    public int Month { get; set; }

    public int Day { get; set; }

    public string Text { get; set; } = string.Empty;

    [JsonIgnore]
    public string DateText => string.Format(CultureInfo.InvariantCulture, "{0:0000}-{1:00}-{2:00}", Year, Month, Day);
}

public sealed class MacroDefinition
{
    public string Id { get; set; } = string.Empty;

    public string Label { get; set; } = string.Empty;

    /// <summary>Имя пиксельной иконки клиента: play, browser, music, term, light, lock.</summary>
    public string Icon { get; set; } = "play";

    /// <summary>Пока поддерживается только «process».</summary>
    public string Kind { get; set; } = "process";

    public string File { get; set; } = string.Empty;

    public string Args { get; set; } = string.Empty;
}

/// <summary>Погода Open-Meteo. Координаты либо название места для геокодирования.</summary>
public sealed class WeatherSettings
{
    public bool Enabled { get; set; }

    public double Latitude { get; set; }

    public double Longitude { get; set; }

    /// <summary>Необязательное название места: используется, когда координаты не заданы.</summary>
    public string Location { get; set; } = string.Empty;
}

/// <summary>Выбранные пользователем RSS-ленты (только локальный выбор, без учётных данных).</summary>
public sealed class RssSettings
{
    public List<string> Feeds { get; set; } = new();
}

/// <summary>Папка для сохранения заметок. Пусто — «Notes» рядом с EXE.</summary>
public sealed class NotesSettings
{
    public string Directory { get; set; } = string.Empty;
}

/// <summary>Папка приёма файлов с планшета. Пусто — «Inbox» рядом с EXE; относительный путь — от EXE.</summary>
public sealed class FilesSettings
{
    public string Directory { get; set; } = string.Empty;
}

/// <summary>Чтение и запись settings.json рядом с исполняемым файлом.</summary>
public sealed class SettingsStore
{
    /// <summary>Ограничение числа RSS-лент: сетевые запросы ограничены.</summary>
    public const int MaxRssFeeds = 8;

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        PropertyNameCaseInsensitive = true,
        WriteIndented = true,
        ReadCommentHandling = JsonCommentHandling.Skip,
        AllowTrailingCommas = true,
        Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    private readonly object _gate = new();
    private Settings _current = new();

    public SettingsStore(string? path = null)
    {
        FilePath = string.IsNullOrWhiteSpace(path)
            ? Path.Combine(AppContext.BaseDirectory, "settings.json")
            : path!;
    }

    public string FilePath { get; }

    public Settings Current
    {
        get
        {
            lock (_gate) return _current;
        }
    }

    /// <summary>Текст последней ошибки чтения или записи настроек (null — ошибок не было).</summary>
    public string? LastError { get; private set; }

    public void Load()
    {
        lock (_gate)
        {
            LastError = null;
            if (File.Exists(FilePath))
            {
                try
                {
                    var json = File.ReadAllText(FilePath);
                    var loaded = JsonSerializer.Deserialize<Settings>(json, JsonOptions);
                    if (loaded != null)
                    {
                        Normalize(loaded);
                        _current = loaded;
                        return;
                    }

                    LastError = "файл настроек пуст, применены значения по умолчанию";
                }
                catch (Exception ex)
                {
                    LastError = "не удалось прочитать settings.json: " + ex.Message;
                }
            }

            _current = CreateDefault();
            try
            {
                SaveCore();
            }
            catch (Exception ex)
            {
                LastError = (LastError == null ? string.Empty : LastError + "; ") + "не удалось записать settings.json: " + ex.Message;
            }
        }
    }

    /// <summary>Сохраняет настройки. Возвращает false и пишет LastError, если запись не удалась.</summary>
    public bool Save()
    {
        lock (_gate)
        {
            try
            {
                SaveCore();
                LastError = null;
                return true;
            }
            catch (Exception ex)
            {
                LastError = "не удалось записать settings.json: " + ex.Message;
                return false;
            }
        }
    }

    private void SaveCore()
    {
        var directory = Path.GetDirectoryName(FilePath);
        if (!string.IsNullOrEmpty(directory)) Directory.CreateDirectory(directory);

        var json = JsonSerializer.Serialize(_current, JsonOptions);
        var temp = FilePath + ".tmp";
        File.WriteAllText(temp, json);
        File.Move(temp, FilePath, true);
    }

    private static void Normalize(Settings settings)
    {
        if (settings.TcpPort is < 1 or > 65535) settings.TcpPort = Protocol.DefaultTcpPort;
        if (settings.DiscoveryPort is < 1 or > 65535) settings.DiscoveryPort = Protocol.DefaultDiscoveryPort;
        settings.HostName = (settings.HostName ?? string.Empty).Trim();
        settings.Alarm ??= new AlarmSettings();
        settings.Alarm.Time = string.IsNullOrWhiteSpace(settings.Alarm.Time) ? "07:00" : settings.Alarm.Time.Trim();
        settings.Alarm.StartDate = (settings.Alarm.StartDate ?? string.Empty).Trim();
        settings.Calendar ??= new CalendarSettings();
        settings.Calendar.IcsUrl = (settings.Calendar.IcsUrl ?? string.Empty).Trim();
        settings.Calendar.Events ??= new List<CalendarEventDefinition>();
        settings.Macros ??= new List<MacroDefinition>();
        settings.Weather ??= new WeatherSettings();
        settings.Rss ??= new RssSettings();
        settings.Notes ??= new NotesSettings();
        settings.Files ??= new FilesSettings();

        if (double.IsNaN(settings.Weather.Latitude) || settings.Weather.Latitude is < -90 or > 90)
        {
            settings.Weather.Latitude = 0;
        }

        if (double.IsNaN(settings.Weather.Longitude) || settings.Weather.Longitude is < -180 or > 180)
        {
            settings.Weather.Longitude = 0;
        }

        settings.Weather.Location = (settings.Weather.Location ?? string.Empty).Trim();
        settings.Notes.Directory = (settings.Notes.Directory ?? string.Empty).Trim();
        settings.Files.Directory = (settings.Files.Directory ?? string.Empty).Trim();

        settings.Rss.Feeds ??= new List<string>();
        var feeds = new List<string>();
        var seenFeeds = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var feed in settings.Rss.Feeds)
        {
            var trimmed = (feed ?? string.Empty).Trim();
            if (trimmed.Length == 0 || !seenFeeds.Add(trimmed)) continue;
            if (Uri.TryCreate(trimmed, UriKind.Absolute, out var uri) &&
                (uri.Scheme == Uri.UriSchemeHttp || uri.Scheme == Uri.UriSchemeHttps))
            {
                feeds.Add(trimmed);
            }
        }

        if (feeds.Count > MaxRssFeeds) feeds = feeds.Take(MaxRssFeeds).ToList();
        settings.Rss.Feeds = feeds;

        foreach (var item in settings.Calendar.Events)
        {
            item.Text = (item.Text ?? string.Empty).Trim();
        }

        settings.Calendar.Events.RemoveAll(e => string.IsNullOrWhiteSpace(e.Text));

        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var macros = new List<MacroDefinition>();
        foreach (var macro in settings.Macros)
        {
            macro.Id = (macro.Id ?? string.Empty).Trim();
            if (macro.Id.Length == 0 || !seen.Add(macro.Id)) continue;
            macro.Label = (macro.Label ?? string.Empty).Trim();
            macro.Icon = string.IsNullOrWhiteSpace(macro.Icon) ? "play" : macro.Icon.Trim();
            macro.Kind = string.IsNullOrWhiteSpace(macro.Kind) ? "process" : macro.Kind.Trim();
            macro.File = (macro.File ?? string.Empty).Trim();
            macro.Args = (macro.Args ?? string.Empty).Trim();
            macros.Add(macro);
        }

        settings.Macros = macros;
    }

    private static Settings CreateDefault()
    {
        var settings = new Settings();
        settings.Calendar.Events.Add(new CalendarEventDefinition
        {
            Year = DateTime.Today.Year,
            Month = DateTime.Today.Month,
            Day = Math.Min(12, DateTime.DaysInMonth(DateTime.Today.Year, DateTime.Today.Month)),
            Text = "Проверка связи AmityLink",
        });

        settings.Macros.Add(new MacroDefinition
        {
            Id = "1",
            Label = "Блокнот",
            Icon = "term",
            Kind = "process",
            File = "notepad.exe",
            Args = string.Empty,
        });

        return settings;
    }
}
