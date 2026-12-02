using Windows.Foundation;
using Windows.Media.Control;

namespace AmityLink.Host;

/// <summary>
/// Источник состояния проигрывателя для PlaybackService. Боевая реализация опрашивает
/// GSMTC (Windows 10 19041+); тесты подставляют фиктивный источник без реального
/// воспроизведения.
/// </summary>
internal interface IPlaybackSource
{
    /// <summary>Снимок состояния на момент опроса; null — активного проигрывателя нет.</summary>
    Task<PlaybackSnapshot?> FetchAsync();

    /// <summary>
    /// Команды применяются только к сессии, выданной в snapshot.SessionKey: если к моменту
    /// исполнения активная сессия сменилась, команда отклоняется (false).
    /// </summary>
    Task<bool> SeekAsync(object? sessionKey, double seconds);
    Task<bool> TogglePlayPauseAsync(object? sessionKey);
    Task<bool> SkipPreviousAsync(object? sessionKey);
    Task<bool> SkipNextAsync(object? sessionKey);
}

/// <summary>Снимок состояния системного проигрывателя на момент опроса.</summary>
internal sealed class PlaybackSnapshot
{
    public bool Playing { get; init; }
    public TimeSpan Position { get; init; }
    public DateTimeOffset PositionUpdatedUtc { get; init; }
    public TimeSpan Duration { get; init; }
    public bool Seekable { get; init; }
    public string AppId { get; init; } = string.Empty;
    public string Title { get; init; } = string.Empty;
    public string Artist { get; init; } = string.Empty;

    /// <summary>Ручка сессии для команд PLAYER: действие применяется только к этой сессии.</summary>
    public object? SessionKey { get; init; }
}

/// <summary>
/// Опрос GSMTC. Живой менеджер сессий кэшируется без периодического пересоздания
/// (GetSessions() возвращает свежий список) и пересоздаётся только при сбое опроса.
/// Запрос свойств трека ограничен по времени и отменяется, при сбое для той же сессии
/// повторно используются кэшированные заголовок и исполнитель — поколение не дёргается.
/// </summary>
internal sealed class GsmcPlaybackSource : IPlaybackSource
{
    /// <summary>Предел ожидания TryGetMediaPropertiesAsync, чтобы не держать шлюз опроса.</summary>
    private const int MediaPropertiesTimeoutMs = 500;

    /// <summary>Предел ожидания RequestAsync (только когда менеджер отсутствует).</summary>
    private const int ManagerRequestTimeoutMs = 2000;

    private GlobalSystemMediaTransportControlsSessionManager? _manager;
    private GlobalSystemMediaTransportControlsSession? _active;
    private string _cachedAppId = string.Empty;
    private string _cachedTitle = string.Empty;
    private string _cachedArtist = string.Empty;

    public async Task<PlaybackSnapshot?> FetchAsync()
    {
        try
        {
            return await FetchCoreAsync();
        }
        catch (Exception)
        {
            // Менеджер мог умереть — пересоздадим на следующем опросе. Синхронные
            // GetPlaybackInfo/GetTimelineProperties отменить нельзя: если «зависнет»
            // служба SMTC целиком, опрос застрянет до её возврата (предел WinRT).
            _manager = null;
            return null;
        }
    }

    private async Task<PlaybackSnapshot?> FetchCoreAsync()
    {
        var manager = await GetManagerAsync();
        if (manager == null) return null;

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
            _active = null;
            return null;
        }

