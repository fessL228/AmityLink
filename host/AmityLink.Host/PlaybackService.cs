using System.Globalization;

namespace AmityLink.Host;

/// <summary>
/// Состояние системного проигрывателя Windows 11 (GSMTC, требуется Windows 10 19041+).
/// Хост опрашивает сессии, рассылает PLAYBACK клиентам 102+ и исполняет их команды
/// PLAYER только для текущего трека: номер поколения служит ручкой трека, устаревшие
/// команды отбрасываются.
///
/// Опрос дешёвый: менеджер GSMTC кэшируется (пересоздаётся только при сбое), запрос
/// свойств трека ограничен по времени, а позиция при воспроизведении экстраполируется
/// от LastUpdatedTime, поэтому прогресс не замирает, даже если GSMTC перестал обновлять
/// Position (известный случай Windows Media Player). Позиция рассылается не чаще раза
/// в секунду; после команд seek/toggle/prev/next порог сбрасывается — отражение действия
/// не ждёт искусственной паузы. Команда применяется только к сессии, выданной вместе
/// с поколением, на которое ссылается планшет.
/// </summary>
public sealed class PlaybackService
{
    /// <summary>Минимальный интервал между рассылками позиции, монотонные миллисекунды.</summary>
    internal const long MinPositionBroadcastIntervalMs = 1000;

    private readonly LogBuffer _log;
    private readonly IPlaybackSource _source;
    private readonly SemaphoreSlim _pollGate = new(1, 1);
    private readonly object _gate = new();
    private int _generation;
    private string _identity = string.Empty;
    private int _playing;
    private long _elapsedSec;
    private long _durationSec;
    private int _seekable;
    private string _title = string.Empty;
    private string _status = "проигрыватель ещё не опрашивался";
    private bool _hasActiveSession;
    private bool _everSent;
    private bool _unsupported;
    private object? _currentSessionKey; // сессия текущего поколения для команд PLAYER
    private long _lastPosBroadcastMs; // монотонные мс последней рассылки позиции
    private long _lastBroadcastElapsedSec = -1; // позиция, ушедшая в последней рассылке
    private bool _forcePositionDue; // команда/новый трек: рассылать позицию без паузы

    /// <summary>Источник времени UTC для экстраполяции позиции; подменяется в тестах.</summary>
    internal Func<DateTimeOffset> NowUtc { get; set; } = () => DateTimeOffset.UtcNow;

    /// <summary>Монотонные миллисекунды для порога рассылки; подменяется в тестах.</summary>
    internal Func<long> MonotonicMs { get; set; } = () => Environment.TickCount64;

    public PlaybackService(LogBuffer log) : this(log, new GsmcPlaybackSource()) { }

    internal PlaybackService(LogBuffer log, IPlaybackSource source)
    {
        _log = log;
        _source = source;
    }

    /// <summary>Состояние проигрывателя изменилось: нужно переслать PLAYBACK клиентам расширений.</summary>
    public event Action? Changed;

    /// <summary>Номер поколения — ручка текущего трека для команд PLAYER.</summary>
    public int CurrentGeneration
    {
        get
        {
            lock (_gate) return _generation;
        }
    }

    /// <summary>Текущее состояние для окна хоста.</summary>
    public string StatusText
    {
        get
        {
            lock (_gate) return _status;
        }
    }

    /// <summary>Есть ли активный трек (непустой заголовок).</summary>
    public bool HasTrack
    {
        get
        {
            lock (_gate) return _title.Length > 0;
        }
    }

    /// <summary>Готовая строка протокола для моментального снимка.</summary>
    public string CurrentFrame
    {
        get
        {
            lock (_gate) return Protocol.Playback(_generation, _playing == 1, (int)_elapsedSec, (int)_durationSec, _seekable == 1, _title);
        }
    }

    /// <summary>Опрашивает GSMTC и рассылает изменения. Вызывается по таймеру из любого потока.</summary>
    public void Poll()
    {
        if (!OperatingSystem.IsWindowsVersionAtLeast(10, 0, 19041))
        {
            lock (_gate)
            {
                if (!_unsupported)
                {
                    _unsupported = true;
                    _status = "GSMTC недоступен: нужна Windows 10 версии 19041 или новее";
                }
            }

            return;
        }

        if (!_pollGate.Wait(0)) return;
        _ = RunPollCoreAsync();
    }

    private async Task RunPollCoreAsync()
    {
        try
        {
            await PollCoreAsync();
        }
        finally
        {
            _pollGate.Release();
        }
    }

