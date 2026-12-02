using System.IO;
using System.Net;
using System.Net.Sockets;

namespace AmityLink.Host;

/// <summary>
/// Приём TCP-подключений планшета на 0.0.0.0:47891 (порт из настроек).
/// Любая сетевая ошибка попадает в журнал, сервер продолжает работу.
/// </summary>
public sealed class TcpServer
{
    private readonly LogBuffer _log;
    private readonly ISessionHandler _handler;
    private readonly FileTransferService? _files;
    private readonly object _gate = new();
    private readonly List<ClientSession> _sessions = new();
    private TcpListener? _listener;
    private CancellationTokenSource? _cts;
    private Task? _acceptTask;
    private int _nextId;
    private int _classifying;

    /// <summary>Максимум одновременно классифицируемых соединений (чтение первой строки с таймаутом).</summary>
    private const int MaxClassifying = 8;

    /// <summary>Таймаут ожидания первой строки соединения: не даёт медленным сокетам исчерпать лимит.</summary>
    private static readonly TimeSpan FirstLineTimeout = TimeSpan.FromSeconds(10);

    public TcpServer(LogBuffer log, ISessionHandler handler, int port, FileTransferService? files = null)
    {
        _log = log;
        _handler = handler;
        Port = port;
        _files = files;
    }

    public int Port { get; }

    public bool IsRunning
    {
        get
        {
            lock (_gate) return _listener != null;
        }
    }

    public int ClientCount
    {
        get
        {
            lock (_gate) return _sessions.Count;
        }
    }

    public event Action? ClientsChanged;

    public void Start()
    {
        lock (_gate)
        {
            if (_listener != null) return;

            var listener = new TcpListener(IPAddress.Any, Port);
            listener.Start();
            _listener = listener;
            _cts = new CancellationTokenSource();
            _acceptTask = Task.Run(() => AcceptLoopAsync(listener, _cts.Token));
        }

        _log.Add("СИСТЕМА", $"TCP-сервер слушает 0.0.0.0:{Port}");
    }

    public async Task StopAsync()
    {
        TcpListener? listener;
        CancellationTokenSource? cts;
        Task? acceptTask;
        ClientSession[] sessions;

        lock (_gate)
        {
            listener = _listener;
            if (listener == null) return;
            _listener = null;
            cts = _cts;
            _cts = null;
            acceptTask = _acceptTask;
            _acceptTask = null;
            sessions = _sessions.ToArray();
            _sessions.Clear();
        }

        try
        {
            cts?.Cancel();
        }
        catch (Exception)
        {
            // уже отменён
        }

        try
        {
            listener.Stop();
        }
        catch (Exception)
        {
            // сокет уже закрыт
        }

        foreach (var session in sessions)
        {
            session.Close();
        }

        if (acceptTask != null)
        {
            try
            {
                await Task.WhenAny(acceptTask, Task.Delay(1000)).ConfigureAwait(false);
            }
            catch (Exception)
            {
                // цикл приёма уже завершился
            }
        }

        cts?.Dispose();
        ClientsChanged?.Invoke();
        _log.Add("СИСТЕМА", "TCP-сервер остановлен");
    }

    /// <summary>
    /// Рассылка строки всем клиентам, прошедшим HELLO. Необязательный фильтр
    /// позволяет адресовать только клиентам расширений (версия 102+).
    /// </summary>
    public void Broadcast(string line, Func<ClientSession, bool>? filter = null)
    {
        ClientSession[] sessions;
        lock (_gate) sessions = _sessions.ToArray();

        foreach (var session in sessions)
        {
            if (!session.IsReady || session.IsClosed) continue;
            if (filter != null && !filter(session)) continue;
            session.Send(line);
        }
    }

    /// <summary>
    /// Уникальные IPv4 готовых клиентов, прошедших фильтр (например, поддерживающих
    /// передачу файлов). Используется для выбора планшета в окне хоста.
    /// </summary>
    public string[] DeviceIps(Func<ClientSession, bool>? filter = null)
    {
        ClientSession[] sessions;
        lock (_gate) sessions = _sessions.ToArray();

        var result = new List<string>();
        foreach (var session in sessions)
        {
            if (!session.IsReady || session.IsClosed) continue;
            if (session.RemoteIp == null) continue;
            if (filter != null && !filter(session)) continue;
            if (!result.Contains(session.RemoteIp)) result.Add(session.RemoteIp);
        }

        return result.ToArray();
    }