        GlobalSystemMediaTransportControlsSessionPlaybackInfo? info2 = null;
        GlobalSystemMediaTransportControlsSessionTimelineProperties? timeline = null;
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
            _active = null;
            return null;
        }

        GlobalSystemMediaTransportControlsSessionMediaProperties? properties = null;
        try
        {
            properties = await FetchMediaPropertiesBoundedAsync(selected);
        }
        catch (Exception)
        {
            properties = null; // сбой свойств — используем кэш для той же сессии
        }

        var sameSession = ReferenceEquals(_active, selected);
        var appId = selected.SourceAppUserModelId ?? string.Empty;
        var title = string.IsNullOrWhiteSpace(properties?.Title) ? properties?.Artist ?? string.Empty : properties!.Title ?? string.Empty;
        var artist = properties?.Artist ?? string.Empty;

        if (properties != null)
        {
            _cachedAppId = appId;
            _cachedTitle = title;
            _cachedArtist = artist;
        }
        else if (sameSession)
        {
            // Транзиентный сбой/таймаут свойств: для той же сессии сохраняем прежние
            // заголовок и исполнителя, чтобы не потерять название трека и не дёргать поколение.
            appId = _cachedAppId;
            title = _cachedTitle;
            artist = _cachedArtist;
        }

        _active = selected;
        return new PlaybackSnapshot
        {
            Playing = info2.PlaybackStatus == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing,
            Position = timeline?.Position ?? TimeSpan.Zero,
            PositionUpdatedUtc = timeline?.LastUpdatedTime ?? default,
            Duration = timeline?.EndTime ?? TimeSpan.Zero,
            Seekable = info2.Controls?.IsPlaybackPositionEnabled == true,
            AppId = appId,
            Title = title,
            Artist = artist,
            SessionKey = selected,
        };
    }

    public Task<bool> SeekAsync(object? sessionKey, double seconds) =>
        RunCommand(sessionKey, session => session.TryChangePlaybackPositionAsync((long)(seconds * 10_000_000)));

    public Task<bool> TogglePlayPauseAsync(object? sessionKey) =>
        RunCommand(sessionKey, session => session.TryTogglePlayPauseAsync());

    public Task<bool> SkipPreviousAsync(object? sessionKey) =>
        RunCommand(sessionKey, session => session.TrySkipPreviousAsync());

    public Task<bool> SkipNextAsync(object? sessionKey) =>
        RunCommand(sessionKey, session => session.TrySkipNextAsync());

    /// <summary>
    /// Живой менеджер кэшируется без периодического обновления: GetSessions() возвращает
    /// свежий список сессий. RequestAsync вызывается только когда менеджера нет, с пределом
    /// ожидания — сбой не держит шлюз опроса.
    /// </summary>
    private async Task<GlobalSystemMediaTransportControlsSessionManager?> GetManagerAsync()
    {
        if (_manager != null) return _manager;

        try
        {
            var op = GlobalSystemMediaTransportControlsSessionManager.RequestAsync();
            var requestTask = op.AsTask();
            if (await Task.WhenAny(requestTask, Task.Delay(ManagerRequestTimeoutMs)) != requestTask)
            {
                try { op.Cancel(); } catch (Exception) { }
                return null;
            }

            _manager = await requestTask;
        }
        catch (Exception)
        {
            _manager = null; // попробуем получить менеджер на следующем опросе
        }

        return _manager;
    }

    /// <summary>Запрос свойств с пределом ожидания; при таймауте операция отменяется и возвращается null.</summary>
    private static async Task<GlobalSystemMediaTransportControlsSessionMediaProperties?> FetchMediaPropertiesBoundedAsync(
        GlobalSystemMediaTransportControlsSession session)
    {
        var op = session.TryGetMediaPropertiesAsync();
        var fetchTask = op.AsTask();
        if (await Task.WhenAny(fetchTask, Task.Delay(MediaPropertiesTimeoutMs)) != fetchTask)
        {
            try { op.Cancel(); } catch (Exception) { }
            return null;
        }

        return await fetchTask;
    }

    private async Task<bool> RunCommand(object? sessionKey, Func<GlobalSystemMediaTransportControlsSession, IAsyncOperation<bool>> command)
    {
        var session = _active;
        if (session == null || !ReferenceEquals(session, sessionKey)) return false;

        try
        {
            return await command(session);
        }
        catch (Exception)
        {
            return false;
        }
    }
}
