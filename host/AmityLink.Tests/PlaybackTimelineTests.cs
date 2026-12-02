using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Тесты чистой логики оценки позиции и порога рассылки PLAYBACK: экстраполяция
/// от LastUpdatedTime, границы по длительности, пауза без экстраполяции,
/// длительность 0/неизвестна и порог «не чаще раза в секунду».
/// </summary>
public class PlaybackTimelineTests
{
    private static readonly DateTimeOffset T0 = new(2026, 1, 1, 0, 0, 0, TimeSpan.Zero);

    [Fact]
    public void EstimateElapsedSec_extrapolates_from_last_updated_while_playing()
    {
        var elapsed = PlaybackTimeline.EstimateElapsedSec(
            playing: true,
            position: TimeSpan.FromSeconds(60),
            lastUpdated: T0,
            nowUtc: T0 + TimeSpan.FromSeconds(10),
            duration: TimeSpan.FromSeconds(300));
        Assert.Equal(70, elapsed);
    }

    [Fact]
    public void EstimateElapsedSec_clamps_to_duration()
    {
        var elapsed = PlaybackTimeline.EstimateElapsedSec(
            true, TimeSpan.FromSeconds(90), T0, T0 + TimeSpan.FromSeconds(30), TimeSpan.FromSeconds(100));
        Assert.Equal(100, elapsed);
    }

    [Fact]
    public void EstimateElapsedSec_does_not_extrapolate_when_paused()
    {
        var elapsed = PlaybackTimeline.EstimateElapsedSec(
            false, TimeSpan.FromSeconds(60), T0, T0 + TimeSpan.FromSeconds(10), TimeSpan.FromSeconds(300));
        Assert.Equal(60, elapsed);
    }

    [Fact]
    public void EstimateElapsedSec_unknown_duration_keeps_extrapolation_unbounded()
    {
        // Длительность 0/неизвестна: верхняя граница не применяется (живой эфир).
        var elapsed = PlaybackTimeline.EstimateElapsedSec(
            true, TimeSpan.FromSeconds(60), T0, T0 + TimeSpan.FromSeconds(30), TimeSpan.Zero);
        Assert.Equal(90, elapsed);
    }

    [Fact]
    public void EstimateElapsedSec_future_last_updated_is_ignored()
    {
        var elapsed = PlaybackTimeline.EstimateElapsedSec(
            true, TimeSpan.FromSeconds(60), T0 + TimeSpan.FromSeconds(5), T0, TimeSpan.FromSeconds(300));
        Assert.Equal(60, elapsed);
    }

    [Fact]
    public void EstimateElapsedSec_default_last_updated_is_ignored()
    {
        var elapsed = PlaybackTimeline.EstimateElapsedSec(
            true, TimeSpan.FromSeconds(60), default, T0, TimeSpan.FromSeconds(300));
        Assert.Equal(60, elapsed);
    }

    [Fact]
    public void EstimateElapsedSec_floors_fractional_position()
    {
        Assert.Equal(60, PlaybackTimeline.EstimateElapsedSec(false, TimeSpan.FromSeconds(60.9), T0, T0, TimeSpan.FromSeconds(300)));
        Assert.Equal(60, PlaybackTimeline.EstimateElapsedSec(true, TimeSpan.FromSeconds(60.9), T0, T0, TimeSpan.FromSeconds(300)));
    }

    [Fact]
    public void EstimateElapsedSec_negative_position_is_clamped_to_zero()
    {
        Assert.Equal(0, PlaybackTimeline.EstimateElapsedSec(false, TimeSpan.FromSeconds(-5), T0, T0, TimeSpan.FromSeconds(300)));
    }

    [Fact]
    public void IsPositionBroadcastDue_requires_playing_changed_value_and_interval()
    {
        // Воспроизведение, значение изменилось, интервал прошёл — рассылаем.
        Assert.True(PlaybackTimeline.IsPositionBroadcastDue(true, 11, 10, 5_000, 4_000, 1000));
        // Интервал ещё не прошёл.
        Assert.False(PlaybackTimeline.IsPositionBroadcastDue(true, 11, 10, 4_900, 4_000, 1000));
        // Значение не изменилось с прошлой рассылки.
        Assert.False(PlaybackTimeline.IsPositionBroadcastDue(true, 10, 10, 9_000, 0, 1000));
        // Не воспроизводится — позиция не рассылается.
        Assert.False(PlaybackTimeline.IsPositionBroadcastDue(false, 11, 10, 9_000, 0, 1000));
    }
}
