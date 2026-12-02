using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;

namespace AmityLink.Host;

/// <summary>
/// Строки протокола передачи файлов (docs/file-transfer.md): команды управляющего
/// соединения FILE_OFFER/FILE_SEND/FILE_UPLOAD/FILE_RESULT и первые строки
/// отдельного соединения FILE_GET/FILE_PUT. Текст — CP1251, конец строки — CRLF,
/// тело файла идёт после ответа без текстового кодирования.
/// </summary>
public static class FileTransferProtocol
{
    public const string OfferCommand = "FILE_OFFER";
    public const string SendCommand = "FILE_SEND";
    public const string UploadCommand = "FILE_UPLOAD";
    public const string ResultCommand = "FILE_RESULT";
    public const string GetCommand = "FILE_GET";
    public const string PutCommand = "FILE_PUT";
    public const string OkCommand = "FILE_OK";
    public const string DoneCommand = "FILE_DONE";
    public const string ErrorCommand = "FILE_ERROR";

    public const string OutcomeOk = "ok";
    public const string OutcomeError = "error";
    public const string OutcomeDeclined = "declined";

    /// <summary>Максимальная длина имени файла в полях протокола, символов.</summary>
    public const int MaxFileNameLength = 127;

    /// <summary>Максимальная длина id предложения планшета, символов.</summary>
    public const int MaxIdLength = 20;

    /// <summary>Максимальная длина поля FILE_RESULT: токен 32 hex либо id предложения до 20 символов.</summary>
    public const int MaxTokenOrIdLength = 32;

    public const string DoneOk = "FILE_DONE|ok";

    /// <summary>Новый токен: 32 шестнадцатеричных символа в нижнем регистре (128 бит энтропии).</summary>
    public static string NewToken()
    {
        Span<byte> bytes = stackalloc byte[16];
        RandomNumberGenerator.Fill(bytes);
        return Convert.ToHexStringLower(bytes);
    }

    public static bool IsValidToken(string? token) =>
        token != null && token.Length == 32 && AllHex(token);

    public static bool IsValidSha256(string? sha) =>
        sha != null && sha.Length == 64 && AllHex(sha);

    private static bool AllHex(string text)
    {
        foreach (var c in text)
        {
            if (c is not (>= '0' and <= '9' or >= 'a' and <= 'f' or >= 'A' and <= 'F')) return false;
        }

        return true;
    }

    /// <summary>Строка предложения ПК → планшет.</summary>
    public static string OfferLine(string token, bool isUpdate, long size, string sha256, string name) =>
        FormattableString.Invariant($"{OfferCommand}|{token}|{(isUpdate ? "update" : "file")}|{size}|{sha256}|{SafeFileName(name)}");

    /// <summary>Разрешение загрузки ПК → планшет.</summary>
    public static string UploadLine(string id, string token) =>
        FormattableString.Invariant($"{UploadCommand}|{Field(id, MaxIdLength)}|{token}");

    /// <summary>Подтверждение приёма, ошибка или отказ (обе стороны).</summary>
    public static string ResultLine(string tokenOrId, string outcome, string? text) =>
        FormattableString.Invariant($"{ResultCommand}|{Field(tokenOrId, MaxTokenOrIdLength)}|{outcome}|{Protocol.CleanText(text)}");

    /// <summary>Ответ на FILE_GET: размер и хеш всего файла, затем тело.</summary>
    public static string OkLine(long size, string sha256) =>
        FormattableString.Invariant($"{OkCommand}|{size}|{sha256}");

    /// <summary>Ответ на FILE_PUT: смещение, с которого принимающая сторона ждёт данные.</summary>
    public static string OkOffsetLine(long offset) =>
        FormattableString.Invariant($"{OkCommand}|{offset}");

    public static string ErrorLine(string? text) =>
        FormattableString.Invariant($"{ErrorCommand}|{Protocol.CleanText(text)}");

    /// <summary>
    /// Первая строка отдельного соединения относится к передаче файлов?
    /// Используется TcpServer для выбора между FileTransferService и ClientSession.
    /// </summary>
    public static bool IsTransferFirstLine(string? line)
    {
        if (string.IsNullOrEmpty(line)) return false;
        return line.StartsWith(GetCommand + "|", StringComparison.Ordinal) ||
               line.StartsWith(PutCommand + "|", StringComparison.Ordinal);
    }

    /// <summary>FILE_GET|&lt;token&gt;|&lt;offset&gt; — планшет продолжает скачивание со смещения.</summary>
    public static bool TryParseGetLine(string? line, out string token, out long offset)
    {
        token = string.Empty;
        offset = 0;
        if (string.IsNullOrEmpty(line)) return false;
        var parts = line.Split('|');
        if (parts.Length != 3 || parts[0] != GetCommand) return false;
        if (!IsValidToken(parts[1])) return false;
        if (!long.TryParse(parts[2].Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out offset) || offset < 0) return false;
        token = parts[1].ToLowerInvariant();
        return true;
    }

    /// <summary>FILE_PUT|&lt;token&gt; — планшет загружает файл на ПК.</summary>
    public static bool TryParsePutLine(string? line, out string token)
    {
        token = string.Empty;
        if (string.IsNullOrEmpty(line)) return false;
        var parts = line.Split('|');
        if (parts.Length != 2 || parts[0] != PutCommand) return false;
        if (!IsValidToken(parts[1])) return false;
        token = parts[1].ToLowerInvariant();
        return true;
    }

