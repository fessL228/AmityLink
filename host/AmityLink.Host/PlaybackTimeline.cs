namespace AmityLink.Host;

/// <summary>
/// Чистая логика оценки позиции проигрывателя и порога рассылки PLAYBACK.
/// Вынесена из PlaybackService, чтобы проверять её тестами без GSMTC.
/// </summary>
internal static class PlaybackTimeline
{
    /// <summary>
    /// Оценка текущей позиции в целых секундах (с округлением вниз).
    /// При воспроизведении позиция экстраполируется от LastUpdatedTime: если GSMTC
    /// перестал обновлять Position (известный случай Windows Media Player), прогресс
    /// всё равно движется и не замирает до паузы. Оценка ограничивается длительностью;
    /// длительность 0/неизвестна — верхней границы нет (живой эфир).
    /// </summary>
    public static long EstimateElapsedSec(bool playing, TimeSpan position, DateTimeOffset lastUpdated, DateTimeOffset nowUtc, TimeSpan duration)
    {
        var elapsed = position.TotalSeconds;
        if (playing && lastUpdated != default)
        {
            var age = (nowUtc - lastUpdated).TotalSeconds;
            if (age > 0) elapsed += age;
        }

        if (duration.TotalSeconds > 0 && elapsed > duration.TotalSeconds)
        {
            elapsed = duration.TotalSeconds;
        }

        if (elapsed < 0) elapsed = 0;
        return (long)Math.Floor(elapsed);
    }

    /// <summary>
    /// Нужна ли немедленная рассылка позиции: при воспроизведении, если значение
    /// изменилось с прошлой рассылки и прошло не меньше minIntervalMs с неё.
    /// Интервал измеряется монотонными миллисекундами — сдвиг часов не ломает порог.
    /// </summary>
    public static bool IsPositionBroadcastDue(bool playing, long elapsedSec, long lastBroadcastElapsedSec, long nowMs, long lastPosBroadcastMs, long minIntervalMs)
        => playing && elapsedSec != lastBroadcastElapsedSec && nowMs - lastPosBroadcastMs >= minIntervalMs;
}
