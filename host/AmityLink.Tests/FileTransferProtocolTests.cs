using AmityLink.Host;
using Xunit;

namespace AmityLink.Tests;

/// <summary>Проверка строк протокола передачи файлов и вспомогательных функций.</summary>
public class FileTransferProtocolTests
{
    [Fact]
    public void NewToken_is_32_lowercase_hex()
    {
        for (var i = 0; i < 200; i++)
        {
            var token = FileTransferProtocol.NewToken();
            Assert.Equal(32, token.Length);
            Assert.True(FileTransferProtocol.IsValidToken(token));
            Assert.Equal(token, token.ToLowerInvariant());
        }
    }

    [Fact]
    public void IsValidToken_and_IsValidSha256_reject_bad_length_and_non_hex()
    {
        Assert.False(FileTransferProtocol.IsValidToken(string.Empty));
        Assert.False(FileTransferProtocol.IsValidToken(new string('a', 31)));
        Assert.False(FileTransferProtocol.IsValidToken(new string('g', 32)));
        Assert.True(FileTransferProtocol.IsValidToken(new string('A', 32)));

        Assert.False(FileTransferProtocol.IsValidSha256(string.Empty));
        Assert.False(FileTransferProtocol.IsValidSha256(new string('0', 63)));
        Assert.False(FileTransferProtocol.IsValidSha256(new string('x', 64)));
        Assert.True(FileTransferProtocol.IsValidSha256(new string('f', 64)));
    }

    [Theory]
    [InlineData("photo.png", "photo.png")]
    [InlineData(@"..\..\evil.txt", "evil.txt")]
    [InlineData("a/b/c.txt", "c.txt")]
    [InlineData("bad|name.txt", "bad_name.txt")]
    [InlineData("control\u0000\u001fname", "control__name")]
    [InlineData("trailing..", "trailing")]
    [InlineData("space ", "space")]
    [InlineData("CON", "_CON")]
    [InlineData("con.txt", "_con.txt")]
    [InlineData("PRN", "_PRN")]
    [InlineData("COM1", "_COM1")]
    [InlineData("lpt9.bin", "_lpt9.bin")]
    [InlineData("AUX", "_AUX")]
    [InlineData("NUL", "_NUL")]
    [InlineData("normal file (2).txt", "normal file (2).txt")]
    public void SafeFileName_strips_paths_controls_and_reserved_names(string input, string expected)
    {
        Assert.Equal(expected, FileTransferProtocol.SafeFileName(input));
    }

