using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Фокусированные тесты PlaybackService на фиктивном источнике и подменённых часах:
/// замороженный отчёт GSMTC не замораживает прогресс (экстраполяция), рассылка позиции
/// не чаще раза в секунду, пауза без экстраполяции, новый трек без паузы, сброс порога
/// командой seek, привязка команды к сессии поколения и валидация диапазона seek.
/// </summary>
public class PlaybackServiceTests
{
    private static readonly DateTimeOffset T0 = new(2026, 1, 1, 0, 0, 0, TimeSpan.Zero);

    private sealed class Clock
    {
        public DateTimeOffset Utc = T0;
        public long MonoMs;
    }

    private sealed class ChangedCounter
    {
        public int Count;
    }

    /// <summary>
    /// Фиктивный источник: команды исполняются только для сессии ActiveKey. Возвращает
    /// завершённые задачи, поэтому вся цепочка (команда → лог → немедленный опрос)
    /// выполняется синхронно к моменту возврата из HandleCommand.
    /// </summary>
    private sealed class FakeSource : IPlaybackSource
    {
        public PlaybackSnapshot Snapshot = new();
        public int FetchCount;
        public TaskCompletionSource<bool>? HoldFetch;
        public TaskCompletionSource<bool>? FetchDone;
        public object? ActiveKey = SessionA; // сессия, которую источник считает активной
        public object? LastCommandKey;       // ключ, переданный сервисом в последней команде
        public double? LastSeekSeconds;
        public int ToggleCount;
        public int PrevCount;
        public int NextCount;

        public async Task<PlaybackSnapshot?> FetchAsync()
        {
            FetchCount++;
            if (HoldFetch != null) await HoldFetch.Task;
            FetchDone?.TrySetResult(true);
            return Snapshot;
        }

        public Task<bool> SeekAsync(object? sessionKey, double seconds)
        {
            LastCommandKey = sessionKey;
            LastSeekSeconds = seconds;
            return Task.FromResult(ReferenceEquals(sessionKey, ActiveKey));
        }

        public Task<bool> TogglePlayPauseAsync(object? sessionKey)
        {
            LastCommandKey = sessionKey;
            if (!ReferenceEquals(sessionKey, ActiveKey)) return Task.FromResult(false);
            ToggleCount++;
            return Task.FromResult(true);
        }

        public Task<bool> SkipPreviousAsync(object? sessionKey)
        {
            LastCommandKey = sessionKey;
            if (!ReferenceEquals(sessionKey, ActiveKey)) return Task.FromResult(false);
            PrevCount++;
            return Task.FromResult(true);
        }

        public Task<bool> SkipNextAsync(object? sessionKey)
        {
            LastCommandKey = sessionKey;
            if (!ReferenceEquals(sessionKey, ActiveKey)) return Task.FromResult(false);
            NextCount++;
            return Task.FromResult(true);
        }
    }

    private const string SessionA = "sessionA";
    private const string SessionB = "sessionB";

    private static (PlaybackService Service, FakeSource Source, ChangedCounter Changed, Clock Clock) Create(
        PlaybackSnapshot snapshot)
    {
        var clock = new Clock();
        var source = new FakeSource { Snapshot = snapshot };
        var changed = new ChangedCounter();
        var service = new PlaybackService(new LogBuffer(500), source);
        service.NowUtc = () => clock.Utc;
        service.MonotonicMs = () => clock.MonoMs;
        service.Changed += () => changed.Count++;
        return (service, source, changed, clock);
    }

    private static PlaybackSnapshot PlayingTrack(long positionSec, DateTimeOffset lastUpdated, long durationSec = 300, object? sessionKey = null)
        => new()
        {
            Playing = true,
            Position = TimeSpan.FromSeconds(positionSec),
            PositionUpdatedUtc = lastUpdated,
            Duration = TimeSpan.FromSeconds(durationSec),
            Seekable = true,
            AppId = "player",
            Title = "track",
            SessionKey = sessionKey ?? SessionA,
        };

    private static void AssertFrame(PlaybackService service, bool? playing = null, long? elapsed = null,
        long? duration = null, bool? seekable = null, string? title = null)
    {
        var parts = service.CurrentFrame.Split('|');
        Assert.Equal("PLAYBACK", parts[0]);
        if (playing != null) Assert.Equal(playing.Value ? "1" : "0", parts[2]);
        if (elapsed != null) Assert.Equal(elapsed.Value.ToString(), parts[3]);
        if (duration != null) Assert.Equal(duration.Value.ToString(), parts[4]);
        if (seekable != null) Assert.Equal(seekable.Value ? "1" : "0", parts[5]);
        if (title != null) Assert.Equal(title, parts[6]);
    }