    /// <summary>
    /// Команда планшета PLAYER|generation|seek|секунды либо PLAYER|generation|toggle/prev/next.
    /// Команда исполняется только для текущего поколения (текущего трека) и только для
    /// сессии, выданной вместе с этим поколением: при гонке опроса команда не применится
    /// к другой сессии. После команды порог рассылки позиции сбрасывается и выполняется
    /// немедленный опрос.
    /// </summary>
    public void HandleCommand(int generation, string action, string? secondsText)
    {
        int generationNow;
        bool hasActive;
        object? sessionKey;
        lock (_gate)
        {
            generationNow = _generation;
            hasActive = _hasActiveSession;
            sessionKey = _currentSessionKey;
        }

        if (generation != generationNow)
        {
            _log.Add("СИСТЕМА",
                $"проигрыватель: команда {action} с поколением {generation} устарела (текущее {generationNow}) — игнорируется");
            return;
        }

        if (!hasActive)
        {
            _log.Add("СИСТЕМА", "проигрыватель: команда без активного трека — игнорируется");
            return;
        }

        switch (action)
        {
            case "seek":
                if (secondsText == null ||
                    !double.TryParse(secondsText, NumberStyles.Float, CultureInfo.InvariantCulture, out var seconds) ||
                    !double.IsFinite(seconds) || seconds < 0 || seconds > int.MaxValue)
                {
                    _log.Add("СИСТЕМА", $"проигрыватель: некорректный seek «{secondsText}»");
                    return;
                }

                ResetPositionThrottle();
                _ = RunCommandAsync(() => _source.SeekAsync(sessionKey, seconds),
                    string.Format(CultureInfo.InvariantCulture, "seek {0} c", seconds));
                break;
            case "toggle":
                ResetPositionThrottle();
                _ = RunCommandAsync(() => _source.TogglePlayPauseAsync(sessionKey), "toggle");
                break;
            case "prev":
                ResetPositionThrottle();
                _ = RunCommandAsync(() => _source.SkipPreviousAsync(sessionKey), "prev");
                break;
            case "next":
                ResetPositionThrottle();
                _ = RunCommandAsync(() => _source.SkipNextAsync(sessionKey), "next");
                break;
            default:
                _log.Add("СИСТЕМА", $"проигрыватель: неизвестная команда «{action}»");
                break;
        }
    }

    internal async Task PollCoreAsync()
    {
        try
        {
            var snapshot = await _source.FetchAsync();
            if (snapshot == null)
            {
                UpdateFromUnavailable();
                return;
            }

            var playing = snapshot.Playing ? 1 : 0;
            var elapsed = PlaybackTimeline.EstimateElapsedSec(
                snapshot.Playing, snapshot.Position, snapshot.PositionUpdatedUtc, NowUtc(), snapshot.Duration);
            var duration = (long)Math.Floor(snapshot.Duration.TotalSeconds);
            elapsed = Math.Clamp(elapsed, 0, int.MaxValue);
            duration = Math.Clamp(duration, 0, int.MaxValue);
            var seekable = snapshot.Seekable ? 1 : 0;
            var identity = snapshot.AppId + "\u0001" + snapshot.Title + "\u0001" + snapshot.Artist;

            var broadcast = false;
            lock (_gate)
            {
                _hasActiveSession = true;
                _currentSessionKey = snapshot.SessionKey; // ключ сессии, к которой относится поколение
                var identityChanged = _identity != identity;
                if (identityChanged)
                {
                    _generation = _generation >= int.MaxValue ? 1 : _generation + 1;
                    _lastPosBroadcastMs = 0;
                    _lastBroadcastElapsedSec = -1;
                    _forcePositionDue = true; // новый трек: позиция рассылается без паузы
                }

                var nowMs = MonotonicMs();
                var positionDue = _forcePositionDue || PlaybackTimeline.IsPositionBroadcastDue(
                    snapshot.Playing, elapsed, _lastBroadcastElapsedSec, nowMs, _lastPosBroadcastMs, MinPositionBroadcastIntervalMs);
                var changed = identityChanged || _playing != playing || _seekable != seekable ||
                              _durationSec != duration || positionDue;

                // Снимок держим свежим, даже когда рассылка позиции ждёт порог:
                // подключившийся клиент получает актуальную позицию сразу.
                _elapsedSec = elapsed;

                if (changed || !_everSent)
                {
                    _identity = identity;
                    _playing = playing;
                    _durationSec = duration;
                    _seekable = seekable;
                    _title = snapshot.Title;
                    _status = string.Format(CultureInfo.InvariantCulture, "{0} — {1}",
                        snapshot.AppId,
                        snapshot.Title.Length == 0 ? "без названия" : snapshot.Title);
                    if (positionDue || !_everSent)
                    {
                        _lastPosBroadcastMs = nowMs;
                        _lastBroadcastElapsedSec = elapsed;
                    }

                    if (positionDue) _forcePositionDue = false;
                    _everSent = true;
                    broadcast = true;
                }
            }

            if (broadcast)
            {
                Changed?.Invoke();
            }
        }
        catch (Exception ex)
        {
            lock (_gate)
            {
                _status = "проигрыватель недоступен: " + ex.Message;
            }
        }
    }

    private void UpdateFromUnavailable()
    {
        var broadcast = false;
        lock (_gate)
        {
            _hasActiveSession = false;
            _currentSessionKey = null;
            var identityChanged = _identity.Length > 0;
            if (identityChanged)
            {
                _generation = _generation >= int.MaxValue ? 1 : _generation + 1;
            }

            var changed = identityChanged || !_everSent || _playing != 0 || _seekable != 0 ||
                          _durationSec != 0 || _elapsedSec != 0 || _title.Length != 0;
            if (changed)
            {
                _identity = string.Empty;
                _playing = 0;
                _elapsedSec = 0;
                _durationSec = 0;
                _seekable = 0;
                _title = string.Empty;
                _status = "ничего не воспроизводится";
                _everSent = true;
                broadcast = true;
            }
        }

        if (broadcast)
        {
            Changed?.Invoke();
        }
    }

    /// <summary>Сбрасывает порог рассылки позиции: следующий опрос рассылает её без паузы в 1 секунду.</summary>
    private void ResetPositionThrottle()
    {
        lock (_gate)
        {
            _forcePositionDue = true;
        }
    }

    private async Task RunCommandAsync(Func<Task<bool>> command, string label)
    {
        try
        {
            var ok = await command();
            _log.Add("СИСТЕМА", $"проигрыватель: {label} — {(ok ? "выполнено" : "отклонено")}");
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", $"проигрыватель: {label} — ошибка {ex.Message}");
        }

        // Сразу отражаем результат (seek/пауза/новый трек), не дожидаясь следующего тика таймера.
        Poll();
    }
}
