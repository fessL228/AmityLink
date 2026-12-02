using System.Globalization;

namespace AmityLink.Host;

/// <summary>
/// Состояние будильника хоста. Сам хост не звонит: он хранит настройку,
/// отдаёт её планшету в TIME/ALARM и фиксирует ALARM_ACK в журнале.
/// </summary>
public sealed class AlarmService
{
    private readonly object _gate = new();
    private TimeSpan _time = new(7, 0, 0);
    private bool _enabled;
    private DateTime _startDate = DateTime.Today;

    /// <summary>Настройка изменилась (включение, выключение, новое время).</summary>
    public event Action? Changed;

    public TimeSpan Time
    {
        get
        {
            lock (_gate) return _time;
        }
    }

    public bool Enabled
    {
        get
        {
            lock (_gate) return _enabled;
        }
    }

    public DateTime StartDate
    {
        get
        {
            lock (_gate) return _startDate;
        }
    }

    /// <summary>Поле alarmHHMM для протокола; пустая строка — будильник выключен.</summary>
    public string Hhmm
    {
        get
        {
            lock (_gate) return _enabled ? Protocol.FormatAlarmHhmm(_time) : string.Empty;
        }
    }

    /// <summary>Время для интерфейса: «07:30».</summary>
    public string DisplayTime
    {
        get
        {
            lock (_gate) return string.Format(CultureInfo.InvariantCulture, "{0:00}:{1:00}", _time.Hours, _time.Minutes);
        }
    }

    /// <summary>Загружает сохранённое состояние без события Changed.</summary>
    public void Load(AlarmSettings settings)
    {
        var start = DateTime.Today;
        if (!string.IsNullOrWhiteSpace(settings.StartDate) &&
            DateTime.TryParseExact(settings.StartDate.Trim(), "yyyy-MM-dd", CultureInfo.InvariantCulture,
                DateTimeStyles.None, out var parsed))
        {
            start = parsed.Date;
        }

        var time = Protocol.TryParseAlarmText(settings.Time, out var parsedTime)
            ? parsedTime
            : new TimeSpan(7, 0, 0);

        lock (_gate)
        {
            _time = new TimeSpan(time.Hours, time.Minutes, 0);
            _enabled = settings.Enabled;
            _startDate = start;
        }
    }

    public AlarmSettings ToSettings()
    {
        lock (_gate)
        {
            return new AlarmSettings
            {
                Time = string.Format(CultureInfo.InvariantCulture, "{0:00}:{1:00}", _time.Hours, _time.Minutes),
                Enabled = _enabled,
                StartDate = _startDate.ToString("yyyy-MM-dd", CultureInfo.InvariantCulture),
            };
        }
    }

    /// <summary>
    /// Устанавливает время и состояние. При включении дата начала становится сегодняшней,
    /// при изменении времени у включённого будильника дата сохраняется.
    /// </summary>
    public void Set(TimeSpan time, bool enabled)
    {
        var changed = false;
        lock (_gate)
        {
            var normalized = new TimeSpan(Math.Clamp(time.Hours, 0, 23), Math.Clamp(time.Minutes, 0, 59), 0);
            if (normalized != _time)
            {
                _time = normalized;
                changed = true;
            }

            if (enabled != _enabled)
            {
                if (enabled) _startDate = DateTime.Today;
                _enabled = enabled;
                changed = true;
            }
        }

        if (changed) Changed?.Invoke();
    }
}