    /// <summary>FILE_SEND|&lt;id&gt;|&lt;size&gt;|&lt;sha256&gt;|&lt;name&gt; — планшет предлагает загрузку.</summary>
    public static bool TryParseFileSend(string? line, out string id, out long size, out string sha256, out string name)
    {
        id = string.Empty;
        size = 0;
        sha256 = string.Empty;
        name = string.Empty;
        if (string.IsNullOrEmpty(line)) return false;
        var parts = line.Split('|');
        if (parts.Length != 5 || parts[0] != SendCommand) return false;

        id = Field(parts[1], MaxIdLength);
        if (id.Length == 0) return false;

        if (!long.TryParse(parts[2].Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out size) || size < 0) return false;

        sha256 = parts[3].Trim().ToLowerInvariant();
        if (!IsValidSha256(sha256)) return false;

        name = SafeFileName(parts[4]);
        if (name.Length == 0) return false;

        return true;
    }

    /// <summary>FILE_RESULT|&lt;token-or-id&gt;|&lt;ok/error/declined&gt;|&lt;text&gt;.</summary>
    public static bool TryParseFileResult(string? line, out string tokenOrId, out string outcome, out string text)
    {
        tokenOrId = string.Empty;
        outcome = string.Empty;
        text = string.Empty;
        if (string.IsNullOrEmpty(line)) return false;
        var parts = line.Split('|');
        if (parts.Length != 4 || parts[0] != ResultCommand) return false;
        if (parts[2] is not (OutcomeOk or OutcomeError or OutcomeDeclined)) return false;
        tokenOrId = Field(parts[1], MaxTokenOrIdLength);
        if (tokenOrId.Length == 0) return false;
        outcome = parts[2];
        text = Protocol.CleanText(parts[3]);
        return true;
    }

    /// <summary>
    /// Безопасное имя файла: только последний сегмент пути, без управляющих
    /// символов и разделителя «|», без точек/пробелов в конце, без
    /// зарезервированных имён Windows. Пустая строка — имя недопустимо.
    /// </summary>
    public static string SafeFileName(string? name, int maxLength = MaxFileNameLength)
    {
        if (string.IsNullOrWhiteSpace(name) || maxLength <= 0) return string.Empty;

        var leaf = name.Replace('/', Path.DirectorySeparatorChar).Replace('\\', Path.DirectorySeparatorChar);
        var separatorIndex = leaf.LastIndexOf(Path.DirectorySeparatorChar);
        if (separatorIndex >= 0) leaf = leaf[(separatorIndex + 1)..];

        var builder = new StringBuilder(leaf.Length);
        foreach (var ch in leaf)
        {
            if (builder.Length >= maxLength) break;
            if (char.IsControl(ch) || ch is '|' or ':' or '/' or '\\')
            {
                builder.Append('_');
                continue;
            }

            builder.Append(ch);
        }

        var result = builder.ToString().TrimEnd('.', ' ');
        if (result.Length == 0) return string.Empty;

        var baseName = result;
        var dot = result.IndexOf('.');
        if (dot >= 0) baseName = result[..dot];
        if (IsReservedDeviceName(baseName)) result = "_" + result;

        return result;
    }

    private static bool IsReservedDeviceName(string name)
    {
        if (name.Length == 0) return false;
        var upper = name.ToUpperInvariant();
        if (upper is "CON" or "PRN" or "AUX" or "NUL") return true;
        if (upper.Length == 4 && upper.StartsWith("COM", StringComparison.Ordinal) && upper[3] is >= '1' and <= '9') return true;
        if (upper.Length == 4 && upper.StartsWith("LPT", StringComparison.Ordinal) && upper[3] is >= '1' and <= '9') return true;
        return false;
    }

    /// <summary>Поле одной строкой: «|» заменяется на «/», управляющие символы убираются.</summary>
    private static string Field(string? text, int maxLength) =>
        Protocol.Truncate(Protocol.CleanText(text), maxLength);

    /// <summary>
    /// IPv4 адрес устройства для привязки токена. Принимает «1.2.3.4» и IPv4-mapped
    /// IPv6 («::ffff:1.2.3.4»), остальное — null.
    /// </summary>
    public static string? NormalizeDeviceIp(string? ip)
    {
        if (string.IsNullOrWhiteSpace(ip)) return null;
        if (!IPAddress.TryParse(ip.Trim(), out var address)) return null;

        if (address.AddressFamily == AddressFamily.InterNetworkV6)
        {
            if (!address.IsIPv4MappedToIPv6) return null;
            address = address.MapToIPv4();
        }

        if (address.AddressFamily != AddressFamily.InterNetwork) return null;
        return address.ToString();
    }

    /// <summary>IPv4 удалённого конца соединения (null — адрес не IPv4 или сокет закрыт).</summary>
    public static string? PeerIpv4(TcpClient client)
    {
        try
        {
            if (client.Client.RemoteEndPoint is not IPEndPoint endpoint) return null;
            return NormalizeDeviceIp(endpoint.Address.ToString());
        }
        catch (Exception)
        {
            return null;
        }
    }

    /// <summary>SHA-256 файла в 64 hex-символа нижнего регистра (файл открыт с FileShare.Read).</summary>
    public static string ComputeSha256(string path)
    {
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        return Sha256Of(stream);
    }

    public static string Sha256Of(Stream stream)
    {
        using var sha = SHA256.Create();
        return Convert.ToHexStringLower(sha.ComputeHash(stream));
    }
}