    private async Task AcceptLoopAsync(TcpListener listener, CancellationToken cancellationToken)
    {
        while (!cancellationToken.IsCancellationRequested)
        {
            TcpClient client;
            try
            {
                client = await listener.AcceptTcpClientAsync(cancellationToken).ConfigureAwait(false);
            }
            catch (OperationCanceledException)
            {
                break;
            }
            catch (ObjectDisposedException)
            {
                break;
            }
            catch (SocketException ex)
            {
                _log.Add("СИСТЕМА", $"ошибка приёма подключения: {ex.SocketErrorCode} — {ex.Message}");
                continue;
            }
            catch (Exception ex)
            {
                _log.Add("СИСТЕМА", "ошибка приёма подключения: " + ex.Message);
                continue;
            }

            ClientSession? session = null;
            try
            {
                client.NoDelay = true;

                // Классификация первой строки выполняется в отдельной задаче: чтение
                // с таймаутом не должно останавливать цикл приёма. Лимит параллельных
                // классификаций строгий; соединения передачи файлов не считаются
                // сессиями управления и не влияют на ClientCount.
                if (Interlocked.Increment(ref _classifying) > MaxClassifying)
                {
                    Interlocked.Decrement(ref _classifying);
                    _log.Add("СИСТЕМА", "слишком много неклассифицированных соединений — закрыто");
                    client.Close();
                    continue;
                }

                _ = ClassifyAndRouteAsync(client, cancellationToken);
            }
            catch (Exception ex)
            {
                _log.Add("СИСТЕМА", "не удалось начать сессию клиента: " + ex.Message);
                try
                {
                    session?.Close();
                    client.Close();
                }
                catch (Exception)
                {
                    // сокет уже закрыт
                }
            }
        }
    }

    /// <summary>
    /// Читает первую строку соединения (байт за байтом, с таймаутом) и направляет
    /// соединение: FILE_GET/FILE_PUT — в FileTransferService, всё остальное — в
    /// обычную сессию управления. Выполняется в фоновой задаче, не блокируя цикл приёма.
    /// </summary>
    private async Task ClassifyAndRouteAsync(TcpClient client, CancellationToken cancellationToken)
    {
        try
        {
            string? firstLine;
            try
            {
                firstLine = await FileTransferService.ReadFirstLineAsync(
                    client.GetStream(), cancellationToken, (int)FirstLineTimeout.TotalMilliseconds).ConfigureAwait(false);
            }
            catch (Exception ex) when (ex is IOException or SocketException or ObjectDisposedException or OperationCanceledException)
            {
                firstLine = null;
            }

            if (firstLine == null || firstLine.Length == 0)
            {
                _log.Add("СИСТЕМА", "соединение закрыто до первой строки или строка слишком длинная");
                client.Close();
                return;
            }

            if (_files != null && FileTransferProtocol.IsTransferFirstLine(firstLine))
            {
                // Отдельное соединение передачи: содержимое файла, не сессия управления.
                var deviceIp = FileTransferProtocol.PeerIpv4(client);
                _log.Add("ФАЙЛЫ", $"соединение передачи от {deviceIp ?? "?"}: «{Protocol.Truncate(firstLine, 60)}»");
                _ = _files.HandleTransferConnectionAsync(client, deviceIp, firstLine, cancellationToken);
                return;
            }

            var session = new ClientSession(Interlocked.Increment(ref _nextId), client, _handler, _log, firstLine);
            session.Closed += OnSessionClosed;

            lock (_gate) _sessions.Add(session);

            _log.Add("СИСТЕМА", $"клиент подключился: {session.Tag} (соединений: {ClientCount})");
            session.Start();
            ClientsChanged?.Invoke();
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", "ошибка классификации соединения: " + ex.Message);
            try
            {
                client.Close();
            }
            catch (Exception)
            {
                // сокет уже закрыт
            }
        }
        finally
        {
            Interlocked.Decrement(ref _classifying);
        }
    }

    private void OnSessionClosed(ClientSession session)
    {
        bool removed;
        lock (_gate) removed = _sessions.Remove(session);

        if (removed)
        {
            _log.Add("СИСТЕМА", $"клиент отключился: {session.Tag} (соединений: {ClientCount})");
            try
            {
                _handler.SessionClosed(session);
            }
            catch (Exception ex)
            {
                _log.Add("СИСТЕМА", $"{session.Tag}: ошибка при освобождении сессии — {ex.Message}");
            }
        }

        ClientsChanged?.Invoke();
    }
}