    [Fact]
    public void SafeFileName_rejects_empty_and_pure_dots()
    {
        Assert.Equal(string.Empty, FileTransferProtocol.SafeFileName(string.Empty));
        Assert.Equal(string.Empty, FileTransferProtocol.SafeFileName("..."));
        Assert.Equal(string.Empty, FileTransferProtocol.SafeFileName("   "));
        Assert.Equal(string.Empty, FileTransferProtocol.SafeFileName(@"\"));
    }

    [Fact]
    public void SafeFileName_truncates_to_max_length()
    {
        var name = new string('a', 300);
        var result = FileTransferProtocol.SafeFileName(name);
        Assert.Equal(FileTransferProtocol.MaxFileNameLength, result.Length);
        Assert.Equal(name[..FileTransferProtocol.MaxFileNameLength], result);
    }

    [Theory]
    [InlineData("192.168.1.50", "192.168.1.50")]
    [InlineData("::ffff:192.168.1.50", "192.168.1.50")]
    [InlineData("::ffff:c0a8:0132", "192.168.1.50")]
    public void NormalizeDeviceIp_maps_ipv4_and_mapped_ipv6(string input, string expected)
    {
        Assert.Equal(expected, FileTransferProtocol.NormalizeDeviceIp(input));
    }

    [Theory]
    [InlineData("")]
    [InlineData("not-an-ip")]
    [InlineData("fe80::1")]
    [InlineData("192.168.1.300")]
    public void NormalizeDeviceIp_rejects_invalid_or_non_ipv4(string input)
    {
        Assert.Null(FileTransferProtocol.NormalizeDeviceIp(input));
    }

    [Fact]
    public void IsTransferFirstLine_recognizes_get_and_put_only()
    {
        Assert.True(FileTransferProtocol.IsTransferFirstLine("FILE_GET|a|0"));
        Assert.True(FileTransferProtocol.IsTransferFirstLine("FILE_PUT|a"));
        Assert.False(FileTransferProtocol.IsTransferFirstLine("HELLO|AmityLink|1|102"));
        Assert.False(FileTransferProtocol.IsTransferFirstLine("FILE_GET"));
        Assert.False(FileTransferProtocol.IsTransferFirstLine(string.Empty));
        Assert.False(FileTransferProtocol.IsTransferFirstLine(null));
    }

    [Fact]
    public void TryParseGetLine_parses_valid_and_rejects_bad()
    {
        var token = new string('a', 32);
        Assert.True(FileTransferProtocol.TryParseGetLine($"FILE_GET|{token}|0", out var parsed, out var offset));
        Assert.Equal(token, parsed);
        Assert.Equal(0, offset);

        Assert.True(FileTransferProtocol.TryParseGetLine($"FILE_GET|{token}|12345", out _, out offset));
        Assert.Equal(12345, offset);

        Assert.False(FileTransferProtocol.TryParseGetLine("FILE_GET|bad-token|0", out _, out _));
        Assert.False(FileTransferProtocol.TryParseGetLine($"FILE_GET|{token}|-1", out _, out _));
        Assert.False(FileTransferProtocol.TryParseGetLine($"FILE_GET|{token}|abc", out _, out _));
        Assert.False(FileTransferProtocol.TryParseGetLine($"FILE_GET|{token}", out _, out _));
        Assert.False(FileTransferProtocol.TryParseGetLine($"FILE_GET|{token}|0|extra", out _, out _));
        Assert.False(FileTransferProtocol.TryParseGetLine("FILE_PUT|" + token, out _, out _));
    }

    [Fact]
    public void TryParsePutLine_parses_valid_and_rejects_bad()
    {
        var token = new string('a', 32);
        Assert.True(FileTransferProtocol.TryParsePutLine($"FILE_PUT|{token}", out var parsed));
        Assert.Equal(token, parsed);

        Assert.False(FileTransferProtocol.TryParsePutLine("FILE_PUT|short", out _));
        Assert.False(FileTransferProtocol.TryParsePutLine($"FILE_PUT|{token}|0", out _));
        Assert.False(FileTransferProtocol.TryParsePutLine("FILE_GET|" + token + "|0", out _));
    }

    [Fact]
    public void TryParseFileSend_parses_valid_and_rejects_bad()
    {
        var sha = new string('1', 64);
        Assert.True(FileTransferProtocol.TryParseFileSend($"FILE_SEND|7|{1024}|{sha}|report.txt", out var id, out var size, out var parsedSha, out var name));
        Assert.Equal("7", id);
        Assert.Equal(1024, size);
        Assert.Equal(sha, parsedSha);
        Assert.Equal("report.txt", name);

        // хеш приводится к нижнему регистру
        Assert.True(FileTransferProtocol.TryParseFileSend($"FILE_SEND|7|0|{sha.ToUpperInvariant()}|a.txt", out _, out _, out parsedSha, out _));
        Assert.Equal(sha, parsedSha);

        Assert.False(FileTransferProtocol.TryParseFileSend("FILE_SEND||0|" + sha + "|a.txt", out _, out _, out _, out _));
        Assert.False(FileTransferProtocol.TryParseFileSend("FILE_SEND|7|-1|" + sha + "|a.txt", out _, out _, out _, out _));
        Assert.False(FileTransferProtocol.TryParseFileSend("FILE_SEND|7|10|bad|a.txt", out _, out _, out _, out _));
        Assert.False(FileTransferProtocol.TryParseFileSend("FILE_SEND|7|10|" + sha, out _, out _, out _, out _));

        // имя с путём безопасно сводится к последнему сегменту (наружу папки не уходит)
        Assert.True(FileTransferProtocol.TryParseFileSend("FILE_SEND|7|10|" + sha + "|..\\..\\..\\evil", out _, out _, out _, out name));
        Assert.Equal("evil", name);
    }

    [Fact]
    public void TryParseFileResult_parses_outcomes()
    {
        Assert.True(FileTransferProtocol.TryParseFileResult("FILE_RESULT|tok|ok|принят", out var token, out var outcome, out var text));
        Assert.Equal("tok", token);
        Assert.Equal("ok", outcome);
        Assert.Equal("принят", text);

        Assert.True(FileTransferProtocol.TryParseFileResult("FILE_RESULT|tok|declined|нет места", out _, out outcome, out _));
        Assert.Equal("declined", outcome);

        Assert.True(FileTransferProtocol.TryParseFileResult("FILE_RESULT|tok|error|", out _, out outcome, out _));
        Assert.Equal("error", outcome);

        Assert.False(FileTransferProtocol.TryParseFileResult("FILE_RESULT|tok|maybe|text", out _, out _, out _));
        Assert.False(FileTransferProtocol.TryParseFileResult("FILE_RESULT||ok|text", out _, out _, out _));
        Assert.False(FileTransferProtocol.TryParseFileResult("FILE_SEND|1|2|" + new string('1', 64) + "|n", out _, out _, out _));
    }

    [Fact]
    public void Line_builders_match_spec()
    {
        var token = new string('b', 32);
        var sha = new string('c', 64);
        Assert.Equal($"FILE_OFFER|{token}|file|10|{sha}|x.txt", FileTransferProtocol.OfferLine(token, false, 10, sha, "x.txt"));
        Assert.Equal($"FILE_OFFER|{token}|update|10|{sha}|x.pkg", FileTransferProtocol.OfferLine(token, true, 10, sha, "x.pkg"));
        Assert.Equal($"FILE_UPLOAD|7|{token}", FileTransferProtocol.UploadLine("7", token));
        Assert.Equal($"FILE_RESULT|{token}|ok|сохранён", FileTransferProtocol.ResultLine(token, "ok", "сохранён"));
        Assert.Equal($"FILE_RESULT|7|declined|", FileTransferProtocol.ResultLine("7", "declined", string.Empty));
        Assert.Equal($"FILE_OK|10|{sha}", FileTransferProtocol.OkLine(10, sha));
        Assert.Equal("FILE_OK|0", FileTransferProtocol.OkOffsetLine(0));
        Assert.Equal("FILE_DONE|ok", FileTransferProtocol.DoneOk);
        Assert.Equal("FILE_ERROR|плохо", FileTransferProtocol.ErrorLine("плохо"));
    }

    [Fact]
    public void ComputeSha256_matches_known_vector()
    {
        // SHA-256 пустой строки
        var temp = Path.Combine(Path.GetTempPath(), "amity-sha-" + Guid.NewGuid().ToString("N") + ".bin");
        try
        {
            File.WriteAllBytes(temp, Array.Empty<byte>());
            Assert.Equal("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", FileTransferProtocol.ComputeSha256(temp));
        }
        finally
        {
            File.Delete(temp);
        }
    }
}
