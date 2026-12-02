using System.Globalization;
using Windows.Foundation;
using Windows.Media.Control;

namespace AmityLink.Host;

/// <summary>
/// Состояние системного проигрывателя Windows 11 (GSMTC, требуется Windows 10 19041+).
/// Хост опрашивает сессии, рассылает PLAYBACK клиентам 102+ и исполняет их команды
/// PLAYER только для текущего трека: номер поколения служит ручкой трека, устаревшие
/// команды отбрасываются.
/// </summary>
public sealed class PlaybackService
{
    private readonly LogBuffer _log;
    private readonly SemaphoreSlim _pollGate = new(1, 1);
    private readonly object _gate = new();
    private GlobalSystemMediaTransportControlsSession? _current;
    private int _generation;
    private string _identity = string.Empty;
    private int _playing;
    private long _elapsedSec;
    private long _durationSec;
    private int _seekable;
    private string _title = string.Empty;
    private string _status = "проигрыватель ещё не опрашивался";
    private DateTime _lastPosBroadcast = DateTime.MinValue;
    private bool _everSent;
    private bool _unsupported;

    public PlaybackService(LogBuffer log)
    {
        _log = log;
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
        _ = PollCoreAsync();
    }

    /// <summary>
    /// Команда планшета PLAYER|generation|seek|секунды либо PLAYER|generation|toggle/prev/next.
    /// Команда исполняется только для текущего поколения (текущего трека).
    /// </summary>
    public void HandleCommand(int generation, string action, string? secondsText)
    {
        if (generation != CurrentGeneration)
        {
            _log.Add("СИСТЕМА",
                $"проигрыватель: команда {action} с поколением {generation} устарела (текущее {CurrentGeneration}) — игнорируется");
            return;
        }

        GlobalSystemMediaTransportControlsSession? session;
        lock (_gate) session = _current;
        if (session == null)
        {
            _log.Add("СИСТЕМА", "проигрыватель: команда без активного трека — игнорируется");
            return;
        }

        switch (action)
        {
            case "seek":
                if (secondsText == null ||
                    !double.TryParse(secondsText, NumberStyles.Float, CultureInfo.InvariantCulture, out var seconds) ||
                    double.IsNaN(seconds) || seconds < 0)
                {
                    _log.Add("СИСТЕМА", $"проигрыватель: некорректный seek «{secondsText}»");
                    return;
                }

                _ = RunCommandAsync(session,
                    () => session.TryChangePlaybackPositionAsync((long)(seconds * 10_000_000)),
                    string.Format(CultureInfo.InvariantCulture, "seek {0} c", seconds));
                break;
            case "toggle":
                _ = RunCommandAsync(session, session.TryTogglePlayPauseAsync, "toggle");
                break;
            case "prev":
                _ = RunCommandAsync(session, session.TrySkipPreviousAsync, "prev");
                break;
            case "next":
                _ = RunCommandAsync(session, session.TrySkipNextAsync, "next");
                break;
            default:
                _log.Add("СИСТЕМА", $"проигрыватель: неизвестная команда «{action}»");
                break;
        }
    }

    private async Task PollCoreAsync()
    {
        try
        {
            var manager = await GlobalSystemMediaTransportControlsSessionManager.RequestAsync();
            var sessions = manager.GetSessions();

            GlobalSystemMediaTransportControlsSession? selected = null;
            GlobalSystemMediaTransportControlsSession? paused = null;
            GlobalSystemMediaTransportControlsSession? other = null;
            foreach (var session in sessions)
            {
                GlobalSystemMediaTransportControlsSessionPlaybackInfo? info = null;
                try
                {
                    info = session.GetPlaybackInfo();
                }
                catch (Exception)
                {
                    // сессия успела закрыться — пропускаем
                }

                var status = info?.PlaybackStatus ?? GlobalSystemMediaTransportControlsSessionPlaybackStatus.Closed;
                if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing)
                {
                    selected = session;
                    break;
                }

                if (status == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Paused && paused == null)
                {
                    paused = session;
                }

                if (status != GlobalSystemMediaTransportControlsSessionPlaybackStatus.Closed && other == null)
                {
                    other = session;
                }
            }

            selected ??= paused ?? other;
            if (selected == null)
            {
                UpdateFromUnavailable();
                return;
            }

            GlobalSystemMediaTransportControlsSessionPlaybackInfo? info2 = null;
            GlobalSystemMediaTransportControlsSessionTimelineProperties? timeline = null;
            GlobalSystemMediaTransportControlsSessionMediaProperties? properties = null;
            try
            {
                info2 = selected.GetPlaybackInfo();
                timeline = selected.GetTimelineProperties();
            }
            catch (Exception)
            {
                // сессия закрылась между выбором и опросом
            }

            if (info2 == null)
            {
                UpdateFromUnavailable();
                return;
            }

            try
            {
                properties = await selected.TryGetMediaPropertiesAsync();
            }
            catch (Exception)
            {
                // свойства недоступны — используем пустые
            }

            var title = string.IsNullOrWhiteSpace(properties?.Title) ? properties?.Artist ?? string.Empty : properties!.Title ?? string.Empty;
            var artist = properties?.Artist ?? string.Empty;
            var identity = selected.SourceAppUserModelId + "\u0001" + title + "\u0001" + artist;

            var playing = info2.PlaybackStatus == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing ? 1 : 0;
            var elapsed = timeline != null ? (long)Math.Floor(timeline.Position.TotalSeconds) : 0;
            var duration = timeline != null ? (long)Math.Floor(timeline.EndTime.TotalSeconds) : 0;
            elapsed = Math.Clamp(elapsed, 0, int.MaxValue);
            duration = Math.Clamp(duration, 0, int.MaxValue);
            var seekable = info2.Controls?.IsPlaybackPositionEnabled == true ? 1 : 0;

            var broadcast = false;
            lock (_gate)
            {
                _current = selected;
                var identityChanged = _identity != identity;
                if (identityChanged)
                {
                    _generation = _generation >= int.MaxValue ? 1 : _generation + 1;
                    _lastPosBroadcast = DateTime.MinValue;
                }

                var now = DateTime.UtcNow;
                var positionChanged = playing == 1 && Math.Abs(elapsed - _elapsedSec) >= 1;
                var positionDue = positionChanged && (now - _lastPosBroadcast).TotalSeconds >= 5;
                var changed = identityChanged || _playing != playing || _seekable != seekable ||
                              _durationSec != duration || positionDue;

                if (changed || !_everSent)
                {
                    _identity = identity;
                    _playing = playing;
                    _elapsedSec = elapsed;
                    _durationSec = duration;
                    _seekable = seekable;
                    _title = title;
                    _status = string.Format(CultureInfo.InvariantCulture, "{0} — {1}",
                        selected.SourceAppUserModelId,
                        title.Length == 0 ? "без названия" : title);
                    _lastPosBroadcast = positionDue ? now : _lastPosBroadcast;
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
        finally
        {
            _pollGate.Release();
        }
    }

    private void UpdateFromUnavailable()
    {
        var broadcast = false;
        lock (_gate)
        {
            _current = null;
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

    private async Task RunCommandAsync(GlobalSystemMediaTransportControlsSession session, Func<IAsyncOperation<bool>> command, string label)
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
    }
}
