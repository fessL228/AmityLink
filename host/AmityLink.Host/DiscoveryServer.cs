using System.Net;
using System.Net.Sockets;
using System.Text;

namespace AmityLink.Host;

/// <summary>
/// UDP-поиск хоста на 0.0.0.0:47890. На запрос «AMITY-DISCOVER|1» отвечает
/// «AMITY-HOST|1|47891|&lt;имя ПК&gt;» на адрес отправителя.
/// </summary>
public sealed class DiscoveryServer
{
    private readonly LogBuffer _log;
    private readonly Func<int> _tcpPortProvider;
    private readonly Func<string> _hostNameProvider;
    private UdpClient? _udp;
    private CancellationTokenSource? _cts;
    private Task? _loop;

    public DiscoveryServer(LogBuffer log, int port, Func<int> tcpPortProvider, Func<string> hostNameProvider)
    {
        _log = log;
        Port = port;
        _tcpPortProvider = tcpPortProvider;
        _hostNameProvider = hostNameProvider;
    }

    public int Port { get; }

    public bool IsRunning
    {
        get
        {
            lock (this) return _udp != null;
        }
    }

    public long Replies { get; private set; }

    public void Start()
    {
        lock (this)
        {
            if (_udp != null) return;

            var udp = new UdpClient(new IPEndPoint(IPAddress.Any, Port));
            _udp = udp;
            _cts = new CancellationTokenSource();
            _loop = Task.Run(() => LoopAsync(udp, _cts.Token));
        }

        _log.Add("СИСТЕМА", $"UDP-поиск слушает 0.0.0.0:{Port}");
    }

    public async Task StopAsync()
    {
        UdpClient? udp;
        CancellationTokenSource? cts;
        Task? loop;

        lock (this)
        {
            udp = _udp;
            if (udp == null) return;
            _udp = null;
            cts = _cts;
            _cts = null;
            loop = _loop;
            _loop = null;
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
            udp.Dispose();
        }
        catch (Exception)
        {
            // сокет уже закрыт
        }

        if (loop != null)
        {
            try
            {
                await Task.WhenAny(loop, Task.Delay(1000)).ConfigureAwait(false);
            }
            catch (Exception)
            {
                // цикл уже завершился
            }
        }

        cts?.Dispose();
        _log.Add("СИСТЕМА", "UDP-поиск остановлен");
    }

    private async Task LoopAsync(UdpClient udp, CancellationToken cancellationToken)
    {
        while (!cancellationToken.IsCancellationRequested)
        {
            UdpReceiveResult result;
            try
            {
                result = await udp.ReceiveAsync(cancellationToken).ConfigureAwait(false);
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
                _log.Add("СИСТЕМА", $"ошибка UDP-поиска: {ex.SocketErrorCode} — {ex.Message}");
                try
                {
                    await Task.Delay(200, cancellationToken).ConfigureAwait(false);
                }
                catch (OperationCanceledException)
                {
                    break;
                }

                continue;
            }
            catch (Exception ex)
            {
                _log.Add("СИСТЕМА", "ошибка UDP-поиска: " + ex.Message);
                continue;
            }

            Handle(udp, result);
        }
    }

    private void Handle(UdpClient udp, UdpReceiveResult result)
    {
        var request = Encoding.ASCII.GetString(result.Buffer).Replace("\r", string.Empty).Replace("\n", string.Empty).Trim();
        _log.Add("UDP", $"запрос от {result.RemoteEndPoint}: {request}");

        if (!Protocol.IsDiscoverRequest(request)) return;

        var reply = Protocol.HostReply(_hostNameProvider(), _tcpPortProvider());
        var bytes = Encoding.ASCII.GetBytes(reply + Protocol.LineSeparator);
        try
        {
            udp.Send(bytes, bytes.Length, result.RemoteEndPoint);
            Replies++;
            _log.Add("UDP", $"ответ {result.RemoteEndPoint}: {reply}");
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", "не удалось ответить на поиск хоста: " + ex.Message);
        }
    }
}
