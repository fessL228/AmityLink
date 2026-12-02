using System.Threading;

namespace AmityLink.Host;

/// <summary>
/// Один экземпляр хоста на пользователя (Local-мьютекс в сессии).
/// Повторный запуск не создаёт дубликат: он подаёт сигнал первому экземпляру
/// показать окно и завершается.
///
/// Гонка «потерянного сигнала»: если второй процесс создаст, подаст и закроет
/// именованное событие раньше, чем первый откроет на него дескриптор, объект
/// ядра будет уничтожен и сигнал пропадёт. Поэтому первый экземпляр открывает
/// событие ДО захвата мьютекса и держит дескриптор до завершения: именованный
/// объект существует, пока жив дескриптор, и сигнал от повторного запуска
/// всегда доходит (AutoReset сохраняет состояние «сигнал» до ожидающего).
/// </summary>
internal sealed class SingleInstance : IDisposable
{
    private const string MutexName = @"Local\AmityLink.Host.SingleInstance";

    public const string ShowWindowEventName = @"Local\AmityLink.Host.ShowWindow";

    internal enum Acquisition
    {
        /// <summary>Этот процесс зарегистрирован как единственный экземпляр.</summary>
        Acquired,

        /// <summary>Другой экземпляр уже работает.</summary>
        AlreadyRunning,

        /// <summary>Защиту создать не удалось — работаем без неё.</summary>
        Unavailable,
    }

    private readonly Mutex _mutex;
    private readonly EventWaitHandle? _signalEvent;
    private bool _owned;

    private SingleInstance(Mutex mutex, EventWaitHandle? signalEvent)
    {
        _mutex = mutex;
        _signalEvent = signalEvent;
    }

    public static Acquisition TryAcquire(out SingleInstance? guard)
    {
        guard = null;

        // Открываем событие «показать окно» раньше мьютекса и держим дескриптор:
        // тогда сигнал повторного запуска не может быть потерян в окне между
        // захватом мьютекса и стартом фонового слушателя.
        EventWaitHandle? signalEvent = null;
        try
        {
            signalEvent = new EventWaitHandle(false, EventResetMode.AutoReset, ShowWindowEventName);
        }
        catch (Exception)
        {
            // Объект ядра недоступен — повторный запуск просто завершится без сигнала.
            signalEvent = null;
        }

        Mutex mutex;
        try
        {
            mutex = new Mutex(false, MutexName);
        }
        catch (Exception)
        {
            // Именованные объекты ядра недоступны — запускаемся без защиты от дубликатов.
            signalEvent?.Dispose();
            return Acquisition.Unavailable;
        }

        try
        {
            if (!mutex.WaitOne(0))
            {
                // Мьютекс принадлежит другому экземпляру: повторный запуск.
                mutex.Dispose();
                signalEvent?.Dispose();
                return Acquisition.AlreadyRunning;
            }
        }
        catch (AbandonedMutexException)
        {
            // Предыдущий процесс завершился, не освободив мьютекс: теперь он принадлежит нам.
        }
        catch (Exception)
        {
            mutex.Dispose();
            signalEvent?.Dispose();
            return Acquisition.AlreadyRunning;
        }

        guard = new SingleInstance(mutex, signalEvent) { _owned = true };
        return Acquisition.Acquired;
    }

    /// <summary>Подаёт сигнал работающему экземпляру показать главное окно.</summary>
    public static void SignalShowWindow()
    {
        try
        {
            using var signal = new EventWaitHandle(false, EventResetMode.AutoReset, ShowWindowEventName);
            signal.Set();
        }
        catch (Exception)
        {
            // сигнал не дошёл — второй экземпляр всё равно завершится
        }
    }

    /// <summary>
    /// Фоновый поток ждёт сигнал «показать окно» от повторного запуска.
    /// Используется дескриптор, открытый при захвате мьютекса, — сигнал,
    /// поданный до старта этого потока, не теряется.
    /// </summary>
    public void StartShowWindowListener(Action onShow)
    {
        if (_signalEvent == null) return;

        var thread = new Thread(() =>
        {
            try
            {
                while (true)
                {
                    _signalEvent.WaitOne();
                    onShow();
                }
            }
            catch (Exception)
            {
                // при завершении приложения событие закрывается, поток останавливается
            }
        })
        {
            IsBackground = true,
            Name = "AmityLink.ShowWindowListener",
        };
        thread.Start();
    }

    public void Dispose()
    {
        // Событие закрываем первым: ожидающий поток просыпается с исключением
        // и завершается детерминированно.
        _signalEvent?.Dispose();

        if (_owned)
        {
            try
            {
                _mutex.ReleaseMutex();
            }
            catch (Exception)
            {
                // мьютекс уже освобождён
            }
        }

        _mutex.Dispose();
    }
}
