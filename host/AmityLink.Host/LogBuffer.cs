namespace AmityLink.Host;

/// <summary>Одна запись журнала: время, направление и текст.</summary>
public sealed class LogEntry
{
    public LogEntry(DateTime time, string direction, string text)
    {
        Time = time;
        Direction = direction;
        Text = text;
    }

    public DateTime Time { get; }

    public string Direction { get; }

    public string Text { get; }

    /// <summary>Время для колонки журнала.</summary>
    public string TimeText => Time.ToString("HH:mm:ss");

    public override string ToString() => $"[{TimeText}] {Direction}: {Text}";
}

/// <summary>
/// Кольцевой журнал событий. Заполняется из сетевых потоков, читается интерфейсом.
/// Все методы потокобезопасны.
/// </summary>
public sealed class LogBuffer
{
    private readonly object _gate = new();
    private readonly List<LogEntry> _items = new();
    private readonly int _maxEntries;

    public LogBuffer(int maxEntries = 2000)
    {
        _maxEntries = Math.Max(50, maxEntries);
    }

    /// <summary>Новая запись (может прийти из любого потока).</summary>
    public event Action<LogEntry>? EntryAdded;

    /// <summary>Журнал очищен.</summary>
    public event Action? Cleared;

    public int Count
    {
        get
        {
            lock (_gate) return _items.Count;
        }
    }

    public int MaxEntries => _maxEntries;

    public void Add(string direction, string text)
    {
        LogEntry entry;
        lock (_gate)
        {
            entry = new LogEntry(DateTime.Now, direction, text);
            _items.Add(entry);
            if (_items.Count > _maxEntries)
            {
                _items.RemoveRange(0, _items.Count - _maxEntries);
            }
        }

        EntryAdded?.Invoke(entry);
    }

    public void Clear()
    {
        lock (_gate) _items.Clear();
        Cleared?.Invoke();
    }

    public IReadOnlyList<LogEntry> Snapshot()
    {
        lock (_gate) return _items.ToArray();
    }
}