    [Fact]
    public async Task Poll_frozen_timeline_keeps_progress_moving_while_playing()
    {
        // GSMTC «замёрз»: снимок позиции и LastUpdatedTime не меняются между опросами.
        var (service, _, changed, clock) = Create(PlayingTrack(10, T0));

        await service.PollCoreAsync();
        AssertFrame(service, playing: true, elapsed: 10, duration: 300, seekable: true, title: "track");
        Assert.Equal(1, changed.Count);

        clock.Utc = T0 + TimeSpan.FromSeconds(3);
        clock.MonoMs = 3_000;
        await service.PollCoreAsync();
        AssertFrame(service, elapsed: 13);
        Assert.Equal(2, changed.Count);

        clock.Utc = T0 + TimeSpan.FromSeconds(7);
        clock.MonoMs = 7_000;
        await service.PollCoreAsync();
        AssertFrame(service, elapsed: 17);
        Assert.Equal(3, changed.Count);
    }

    [Fact]
    public async Task Poll_position_broadcasts_at_most_once_per_second()
    {
        // Экстраполяция: 10 → 10 (0.5с) → 11 (1.0с) → 11 (1.5с) → 12 (2.0с).
        var (service, _, changed, clock) = Create(PlayingTrack(10, T0));

        await service.PollCoreAsync(); // t=0.0: первая рассылка, позиция 10
        Assert.Equal(1, changed.Count);
        AssertFrame(service, elapsed: 10);

        clock.Utc += TimeSpan.FromMilliseconds(500);
        clock.MonoMs += 500;
        await service.PollCoreAsync(); // t=0.5: позиция не изменилась — молчим
        Assert.Equal(1, changed.Count);

        clock.Utc += TimeSpan.FromMilliseconds(500);
        clock.MonoMs += 500;
        await service.PollCoreAsync(); // t=1.0: позиция 11, порог прошёл — рассылка
        Assert.Equal(2, changed.Count);
        AssertFrame(service, elapsed: 11);

        clock.Utc += TimeSpan.FromMilliseconds(500);
        clock.MonoMs += 500;
        await service.PollCoreAsync(); // t=1.5: снова 11 — молчим
        Assert.Equal(2, changed.Count);

        clock.Utc += TimeSpan.FromMilliseconds(500);
        clock.MonoMs += 500;
        await service.PollCoreAsync(); // t=2.0: позиция 12 — рассылка
        Assert.Equal(3, changed.Count);
        AssertFrame(service, elapsed: 12);
    }

    [Fact]
    public async Task Poll_paused_does_not_extrapolate_or_flood()
    {
        var (service, _, changed, clock) = Create(new PlaybackSnapshot
        {
            Playing = false,
            Position = TimeSpan.FromSeconds(42),
            PositionUpdatedUtc = T0,
            Duration = TimeSpan.FromSeconds(300),
            Seekable = true,
            AppId = "player",
            Title = "track",
            SessionKey = SessionA,
        });

        await service.PollCoreAsync();
        AssertFrame(service, playing: false, elapsed: 42);
        Assert.Equal(1, changed.Count);

        clock.Utc += TimeSpan.FromSeconds(10);
        clock.MonoMs += 10_000;
        await service.PollCoreAsync(); // пауза: позиция не экстраполируется, изменений нет
        Assert.Equal(1, changed.Count);
        AssertFrame(service, playing: false, elapsed: 42);
    }

    [Fact]
    public async Task Poll_new_track_bumps_generation_and_drops_stale_commands()
    {
        var (service, source, changed, clock) = Create(PlayingTrack(50, T0));

        await service.PollCoreAsync();
        var firstGen = service.CurrentGeneration;
        Assert.Equal(1, firstGen);
        Assert.Equal(1, changed.Count);

        // Тот же момент времени — новый трек (и сессия на уровне источника уже другая).
        source.Snapshot = new PlaybackSnapshot
        {
            Playing = true,
            Position = TimeSpan.Zero,
            PositionUpdatedUtc = clock.Utc,
            Duration = TimeSpan.FromSeconds(200),
            Seekable = true,
            AppId = "player",
            Title = "second",
            SessionKey = SessionB,
        };
        source.ActiveKey = SessionB;
        await service.PollCoreAsync();
        Assert.Equal(2, changed.Count); // новый трек рассылается сразу, без паузы
        Assert.Equal(firstGen + 1, service.CurrentGeneration);

        // Команда со старым поколением не исполняется, с актуальным — исполняется
        // и адресует сессию текущего поколения.
        service.HandleCommand(firstGen, "toggle", null);
        Assert.Equal(0, source.ToggleCount);

        service.HandleCommand(service.CurrentGeneration, "toggle", null);
        Assert.Equal(1, source.ToggleCount);
        Assert.Equal(SessionB, source.LastCommandKey);
    }

