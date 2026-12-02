using System.IO;
using System.Net.Sockets;
using System.Text;
using System.Threading.Channels;

namespace AmityLink.Host;

/// <summary>Обработчик строк, приходящих от клиента.</summary>
public interface ISessionHandler
{
    string HostName { get; }

    int TcpPort { get; }

    /// <summary>Вызывается в потоке чтения сессии; не должен блокировать надолго.</summary>
    void HandleLine(ClientSession session, string line);

    /// <summary>Сессия закрыта (обрыв или остановка сервера). Можно освободить буферы сессии.</summary>
    void SessionClosed(ClientSession session);
}

/// <summary>
/// Одна TCP-сессия планшета. Чтение — потоковое, строка ограничена 4096 байтами и
/// завершается CRLF. Отправка идёт через очередь, чтобы строки не перемешивались.
/// </summary>
public sealed class ClientSession : IDisposable
{
    private readonly TcpClient _client;
    private readonly NetworkStream _stream;
    private readonly ISessionHandler _handler;
    private readonly LogBuffer _log;
    private readonly Channel<string> _outbound;
    private readonly CancellationTokenSource _cts = new();
    private readonly string? _firstLine;
    private int _closed;
    private volatile bool _ready;
    private volatile bool _welcomeSent;

    // NEWS_OPEN (клиенты 105+): на сессию выполняется один актуальный запрос чтения
    // статьи. Новый запрос отменяет прежний (токен) и делает его ответ устаревшим
    // (поколение), чтобы кадры NEWS_TEXT_* разных статей не перемешивались.
    private readonly object _newsOpenGate = new();
    private CancellationTokenSource? _newsOpenCts;
    private int _newsOpenGeneration;

    public ClientSession(int id, TcpClient client, ISessionHandler handler, LogBuffer log, string? firstLine = null)
    {
        Id = id;
        _client = client;
        _handler = handler;
        _log = log;
        RemoteEndPoint = client.Client.RemoteEndPoint?.ToString() ?? "неизвестный адрес";
        RemoteIp = FileTransferProtocol.NormalizeDeviceIp(
            (client.Client.RemoteEndPoint as System.Net.IPEndPoint)?.Address.ToString());
        ConnectedAt = DateTime.Now;
        _stream = client.GetStream();
        _outbound = Channel.CreateUnbounded<string>(new UnboundedChannelOptions
        {
            SingleReader = true,
            SingleWriter = false,
        });

        // Первая строка соединения могла быть прочитана классификатором TcpServer
        // (чтобы отличить сессию управления от соединения передачи файла).
        _firstLine = string.IsNullOrEmpty(firstLine) ? null : firstLine;
    }

    public int Id { get; }

    public string RemoteEndPoint { get; }

    /// <summary>IPv4 планшета (null — адрес не распознан). Используется для привязки токенов файлов.</summary>
    public string? RemoteIp { get; }

    public DateTime ConnectedAt { get; }

    public string Tag => $"#{Id} {RemoteEndPoint}";

    /// <summary>Версия клиента из HELLO (поле 4). 0 — версия не распознана (считается старой).</summary>
    public int ClientVersion { get; set; }

    /// <summary>Клиент версии 102+ понимает расширения: FEATURE, WX, NEWS, PLAYBACK, CAL_EVENTS_*, NOTE_*.</summary>
    public bool SupportsExtensions => ClientVersion >= Protocol.ClientMinVersion;

    /// <summary>Клиент версии 103+ понимает передачу файлов (FILES|1, FILE_OFFER/FILE_SEND/FILE_UPLOAD/FILE_RESULT).</summary>
    public bool SupportsFiles => ClientVersion >= Protocol.ClientMinFilesVersion;

    /// <summary>Клиент версии 105+ понимает детали: DETAILS|1, WX_DETAIL_*, NEWS_REF, NEWS_TEXT_*, ALARM_SET.</summary>
    public bool SupportsDetails => ClientVersion >= Protocol.ClientMinDetailsVersion;

    /// <summary>Клиент прошёл HELLO и получает рассылки.</summary>
    public bool IsReady => _ready;

    public bool IsClosed => Volatile.Read(ref _closed) != 0;

    /// <summary>Сессия закрыта (срабатывает один раз).</summary>
    public event Action<ClientSession>? Closed;

    public void Start()
    {
        _ = Task.Run(ReadLoopAsync);
        _ = Task.Run(WriteLoopAsync);
    }

    /// <summary>Отмечает первый HELLO. Повторный HELLO не должен повторять WELCOME.</summary>
    public bool TryBeginHandshake()
    {
        if (_welcomeSent) return false;
        _welcomeSent = true;
        _ready = true;
        return true;
    }

    /// <summary>Ставит строку в очередь отправки. Вызывается из любого потока.</summary>
    public void Send(string line)
    {
        if (IsClosed || string.IsNullOrEmpty(line)) return;
        _log.Add("ПЕРЕДАЧА", $"{Tag}: {line}");
        _outbound.Writer.TryWrite(line);
    }

