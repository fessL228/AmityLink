using System.IO;
using System.IO.Compression;
using System.Text;

namespace AmityLink.Host;

/// <summary>
/// Папка для сохранения заметок с планшета и запись PNG. Имя файла всегда
/// формирует хост (уникальное), пути с планшета не принимаются.
/// </summary>
public sealed class NotesStore
{
    private readonly SettingsStore _settings;

    public NotesStore(SettingsStore settings)
    {
        _settings = settings;
    }

    /// <summary>Папка заметок: настройка или «Notes» рядом с EXE; относительный путь — от EXE.</summary>
    public string Directory
    {
        get
        {
            var configured = (_settings.Current.Notes.Directory ?? string.Empty).Trim();
            var baseDirectory = AppContext.BaseDirectory;
            return string.IsNullOrEmpty(configured)
                ? Path.Combine(baseDirectory, "Notes")
                : Path.IsPathRooted(configured) ? configured : Path.Combine(baseDirectory, configured);
        }
    }

    /// <summary>Сохраняет 8000 байт 1-битного изображения 320x200 (1 — чёрный, MSB первый) в PNG.</summary>
    public string Save(byte[] bits, int noteId)
    {
        var directory = Directory;
        System.IO.Directory.CreateDirectory(directory);

        var stamp = DateTime.Now.ToString("yyyyMMdd-HHmmss");
        var baseName = $"note-{stamp}-{noteId}";
        var fileName = baseName + ".png";
        var path = Path.Combine(directory, fileName);
        var counter = 1;
        while (File.Exists(path))
        {
            fileName = $"{baseName}-{counter}.png";
            path = Path.Combine(directory, fileName);
            counter++;
        }

        PngWriter.WriteGrayscale1Bit(path, bits, 320, 200);
        return fileName;
    }
}

/// <summary>Минимальный PNG-кодировщик: 1-битная градация серого без внешних библиотек.</summary>
public static class PngWriter
{
    private static readonly byte[] Signature = { 137, 80, 78, 71, 13, 10, 26, 10 };
    private static readonly uint[] CrcTable = BuildCrcTable();

    /// <summary>
    /// Пишет PNG 320x200 с глубиной 1 бит. Входные байты — 1 бит на пиксель MSB первый,
    /// 1 означает чёрный; в PNG чёрный — нулевая выборка, поэтому биты инвертируются.
    /// </summary>
    public static void WriteGrayscale1Bit(string path, byte[] bits, int width, int height)
    {
        if (bits.Length != width * height / 8)
        {
            throw new ArgumentException("размер битовой карты не совпадает с 320x200", nameof(bits));
        }

        var rowBytes = (width + 7) / 8;
        // каждая строка PNG: байт фильтра 0 + rowBytes байт выборок
        var raw = new byte[height * (rowBytes + 1)];
        for (var y = 0; y < height; y++)
        {
            raw[y * (rowBytes + 1)] = 0;
            for (var x = 0; x < rowBytes; x++)
            {
                raw[y * (rowBytes + 1) + 1 + x] = (byte)~bits[y * rowBytes + x];
            }
        }

        byte[] idat;
        using (var compressed = new MemoryStream())
        {
            using (var zlib = new ZLibStream(compressed, CompressionLevel.Optimal, true))
            {
                zlib.Write(raw, 0, raw.Length);
            }

            idat = compressed.ToArray();
        }

        using var file = File.Create(path);
        file.Write(Signature, 0, Signature.Length);

        var ihdr = new byte[13];
        WriteUInt32(ihdr, 0, (uint)width);
        WriteUInt32(ihdr, 4, (uint)height);
        ihdr[8] = 1;   // bit depth
        ihdr[9] = 0;   // color type: grayscale
        ihdr[10] = 0;  // compression: deflate
        ihdr[11] = 0;  // filter: none
        ihdr[12] = 0;  // interlace: none
        WriteChunk(file, "IHDR", ihdr);
        WriteChunk(file, "IDAT", idat);
        WriteChunk(file, "IEND", Array.Empty<byte>());
    }

    private static void WriteChunk(Stream stream, string type, byte[] data)
    {
        var typeBytes = Encoding.ASCII.GetBytes(type);
        var length = new byte[4];
        WriteUInt32(length, 0, (uint)data.Length);
        stream.Write(length, 0, 4);
        stream.Write(typeBytes, 0, 4);
        stream.Write(data, 0, data.Length);

        var crc = uint.MaxValue;
        crc = UpdateCrc(crc, typeBytes);
        crc = UpdateCrc(crc, data);
        crc ^= uint.MaxValue;

        var crcBytes = new byte[4];
        WriteUInt32(crcBytes, 0, crc);
        stream.Write(crcBytes, 0, 4);
    }

    private static uint UpdateCrc(uint crc, byte[] data)
    {
        for (var i = 0; i < data.Length; i++)
        {
            crc = CrcTable[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
        }

        return crc;
    }

    private static uint[] BuildCrcTable()
    {
        var table = new uint[256];
        for (var n = 0; n < 256; n++)
        {
            var c = (uint)n;
            for (var k = 0; k < 8; k++)
            {
                c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }

            table[n] = c;
        }

        return table;
    }

    private static void WriteUInt32(byte[] buffer, int offset, uint value)
    {
        buffer[offset] = (byte)(value >> 24);
        buffer[offset + 1] = (byte)(value >> 16);
        buffer[offset + 2] = (byte)(value >> 8);
        buffer[offset + 3] = (byte)value;
    }
}
