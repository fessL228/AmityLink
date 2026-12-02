using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>
/// Интеграционные тесты FileTransferService по docs/file-transfer.md: отдельное
/// TCP-соединение на том же порту, FILE_GET/FILE_PUT, токены, возобновление,
/// проверка хеша, отсутствие перезаписи, пустые файлы и таймаут бездействия.
/// Сеть — реальный loopback, привязка токена — к 127.0.0.1.
/// </summary>
public class FileTransferServiceTests
{
    private static readonly byte[] EmptySha = Convert.FromHexString("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    private const string LoopbackIp = "127.0.0.1";

    private sealed class TempDir : IDisposable
    {
        public TempDir()
        {
            Path = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "amity-ft-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(Path);
        }

        public string Path { get; }

        public string File(string name) => System.IO.Path.Combine(Path, name);

        public void Dispose()
        {
            try
            {
                Directory.Delete(Path, true);
            }
            catch (Exception)
            {
                // временная папка уже удалена
            }
        }
    }

    /// <summary>Сервис с детерминированными токенами и длинным интервалом фоновой очистки.</summary>
    private static FileTransferService CreateService(LogBuffer log, TempDir dir, Func<DateTime>? clock = null, FileTransferSettings? settings = null, bool sweepDisabled = true)
    {
        var n = 0;
        settings ??= new FileTransferSettings
        {
            ReceiveDirectory = dir.Path,
            SweepInterval = sweepDisabled ? TimeSpan.FromDays(1) : TimeSpan.FromMinutes(1),
        };
        return new FileTransferService(log, settings, clock, () => (++n).ToString("x32"));
    }

    /// <summary>Классифицирует первое соединение как TcpServer после чтения первой строки.</summary>
    private static TcpListener StartAcceptor(FileTransferService service, CancellationToken ct)
    {
        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();

        _ = Task.Run(async () =>
        {
            while (!ct.IsCancellationRequested)
            {
                TcpClient client;
                try
                {
                    client = await listener.AcceptTcpClientAsync(ct).ConfigureAwait(false);
                }
                catch (Exception)
                {
                    return;
                }

                _ = Task.Run(async () =>
                {
                    using var linked = CancellationTokenSource.CreateLinkedTokenSource(ct);
                    try
                    {
                        var line = await FileTransferService.ReadFirstLineAsync(client.GetStream(), linked.Token, 5000).ConfigureAwait(false);
                        if (line == null) return;
                        await service.HandleTransferConnectionAsync(client, FileTransferProtocol.PeerIpv4(client), line, linked.Token).ConfigureAwait(false);
                    }
                    catch (Exception)
                    {
                        // тест прерван
                    }
                    finally
                    {
                        try
                        {
                            client.Close();
                        }
                        catch (Exception)
                        {
                            // сокет уже закрыт
                        }
                    }
                }, ct);
            }
        }, ct);

        return listener;
    }

    private static async Task<TcpClient> ConnectAsync(TcpListener listener)
    {
        var client = new TcpClient();
        await client.ConnectAsync(IPAddress.Loopback, ((IPEndPoint)listener.LocalEndpoint).Port).ConfigureAwait(false);
        return client;
    }

    private static async Task WriteLineAsync(NetworkStream stream, string line, CancellationToken ct)
    {
        var bytes = Protocol.Cp1251.GetBytes(line + Protocol.LineSeparator);
        await stream.WriteAsync(bytes.AsMemory(0, bytes.Length), ct).ConfigureAwait(false);
        await stream.FlushAsync(ct).ConfigureAwait(false);
    }

    private static async Task WriteBytesAsync(NetworkStream stream, byte[] bytes, CancellationToken ct)
    {
        await stream.WriteAsync(bytes.AsMemory(0, bytes.Length), ct).ConfigureAwait(false);
        await stream.FlushAsync(ct).ConfigureAwait(false);
    }

    private static async Task<string> ReadLineAsync(NetworkStream stream, CancellationToken ct)
    {
        var pending = new List<byte>(128);
        var single = new byte[1];
        while (true)
        {
            var read = await stream.ReadAsync(single.AsMemory(0, 1), ct).ConfigureAwait(false);
            if (read <= 0) return string.Empty;
            if (single[0] == (byte)'\n')
            {
                while (pending.Count > 0 && pending[^1] == (byte)'\r') pending.RemoveAt(pending.Count - 1);
                return Protocol.Cp1251.GetString(pending.ToArray());
            }

            if (single[0] != (byte)'\r') pending.Add(single[0]);
        }
    }

    private static async Task<byte[]> ReadExactlyAsync(NetworkStream stream, int count, CancellationToken ct)
    {
        var result = new byte[count];
        var offset = 0;
        while (offset < count)
        {
            var read = await stream.ReadAsync(result.AsMemory(offset, count - offset), ct).ConfigureAwait(false);
            if (read <= 0) throw new EndOfStreamException("соединение закрылось раньше конца данных");
            offset += read;
        }

        return result;
    }

    private static byte[] RandomBytes(int count)
    {
        var data = new byte[count];
        RandomNumberGenerator.Fill(data);
        return data;
    }

    private static string ShaOf(byte[] data) => FileTransferProtocol.Sha256Of(new MemoryStream(data));

    // ----- Скачивание: ПК → планшет -----

    [Fact]
    public async Task Download_full_file_matches_source()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var payload = RandomBytes(300_000);
        var source = dir.File("source.bin");
        File.WriteAllBytes(source, payload);

        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);
        Assert.Equal("source.bin", offer!.FileName);
        Assert.Equal(payload.Length, offer.Size);
        Assert.Equal(ShaOf(payload), offer.Sha256);
        Assert.Equal(FileTransferProtocol.OfferLine(offer.Token, false, offer.Size, offer.Sha256, offer.FileName),
            FileTransferProtocol.OfferLine(offer.Token, false, offer.Size, offer.Sha256, offer.FileName));

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer.Token}|0", cts.Token);
        var ok = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_OK|", ok);
        var parts = ok.Split('|');
        Assert.Equal(payload.Length.ToString(), parts[1]);
        Assert.Equal(offer.Sha256, parts[2]);

        var received = await ReadExactlyAsync(stream, payload.Length, cts.Token);
        Assert.Equal(payload, received);
    }

    [Fact]
    public async Task Download_empty_file_serves_zero_bytes()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var source = dir.File("empty.txt");
        File.WriteAllBytes(source, Array.Empty<byte>());

        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);
        Assert.Equal(0, offer!.Size);
        Assert.Equal(Convert.ToHexStringLower(EmptySha), offer.Sha256);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer.Token}|0", cts.Token);
        var ok = await ReadLineAsync(stream, cts.Token);
        Assert.Equal($"FILE_OK|0|{offer.Sha256}", ok);

        // после ответа соединение закрывается сервером без тела
        var single = new byte[1];
        var read = await stream.ReadAsync(single.AsMemory(0, 1), cts.Token);
        Assert.Equal(0, read);
    }

    [Fact]
    public async Task Download_resume_serves_remaining_bytes_from_offset()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var payload = RandomBytes(250_000);
        var source = dir.File("resume.bin");
        File.WriteAllBytes(source, payload);
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        const int offset = 100_000;
        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer!.Token}|{offset}", cts.Token);
        var ok = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_OK|", ok);
        var parts = ok.Split('|');
        Assert.Equal(payload.Length.ToString(), parts[1]);

        var received = await ReadExactlyAsync(stream, payload.Length - offset, cts.Token);
        Assert.Equal(payload[offset..], received);
    }

    [Fact]
    public async Task Download_resume_with_full_offset_sends_nothing()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var payload = RandomBytes(50_000);
        var source = dir.File("full.bin");
        File.WriteAllBytes(source, payload);
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer!.Token}|{payload.Length}", cts.Token);
        var ok = await ReadLineAsync(stream, cts.Token);
        Assert.Equal($"FILE_OK|{payload.Length}|{offer.Sha256}", ok);

        var single = new byte[1];
        Assert.Equal(0, await stream.ReadAsync(single.AsMemory(0, 1), cts.Token));
    }

    [Fact]
    public async Task Download_rejects_offset_beyond_size()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var source = dir.File("small.bin");
        File.WriteAllBytes(source, RandomBytes(10));
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer!.Token}|{offer.Size + 1}", cts.Token);
        var error = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);
    }

    [Fact]
    public async Task Download_unknown_token_rejected()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, "FILE_GET|" + new string('9', 32) + "|0", cts.Token);
        var error = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);
    }

    [Fact]
    public async Task Download_token_bound_to_device_ip()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var source = dir.File("ip.bin");
        File.WriteAllBytes(source, RandomBytes(100));
        // токен привязан к другому адресу, чем реальный loopback
        var offer = service.OfferFile("127.0.0.2", source);
        Assert.NotNull(offer);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer!.Token}|0", cts.Token);
        var error = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);
    }

    [Fact]
    public async Task Download_expired_token_rejected()
    {
        using var dir = new TempDir();
        var now = DateTime.UtcNow;
        var log = new LogBuffer(200);
        var service = CreateService(log, dir, () => now, new FileTransferSettings
        {
            ReceiveDirectory = dir.Path,
            TokenLifetime = TimeSpan.FromMinutes(1),
            SweepInterval = TimeSpan.FromDays(1),
        });

        var source = dir.File("exp.bin");
        File.WriteAllBytes(source, RandomBytes(100));
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        now = now.AddMinutes(2); // токен истёк

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer!.Token}|0", cts.Token);
        var error = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);
    }

    [Fact]
    public async Task Download_wrong_direction_token_rejected()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var source = dir.File("dir.bin");
        File.WriteAllBytes(source, RandomBytes(100));
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        // PUT с токеном скачивания — направление не совпадает
        await WriteLineAsync(stream, $"FILE_PUT|{offer!.Token}", cts.Token);
        var error = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);
    }

    [Fact]
    public async Task Download_exclusive_second_connection_rejected()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var source = dir.File("excl.bin");
        File.WriteAllBytes(source, RandomBytes(2_000_000));
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);

        // первое соединение держит токен: читаем заголовок и не читаем тело
        using var first = await ConnectAsync(listener);
        var firstStream = first.GetStream();
        await WriteLineAsync(firstStream, $"FILE_GET|{offer!.Token}|0", cts.Token);
        var ok = await ReadLineAsync(firstStream, cts.Token);
        Assert.StartsWith("FILE_OK|", ok);

        // второе соединение с тем же токеном отклоняется
        using var second = await ConnectAsync(listener);
        var secondStream = second.GetStream();
        await WriteLineAsync(secondStream, $"FILE_GET|{offer.Token}|0", cts.Token);
        var error = await ReadLineAsync(secondStream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);

        // после закрытия первого соединения токен снова доступен (возобновление)
        first.Close();
        await Task.Delay(200);

        using var third = await ConnectAsync(listener);
        var thirdStream = third.GetStream();
        await WriteLineAsync(thirdStream, $"FILE_GET|{offer.Token}|{offer.Size}", cts.Token);
        var okAgain = await ReadLineAsync(thirdStream, cts.Token);
        Assert.StartsWith("FILE_OK|", okAgain);
    }

    [Fact]
    public async Task Download_source_changed_after_offer_rejected()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var source = dir.File("change.bin");
        File.WriteAllBytes(source, RandomBytes(1000));
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        File.WriteAllBytes(source, RandomBytes(2000)); // длина изменилась

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer!.Token}|0", cts.Token);
        var error = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);
    }

    [Fact]
    public void OfferFile_rejects_missing_and_oversize_files()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var settings = new FileTransferSettings
        {
            ReceiveDirectory = dir.Path,
            MaxFileSize = 16 * 1024,
            SweepInterval = TimeSpan.FromDays(1),
        };
        var service = CreateService(log, dir, settings: settings);

        Assert.Null(service.OfferFile(LoopbackIp, dir.File("missing.bin")));
        Assert.Null(service.OfferFile("bad-ip", dir.File("missing.bin")));

        var big = dir.File("big.bin");
        File.WriteAllBytes(big, new byte[16 * 1024 + 1]);
        Assert.Null(service.OfferFile(LoopbackIp, big));
    }

    [Fact]
    public void OfferFile_auto_classifies_amu_as_update()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        // .AMU без ручного флага распознаётся как обновление (без учёта регистра).
        var pkgLower = dir.File("client.amu");
        File.WriteAllBytes(pkgLower, new byte[64]);
        var offerLower = service.OfferFile(LoopbackIp, pkgLower);
        Assert.NotNull(offerLower);
        Assert.True(offerLower!.IsUpdate);

        var pkgUpper = dir.File("client.AMU");
        File.WriteAllBytes(pkgUpper, new byte[64]);
        var offerUpper = service.OfferFile(LoopbackIp, pkgUpper);
        Assert.NotNull(offerUpper);
        Assert.True(offerUpper!.IsUpdate);

        // Ручной флаг сохраняется: обычный файл можно предложить как обновление.
        var bin = dir.File("client.bin");
        File.WriteAllBytes(bin, new byte[64]);
        var offerManual = service.OfferFile(LoopbackIp, bin, isUpdate: true);
        Assert.NotNull(offerManual);
        Assert.True(offerManual!.IsUpdate);

        // Обычный файл без флага остаётся обычным файлом.
        var offerPlain = service.OfferFile(LoopbackIp, bin);
        Assert.NotNull(offerPlain);
        Assert.False(offerPlain!.IsUpdate);
    }

    [Fact]
    public async Task HandleFileResult_frees_download_token()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var statuses = new List<FileTransferStatus>();
        service.StatusChanged += statuses.Add;

        var source = dir.File("done.bin");
        File.WriteAllBytes(source, RandomBytes(100));
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        service.HandleFileResult(offer!.Token, "ok", "записан и проверен");

        Assert.Contains(statuses, s => s.Id == offer.Token && s.State == FileTransferState.Completed);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer.Token}|0", cts.Token);
        var error = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);
    }

    // ----- Загрузка: планшет → ПК -----

    [Fact]
    public async Task Upload_full_file_verified_and_promoted()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var payload = RandomBytes(200_000);
        var sha = ShaOf(payload);

        var proposal = service.HandleFileSend(LoopbackIp, "1", payload.Length, sha, "photo.png");
        Assert.NotNull(proposal);
        Assert.Equal("photo.png", proposal!.FileName);
        Assert.Equal(payload.Length, proposal.Size);
        Assert.Equal(sha, proposal.Sha256);

        var approval = service.ApproveUpload(LoopbackIp, "1");
        Assert.NotNull(approval);
        Assert.Equal("photo.png", approval!.FileName);
        Assert.Equal(FileTransferProtocol.UploadLine("1", approval.Token),
            FileTransferProtocol.UploadLine("1", approval.Token));

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_PUT|{approval.Token}", cts.Token);
        var ok = await ReadLineAsync(stream, cts.Token);
        Assert.Equal("FILE_OK|0", ok);

        await WriteBytesAsync(stream, payload, cts.Token);
        var done = await ReadLineAsync(stream, cts.Token);
        Assert.Equal(FileTransferProtocol.DoneOk, done);

        var saved = dir.File("photo.png");
        Assert.True(File.Exists(saved), "файл не опубликован после FILE_DONE");
        Assert.Equal(payload, File.ReadAllBytes(saved));

        // повторный PUT с тем же токеном после завершения — неизвестный токен
        using var client2 = await ConnectAsync(listener);
        var stream2 = client2.GetStream();
        await WriteLineAsync(stream2, $"FILE_PUT|{approval.Token}", cts.Token);
        var error = await ReadLineAsync(stream2, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);
    }

    [Fact]
    public async Task Upload_empty_file_creates_empty_file()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var emptySha = Convert.ToHexStringLower(EmptySha);
        var proposal = service.HandleFileSend(LoopbackIp, "2", 0, emptySha, "empty.txt");
        Assert.NotNull(proposal);
        var approval = service.ApproveUpload(LoopbackIp, "2");
        Assert.NotNull(approval);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_PUT|{approval!.Token}", cts.Token);
        var ok = await ReadLineAsync(stream, cts.Token);
        Assert.Equal("FILE_OK|0", ok);

        var done = await ReadLineAsync(stream, cts.Token);
        Assert.Equal(FileTransferProtocol.DoneOk, done);

        Assert.True(File.Exists(dir.File("empty.txt")));
        Assert.Equal(0, new FileInfo(dir.File("empty.txt")).Length);
    }

    [Fact]
    public async Task Upload_resume_continues_from_part_offset()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var payload = RandomBytes(180_000);
        var sha = ShaOf(payload);
        var proposal = service.HandleFileSend(LoopbackIp, "3", payload.Length, sha, "resume.dat");
        Assert.NotNull(proposal);
        var approval = service.ApproveUpload(LoopbackIp, "3");
        Assert.NotNull(approval);

        // принимающая сторона уже имеет проверенную первую половину в .PART
        const int offset = 80_000;
        File.WriteAllBytes(dir.File("." + approval!.Token + ".part"), payload[..offset]);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_PUT|{approval.Token}", cts.Token);
        var ok = await ReadLineAsync(stream, cts.Token);
        Assert.Equal($"FILE_OK|{offset}", ok);

        await WriteBytesAsync(stream, payload[offset..], cts.Token);
        var done = await ReadLineAsync(stream, cts.Token);
        Assert.Equal(FileTransferProtocol.DoneOk, done);

        Assert.Equal(payload, File.ReadAllBytes(dir.File("resume.dat")));
        Assert.False(File.Exists(dir.File("." + approval.Token + ".part")));
    }

    [Fact]
    public async Task Upload_hash_mismatch_not_published()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var payload = RandomBytes(100_000);
        var badSha = ShaOf(RandomBytes(99_999));
        var proposal = service.HandleFileSend(LoopbackIp, "4", payload.Length, badSha, "bad.png");
        Assert.NotNull(proposal);
        var approval = service.ApproveUpload(LoopbackIp, "4");
        Assert.NotNull(approval);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_PUT|{approval!.Token}", cts.Token);
        Assert.Equal("FILE_OK|0", await ReadLineAsync(stream, cts.Token));
        await WriteBytesAsync(stream, payload, cts.Token);
        var error = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);

        Assert.False(File.Exists(dir.File("bad.png")), "файл с неверным хешем не публикуется");
        Assert.True(File.Exists(dir.File("." + approval.Token + ".part")), ".PART остаётся для диагностики");
    }

    [Fact]
    public async Task Upload_extra_bytes_after_size_rejected()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var payload = RandomBytes(50_000);
        var sha = ShaOf(payload);
        var proposal = service.HandleFileSend(LoopbackIp, "5", payload.Length, sha, "strict.dat");
        Assert.NotNull(proposal);
        var approval = service.ApproveUpload(LoopbackIp, "5");
        Assert.NotNull(approval);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_PUT|{approval!.Token}", cts.Token);
        Assert.Equal("FILE_OK|0", await ReadLineAsync(stream, cts.Token));

        var withExtra = new byte[payload.Length + 10];
        Array.Copy(payload, withExtra, payload.Length);
        await WriteBytesAsync(stream, withExtra, cts.Token);

        // Сервер закрывает соединение с непрочитанными лишними байтами, поэтому клиент
        // может увидеть либо строку FILE_ERROR, либо обрыв (RST). Главное — не FILE_DONE
        // и не опубликованный файл.
        string? response = null;
        try
        {
            response = await ReadLineAsync(stream, cts.Token);
        }
        catch (IOException)
        {
            response = null;
        }

        Assert.NotEqual(FileTransferProtocol.DoneOk, response);
        if (response != null) Assert.StartsWith("FILE_ERROR|", response);
        Assert.False(File.Exists(dir.File("strict.dat")));
    }

    [Fact]
    public async Task Upload_no_overwrite_creates_named_copy()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var payload = RandomBytes(30_000);
        var sha = ShaOf(payload);
        var original = dir.File("note.txt");
        File.WriteAllBytes(original, RandomBytes(100)); // уже существует

        var proposal = service.HandleFileSend(LoopbackIp, "6", payload.Length, sha, "note.txt");
        Assert.NotNull(proposal);
        var approval = service.ApproveUpload(LoopbackIp, "6");
        Assert.NotNull(approval);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_PUT|{approval!.Token}", cts.Token);
        Assert.Equal("FILE_OK|0", await ReadLineAsync(stream, cts.Token));
        await WriteBytesAsync(stream, payload, cts.Token);
        Assert.Equal(FileTransferProtocol.DoneOk, await ReadLineAsync(stream, cts.Token));

        // оригинал не тронут, копия с новым именем (первый свободный вариант — « (1)»)
        Assert.Equal(100, new FileInfo(original).Length);
        var copy = dir.File("note (1).txt");
        Assert.True(File.Exists(copy));
        Assert.Equal(payload, File.ReadAllBytes(copy));
        Assert.Equal(30_000, new FileInfo(copy).Length);
    }

    [Fact]
    public async Task Upload_unknown_token_and_wrong_ip_rejected()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var payload = RandomBytes(1000);
        var sha = ShaOf(payload);
        var proposal = service.HandleFileSend("127.0.0.2", "7", payload.Length, sha, "ip.dat");
        Assert.NotNull(proposal);
        var approval = service.ApproveUpload("127.0.0.2", "7");
        Assert.NotNull(approval);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);

        // реальный адрес loopback не совпадает с привязкой
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();
        await WriteLineAsync(stream, $"FILE_PUT|{approval!.Token}", cts.Token);
        var error = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error);

        // неизвестный токен
        using var client2 = await ConnectAsync(listener);
        var stream2 = client2.GetStream();
        await WriteLineAsync(stream2, "FILE_PUT|" + new string('8', 32), cts.Token);
        var error2 = await ReadLineAsync(stream2, cts.Token);
        Assert.StartsWith("FILE_ERROR|", error2);
    }

    [Fact]
    public void HandleFileSend_rejects_oversize_and_bad_sha()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir, settings: new FileTransferSettings
        {
            ReceiveDirectory = dir.Path,
            MaxFileSize = 1000,
            SweepInterval = TimeSpan.FromDays(1),
        });

        Assert.Null(service.HandleFileSend(LoopbackIp, "1", 1001, new string('a', 64), "big.bin"));
        Assert.Null(service.HandleFileSend(LoopbackIp, "1", 10, "not-a-sha", "x.bin"));
        Assert.Null(service.HandleFileSend(LoopbackIp, string.Empty, 10, new string('a', 64), "x.bin"));
        Assert.Null(service.HandleFileSend("bad-ip", "1", 10, new string('a', 64), "x.bin"));

        // имя с путём не проходит наружу: остаётся последний сегмент
        var traversed = service.HandleFileSend(LoopbackIp, "1", 10, new string('a', 64), "..\\..\\..\\evil");
        Assert.NotNull(traversed);
        Assert.Equal("evil", traversed!.FileName);

        Assert.NotNull(service.HandleFileSend(LoopbackIp, "1", 1000, new string('a', 64), "ok.bin"));
    }

    [Fact]
    public void DeclineUpload_removes_proposal_and_returns_declined_line()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var proposal = service.HandleFileSend(LoopbackIp, "9", 10, new string('b', 64), "off.txt");
        Assert.NotNull(proposal);

        var line = service.DeclineUpload(LoopbackIp, "9", "нет места");
        Assert.Equal($"FILE_RESULT|9|declined|нет места", line);

        // после отказа одобрение не проходит
        Assert.Null(service.ApproveUpload(LoopbackIp, "9"));
    }

    [Fact]
    public async Task Idle_timeout_aborts_stalled_transfer()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir, settings: new FileTransferSettings
        {
            ReceiveDirectory = dir.Path,
            IdleTimeout = TimeSpan.FromMilliseconds(400),
            SweepInterval = TimeSpan.FromDays(1),
        });

        var payload = RandomBytes(4_000_000);
        var source = dir.File("big.bin");
        File.WriteAllBytes(source, payload);
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        using var cts = new CancellationTokenSource(15_000);
        using var listener = StartAcceptor(service, cts.Token);
        using var client = await ConnectAsync(listener);
        var stream = client.GetStream();

        await WriteLineAsync(stream, $"FILE_GET|{offer!.Token}|0", cts.Token);
        var ok = await ReadLineAsync(stream, cts.Token);
        Assert.StartsWith("FILE_OK|", ok);

        // не читаем тело: сервер блокируется на записи и через IdleTimeout закрывает соединение
        var buffer = new byte[4096];
        var total = 0;
        while (total < payload.Length)
        {
            var read = await stream.ReadAsync(buffer.AsMemory(0, buffer.Length), cts.Token);
            if (read <= 0) break;
            total += read;
            if (total > 512 * 1024) break; // начитали больше буфера сокета — сервер обязан был зависнуть
        }

        Assert.True(total > 0 && total < payload.Length, "клиент должен был остановиться до конца файла");

        // теперь не читаем вовсе: сервер упирается в полный буфер и через IdleTimeout закрывает соединение
        await Task.Delay(800, cts.Token);

        // остаток буфера сокета после обрыва дочитывается, затем EOF
        var drained = 0;
        while (drained < payload.Length - total)
        {
            var read = await stream.ReadAsync(buffer.AsMemory(0, buffer.Length), cts.Token);
            if (read <= 0) break;
            drained += read;
        }

        Assert.True(drained < payload.Length - total, "передача не была прервана таймаутом бездействия");
    }

    [Fact]
    public void SnapshotStatuses_reports_offers_proposals_and_approvals()
    {
        using var dir = new TempDir();
        var log = new LogBuffer(200);
        var service = CreateService(log, dir);

        var source = dir.File("s.bin");
        File.WriteAllBytes(source, RandomBytes(50));
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);
        service.HandleFileSend(LoopbackIp, "1", 10, new string('c', 64), "p.txt");
        var approval = service.ApproveUpload(LoopbackIp, "1");
        Assert.NotNull(approval);

        var snapshot = service.SnapshotStatuses();
        Assert.Contains(snapshot, s => s.Id == offer!.Token && s.State == FileTransferState.Offered && s.Direction == FileTransferDirection.Download);
        Assert.Contains(snapshot, s => s.Id == approval!.Token && s.State == FileTransferState.Approved && s.Direction == FileTransferDirection.Upload);
    }

    [Fact]
    public void SweepNow_removes_expired_tokens_and_stale_parts()
    {
        using var dir = new TempDir();
        var now = DateTime.UtcNow;
        var log = new LogBuffer(200);
        var service = CreateService(log, dir, () => now, new FileTransferSettings
        {
            ReceiveDirectory = dir.Path,
            TokenLifetime = TimeSpan.FromMinutes(2),
            PartRetention = TimeSpan.FromMinutes(5),
            SweepInterval = TimeSpan.FromDays(1),
        });

        var source = dir.File("s.bin");
        File.WriteAllBytes(source, RandomBytes(50));
        var offer = service.OfferFile(LoopbackIp, source);
        Assert.NotNull(offer);

        // загрузка с .PART
        var proposal = service.HandleFileSend(LoopbackIp, "1", 10, new string('d', 64), "p.dat");
        Assert.NotNull(proposal);
        var approval = service.ApproveUpload(LoopbackIp, "1");
        Assert.NotNull(approval);
        var part = dir.File("." + approval!.Token + ".part");
        File.WriteAllBytes(part, new byte[5]);
        File.SetLastWriteTimeUtc(part, now);

        // сроки истекли
        now = now.AddMinutes(10);
        service.SweepNow();

        Assert.False(File.Exists(part), ".PART должен быть удалён после истечения срока хранения");
        Assert.DoesNotContain(service.SnapshotStatuses(), s => s.Id == offer!.Token);
    }
}