    /// <summary>
    /// Начинает новый запрос NEWS_OPEN: отменяет прежний и возвращает поколение и токен
    /// для этого запроса. Ответ устаревшего поколения отправлять нельзя.
    /// </summary>
    internal (int Generation, CancellationToken Token) BeginNewsOpen()
    {
        lock (_newsOpenGate)
        {
            _newsOpenCts?.Cancel();
            _newsOpenCts?.Dispose();
            _newsOpenCts = new CancellationTokenSource();
            _newsOpenGeneration++;
            return (_newsOpenGeneration, _newsOpenCts.Token);
        }
    }

    /// <summary>
    /// Отправляет весь блок NEWS_TEXT_BEGIN…END под общим замком сессии, только если
    /// поколение актуально. Пока блок пишется, новый BeginNewsOpen ждёт замка, поэтому
    /// кадры разных запросов не перемешиваются, а устаревший блок не отправляется.
    /// </summary>
    internal Task SendNewsOpenAsync(int generation, Action<Action<string>> sender)
    {
        lock (_newsOpenGate)
        {
            if (generation != _newsOpenGeneration) return Task.CompletedTask;
            sender(Send);
        }

        return Task.CompletedTask;
    }

    public void Close()
    {
        if (Interlocked.Exchange(ref _closed, 1) != 0) return;

        _ready = false;
        _outbound.Writer.TryComplete();

        try
        {
            _cts.Cancel();
        }
        catch (Exception)
        {
            // отмена уже завершена
        }

        try
        {
            _stream.Dispose();
        }
        catch (Exception)
        {
            // поток уже закрыт
        }

        try
        {
            _client.Close();
        }
        catch (Exception)
        {
            // сокет уже закрыт
        }

        try
        {
            Closed?.Invoke(this);
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", $"{Tag}: ошибка при закрытии сессии — {ex.Message}");
        }
    }

    public void Dispose() => Close();

    private async Task ReadLoopAsync()
    {
        var buffer = new byte[2048];
        var pending = new List<byte>(256);
        try
        {
            // Первая строка, прочитанная классификатором TcpServer, обрабатывается здесь,
            // в потоке чтения, чтобы порядок строк оставался прежним.
            if (_firstLine != null)
            {
                try
                {
                    _handler.HandleLine(this, _firstLine);
                }
                catch (Exception ex)
                {
                    _log.Add("СИСТЕМА", $"{Tag}: ошибка обработки первой строки — {ex.Message}");
                }
            }

            while (!_cts.IsCancellationRequested)
            {
                var read = await _stream.ReadAsync(buffer.AsMemory(0, buffer.Length), _cts.Token).ConfigureAwait(false);
                if (read <= 0) break;

                for (var i = 0; i < read; i++)
                {
                    var value = buffer[i];
                    if (value == (byte)'\r') continue;

                    if (value == (byte)'\n')
                    {
                        if (pending.Count == 0) continue;
                        var line = Protocol.Cp1251.GetString(pending.ToArray());
                        pending.Clear();
                        if (line.Length == 0) continue;

                        try
                        {
                            _handler.HandleLine(this, line);
                        }
                        catch (Exception ex)
                        {
                            _log.Add("СИСТЕМА", $"{Tag}: ошибка обработки строки — {ex.Message}");
                        }

                        continue;
                    }

                    if (pending.Count >= Protocol.MaxLineBytes)
                    {
                        _log.Add("СИСТЕМА",
                            $"{Tag}: строка длиннее {Protocol.MaxLineBytes} байт без CRLF — соединение закрыто");
                        return;
                    }

                    pending.Add(value);
                }
            }

            if (pending.Count > 0)
            {
                _log.Add("СИСТЕМА", $"{Tag}: при закрытии осталась незавершённая строка ({pending.Count} байт)");
            }
        }
        catch (Exception ex) when (ex is IOException or SocketException or ObjectDisposedException or OperationCanceledException or InvalidOperationException)
        {
            // штатное закрытие или обрыв связи
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", $"{Tag}: ошибка чтения — {ex.Message}");
        }
        finally
        {
            Close();
        }
    }

    private async Task WriteLoopAsync()
    {
        try
        {
            await foreach (var line in _outbound.Reader.ReadAllAsync(_cts.Token).ConfigureAwait(false))
            {
                var bytes = Protocol.Cp1251.GetBytes(line + Protocol.LineSeparator);
                await _stream.WriteAsync(bytes.AsMemory(0, bytes.Length), _cts.Token).ConfigureAwait(false);
                await _stream.FlushAsync(_cts.Token).ConfigureAwait(false);
            }
        }
        catch (Exception ex) when (ex is IOException or SocketException or ObjectDisposedException or OperationCanceledException or InvalidOperationException)
        {
            // клиент отключился
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", $"{Tag}: ошибка отправки — {ex.Message}");
        }
        finally
        {
            Close();
        }
    }
}