    [Fact]
    public async Task Command_seek_reflects_immediately_without_waiting_interval()
    {
        var (service, source, changed, clock) = Create(PlayingTrack(10, T0));

        await service.PollCoreAsync(); // t=0: позиция 10 разослана
        Assert.Equal(1, changed.Count);

        // Через 200 мс приходит seek; источник уже вернул новую позицию.
        clock.Utc += TimeSpan.FromMilliseconds(200);
        clock.MonoMs += 200;
        source.Snapshot = PlayingTrack(30, clock.Utc);

        service.HandleCommand(service.CurrentGeneration, "seek", "30");

        Assert.Equal(30, source.LastSeekSeconds); // команда дошла до источника
        Assert.Equal(SessionA, source.LastCommandKey);
        Assert.Equal(2, changed.Count);           // порог сброшен: рассылка без паузы в 1 секунду
        AssertFrame(service, elapsed: 30);

        // Порог «раз в секунду» после сброса продолжает действовать.
        await service.PollCoreAsync();
        Assert.Equal(2, changed.Count);
    }

    [Fact]
    public async Task Command_seek_validates_finite_representable_range()
    {
        var (service, source, _, _) = Create(PlayingTrack(10, T0));
        await service.PollCoreAsync();

        // Некорректные значения не доходят до источника.
        service.HandleCommand(service.CurrentGeneration, "seek", "abc");
        service.HandleCommand(service.CurrentGeneration, "seek", "-5");
        service.HandleCommand(service.CurrentGeneration, "seek", "999999999999"); // больше int.MaxValue секунд
        service.HandleCommand(service.CurrentGeneration, "seek", "1e300");        // не представимо в int-секундах
        Assert.Null(source.LastSeekSeconds);

        // Дробные секунды в диапазоне принимаются.
        service.HandleCommand(service.CurrentGeneration, "seek", "30.5");
        Assert.Equal(30.5, source.LastSeekSeconds);
    }

    [Fact]
    public async Task Command_is_rejected_when_source_session_differs()
    {
        // Гонка: на уровне источника активная сессия уже сменилась, а сервис ещё не опросил —
        // команда с текущим поколением не должна примениться к чужой сессии.
        var (service, source, _, _) = Create(PlayingTrack(10, T0));
        await service.PollCoreAsync(); // поколение выдано для SessionA

        source.ActiveKey = SessionB;

        service.HandleCommand(service.CurrentGeneration, "toggle", null);
        Assert.Equal(SessionA, source.LastCommandKey); // сервис передал ключ сессии поколения
        Assert.Equal(0, source.ToggleCount);           // источник отказал — действие не на чужой сессии
    }

    [Fact]
    public async Task Poll_skips_overlapping_polls_and_recovers_after_completion()
    {
        var (service, source, _, clock) = Create(PlayingTrack(10, T0));
        source.HoldFetch = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
        source.FetchDone = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);

        service.Poll(); // опрос стартовал и ждёт HoldFetch
        service.Poll(); // шлюз удержан — повторный опрос пропущен
        Assert.Equal(1, source.FetchCount);

        source.HoldFetch.SetResult(true); // освобождаем первый опрос
        for (var i = 0; i < 20 && source.FetchCount < 2; i++)
        {
            await Task.Delay(20);
            service.Poll(); // шлюз освободился — новый опрос проходит
        }

        Assert.Equal(2, source.FetchCount);
        clock.MonoMs = 1_000;
        AssertFrame(service, elapsed: 10);
    }

    [Fact]
    public async Task Poll_without_session_broadcasts_unavailable_once()
    {
        var (service, source, changed, _) = Create(PlayingTrack(10, T0));
        source.Snapshot = null!;

        await service.PollCoreAsync();
        AssertFrame(service, playing: false, elapsed: 0, duration: 0, seekable: false, title: string.Empty);
        Assert.Equal(1, changed.Count);

        await service.PollCoreAsync(); // состояние не меняется — повторной рассылки нет
        Assert.Equal(1, changed.Count);
    }

    [Fact]
    public void Command_without_active_track_is_ignored()
    {
        var (service, source, _, _) = Create(PlayingTrack(10, T0));
        // Опрос ещё не выполнялся: активного трека нет.
        service.HandleCommand(0, "toggle", null);
        Assert.Equal(0, source.ToggleCount);
    }
}
