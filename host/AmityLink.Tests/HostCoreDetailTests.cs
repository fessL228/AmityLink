using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Интеграционные проверки деталей протокола на живом TCP-сервере хоста: клиент 105
/// получает DETAILS|1 после FEATURE и может установить будильник (ALARM_SET → ALARM_SET_ACK
/// и рассылка ALARM); клиент 104 не получает ни DETAILS|1, ни NEWS_REF.
/// </summary>
public class HostCoreDetailTests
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

    /// <summary>Построчное чтение ответов сервера с общим таймаутом.</summary>
    private sealed class ServerReader
    {
        private readonly NetworkStream _stream;

        public ServerReader(NetworkStream stream)
        {
            _stream = stream;
        }

        /// <summary>Читает строки до тех пор, пока predicate не совпадёт; возвращает все прочитанные строки.</summary>
        public async Task<IReadOnlyList<string>> ReadUntilAsync(Func<string, bool> predicate, TimeSpan timeout)
        {
            var lines = new List<string>();
            using var cts = new CancellationTokenSource(timeout);
            var pending = new List<byte>();
            var buffer = new byte[2048];
            while (!cts.IsCancellationRequested)
            {
                int read;
                try
                {
                    read = await _stream.ReadAsync(buffer.AsMemory(0, buffer.Length), cts.Token);
                }
                catch (OperationCanceledException)
                {
                    throw new TimeoutException("сервер не прислал ожидаемую строку: " + string.Join(" | ", lines));
                }

                if (read <= 0) throw new IOException("соединение закрыто: " + string.Join(" | ", lines));

                for (var i = 0; i < read; i++)
                {
                    var value = buffer[i];
                    if (value == (byte)'\r') continue;
                    if (value == (byte)'\n')
                    {
                        var line = Protocol.Cp1251.GetString(pending.ToArray());
                        pending.Clear();
                        if (line.Length == 0) continue;
                        lines.Add(line);
                        if (predicate(line)) return lines;
                        continue;
                    }

                    pending.Add(value);
                }
            }

            throw new TimeoutException("сервер не прислал ожидаемую строку: " + string.Join(" | ", lines));
        }
    }

    [Fact]
    public async Task Client105_gets_details_and_sets_alarm()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amity-details-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (_, core, _) = CreateCore(directory);
            await core.StartAsync();
            try
            {
                using var client = new TcpClient();
                await client.ConnectAsync(IPAddress.Loopback, core.TcpPort);
                await using var stream = client.GetStream();
                var reader = new ServerReader(stream);

                await WriteLineAsync(stream, "HELLO|AMITY-VP|1|105");
                var handshake = await reader.ReadUntilAsync(line => line == "DETAILS|1", TimeSpan.FromSeconds(10));
                Assert.Contains("FEATURE|1", handshake);
                Assert.Equal("DETAILS|1", handshake[^1]);

                // Пустой RSS: NEWS_REF не приходит, но каскад NEWS_BEGIN/NEWS_END есть.
                var snapshot = await reader.ReadUntilAsync(line => line == "NEWS_END", TimeSpan.FromSeconds(10));
                Assert.DoesNotContain(snapshot, line => line.StartsWith("NEWS_REF|", StringComparison.Ordinal));

                // Ошибочное время — error.
                await WriteLineAsync(stream, "ALARM_SET|2460|1");
                Assert.Equal("ALARM_SET_ACK|error",
                    (await reader.ReadUntilAsync(line => line.StartsWith("ALARM_SET_ACK|", StringComparison.Ordinal), TimeSpan.FromSeconds(10)))[^1]);

                // Корректное время — ok и рассылка ALARM с новым временем.
                await WriteLineAsync(stream, "ALARM_SET|0715|1");
                var alarmLines = await reader.ReadUntilAsync(line => line.StartsWith("ALARM_SET_ACK|", StringComparison.Ordinal), TimeSpan.FromSeconds(10));
                Assert.Equal("ALARM_SET_ACK|ok", alarmLines[^1]);
                if (!alarmLines.Any(line => line.StartsWith("ALARM|", StringComparison.Ordinal) && line.Contains("|0715|")))
                {
                    await reader.ReadUntilAsync(line => line.StartsWith("ALARM|", StringComparison.Ordinal) && line.Contains("|0715|"), TimeSpan.FromSeconds(10));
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

    [Fact]
    public async Task Client105_news_open_validation_and_weather_detail_empty()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amity-details-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (_, core, _) = CreateCore(directory);
            await core.StartAsync();
            try
            {
                using var client = new TcpClient();
                await client.ConnectAsync(IPAddress.Loopback, core.TcpPort);
                await using var stream = client.GetStream();
                var reader = new ServerReader(stream);

                await WriteLineAsync(stream, "HELLO|AMITY-VP|1|105");
                await reader.ReadUntilAsync(line => line == "DETAILS|1", TimeSpan.FromSeconds(10));

                // Неизвестный id (лента пуста) — none, без текста.
                await WriteLineAsync(stream, "NEWS_OPEN|0123456789abcdef0123456789abcdef|0");
                var unknown = await reader.ReadUntilAsync(line => line == "NEWS_TEXT_END", TimeSpan.FromSeconds(10));
                Assert.Contains("NEWS_TEXT_BEGIN|0123456789abcdef0123456789abcdef|0|0|none", unknown);

                // Некорректный id — отказ без загрузки и без текста.
                await WriteLineAsync(stream, "NEWS_OPEN|not-a-news-id|0");
                var invalid = await reader.ReadUntilAsync(line => line == "NEWS_TEXT_END", TimeSpan.FromSeconds(10));
                Assert.Contains(invalid, line => line.StartsWith("NEWS_TEXT_BEGIN|not-a-news-id|0|0|none", StringComparison.Ordinal));

                // Некорректная страница — отказ.
                await WriteLineAsync(stream, "NEWS_OPEN|0123456789abcdef0123456789abcdef|-1");
                var badPage = await reader.ReadUntilAsync(line => line == "NEWS_TEXT_END", TimeSpan.FromSeconds(10));
                Assert.Contains(badPage, line => line.StartsWith("NEWS_TEXT_BEGIN|0123456789abcdef0123456789abcdef|0|0|none", StringComparison.Ordinal));

                // Погода выключена: детальный прогноз пустой, но кадры приходят.
                await WriteLineAsync(stream, "WX_DETAIL_REQ");
                var wx = await reader.ReadUntilAsync(line => line.StartsWith("WX_DETAIL_BEGIN|", StringComparison.Ordinal), TimeSpan.FromSeconds(10));
                Assert.Equal("WX_DETAIL_BEGIN|0", wx[^1]);
                await reader.ReadUntilAsync(line => line == "WX_DETAIL_END", TimeSpan.FromSeconds(10));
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

    [Fact]
    public async Task Client104_does_not_get_details_or_news_ref()
    {
        var directory = Path.Combine(Path.GetTempPath(), "amity-details-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try
        {
            var (_, core, _) = CreateCore(directory);
            await core.StartAsync();
            try
            {
                using var client = new TcpClient();
                await client.ConnectAsync(IPAddress.Loopback, core.TcpPort);
                await using var stream = client.GetStream();
                var reader = new ServerReader(stream);

                await WriteLineAsync(stream, "HELLO|AMITY-VP|1|104");
                await WriteLineAsync(stream, "PING|104|0");
                var lines = await reader.ReadUntilAsync(line => line.StartsWith("PONG|104|", StringComparison.Ordinal), TimeSpan.FromSeconds(10));

                Assert.Contains("FEATURE|1", lines);
                Assert.Contains("FILES|1", lines);
                Assert.DoesNotContain(lines, line => line == "DETAILS|1");
                Assert.DoesNotContain(lines, line => line.StartsWith("NEWS_REF|", StringComparison.Ordinal));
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
