using System.IO;
using System.Net;
using System.Net.Sockets;
using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Регрессия списка устройств в окне хоста: событие ClientsChanged при подключении
/// приходит до HELLO, когда версия клиента ещё не известна, поэтому список планшетов
/// с передачей файлов пуст. После HELLO 105 возможности уже известны — событие
/// обязано прийти повторно, и планшет появляется в списке (счётчик клиентов тот же).
/// </summary>
public class HostCoreFileDeviceListTests
{
    private static int FreeTcpPort()
    {
        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        var port = ((IPEndPoint)listener.LocalEndpoint).Port;
        listener.Stop();
        return port;
    }

    private static int FreeUdpPort()
    {
        using var udp = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0));
        return ((IPEndPoint)udp.Client!.LocalEndPoint!).Port;
    }

    private static (SettingsStore Store, HostCore Core, LogBuffer Log) CreateCore(string directory)
    {
        var store = new SettingsStore(Path.Combine(directory, "settings.json"));
        store.Load();
        store.Current.TcpPort = FreeTcpPort();
        store.Current.DiscoveryPort = FreeUdpPort();
        store.Current.Rss.Feeds.Clear();
        store.Current.Weather.Enabled = false;
        var log = new LogBuffer(500);
        var core = new HostCore(store, log);
        return (store, core, log);
    }

    [Fact]
    public async Task Hello105_notifies_after_capabilities_and_populates_device_list()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amity-filedevices-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (_, core, _) = CreateCore(directory);
            await core.StartAsync();
            try
            {
                var acceptEvent = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
                var handshakeEvent = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
                var counts = new List<int>();
                var notifications = 0;

                core.ClientsChanged += count =>
                {
                    lock (counts) counts.Add(count);
                    // Первое событие — принятие соединения (HELLO ещё не разобран),
                    // второе — завершение HELLO с известными возможностями.
                    var n = Interlocked.Increment(ref notifications);
                    if (n == 1) acceptEvent.TrySetResult();
                    else if (n == 2) handshakeEvent.TrySetResult();
                };

                using var client = new TcpClient();
                await client.ConnectAsync(IPAddress.Loopback, core.TcpPort);
                await using var stream = client.GetStream();

                // Первая строка — не HELLO: классификатор создаёт сессию, но версия
                // клиента ещё не известна, поэтому событие приходит с пустым списком
                // (воспроизводит баг: список устройств пуст при известном планшете).
                await WriteLineAsync(stream, "PING|1|0");
                await acceptEvent.Task.WaitAsync(TimeSpan.FromSeconds(10));

                Assert.Equal(1, core.Tcp.ClientCount);
                Assert.Empty(core.FileCapableDeviceIps());

                // HELLO 105: после него событие обязано прийти повторно, и планшет
                // появляется в списке устройств с передачей файлов.
                await WriteLineAsync(stream, "HELLO|AMITY-VP|1|105");
                await handshakeEvent.Task.WaitAsync(TimeSpan.FromSeconds(10));

                Assert.Equal(1, core.Tcp.ClientCount); // счётчик сохранён
                Assert.Equal(new[] { "127.0.0.1" }, core.FileCapableDeviceIps());
                lock (counts)
                {
                    Assert.Equal(new[] { 1, 1 }, counts.ToArray()); // оба события с верным счётом
                }
            }
            finally
            {
                await core.StopAsync();
            }
        }
        finally
        {
            Directory.Delete(directory, true);
        }
    }

    private static async Task WriteLineAsync(NetworkStream stream, string line)
    {
        var bytes = Protocol.Cp1251.GetBytes(line + Protocol.LineSeparator);
        await stream.WriteAsync(bytes);
        await stream.FlushAsync();
    }
}
