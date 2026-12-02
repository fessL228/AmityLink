using System.IO;

namespace AmityLink.Host;

/// <summary>Направление передачи с точки зрения хоста.</summary>
public enum FileTransferDirection
{
    /// <summary>ПК → планшет (FILE_OFFER / FILE_GET): хост отдаёт файл.</summary>
    Download,

    /// <summary>Планшет → ПК (FILE_SEND / FILE_PUT): хост принимает файл.</summary>
    Upload,
}

/// <summary>Состояние одной передачи для вкладки «Файлы».</summary>
public enum FileTransferState
{
    /// <summary>Предложение ПК → планшет создано, ждёт нажатия на планшете.</summary>
    Offered,

    /// <summary>Планшет предложил загрузку, ждёт подтверждения на ПК.</summary>
    Proposed,

    /// <summary>ПК разрешил загрузку, токен выдан.</summary>
    Approved,

    /// <summary>Отказ одной из сторон.</summary>
    Declined,

    /// <summary>Идёт передача по отдельному соединению.</summary>
    Transferring,

    /// <summary>Файл принят и проверен (хеш и длина совпали).</summary>
    Completed,

    /// <summary>Ошибка: файл не опубликован.</summary>
    Failed,

    /// <summary>Срок токена истёк до завершения передачи.</summary>
    Expired,

    /// <summary>Предложение ПК отозвано хостом.</summary>
    Revoked,
}

/// <summary>
/// Настройки передачи файлов. По умолчанию — из docs/file-transfer.md:
/// максимум 16 МиБ на файл, токен живёт ограниченное время и используется
/// только одним соединением.
/// </summary>
public sealed class FileTransferSettings
{
    /// <summary>Максимальный размер одного файла первой версии — 16 МиБ.</summary>
    public long MaxFileSize { get; set; } = 16L * 1024 * 1024;

    /// <summary>Срок жизни токена с момента выдачи (возобновление — только пока токен жив).</summary>
    public TimeSpan TokenLifetime { get; set; } = TimeSpan.FromMinutes(10);

    /// <summary>Пауза без данных, после которой соединение передачи закрывается.</summary>
    public TimeSpan IdleTimeout { get; set; } = TimeSpan.FromSeconds(30);

    /// <summary>Хранение неопубликованных .PART после истечения срока токена.</summary>
    public TimeSpan PartRetention { get; set; } = TimeSpan.FromMinutes(30);

    /// <summary>Период фоновой очистки истёкших токенов и .PART.</summary>
    public TimeSpan SweepInterval { get; set; } = TimeSpan.FromMinutes(1);

    /// <summary>Папка приёма файлов с планшета. Пусто — «Inbox» рядом с EXE; относительный путь — от EXE.</summary>
    public string ReceiveDirectory { get; set; } = string.Empty;

    /// <summary>Папка приёма: настройка или «Inbox» рядом с EXE.</summary>
    public string ResolveReceiveDirectory()
    {
        var configured = (ReceiveDirectory ?? string.Empty).Trim();
        return string.IsNullOrEmpty(configured)
            ? Path.Combine(AppContext.BaseDirectory, "Inbox")
            : Path.IsPathRooted(configured) ? configured : Path.Combine(AppContext.BaseDirectory, configured);
    }
}

/// <summary>Снимок состояния одной передачи для интерфейса (потокобезопасно, без ссылок на внутренности).</summary>
public sealed class FileTransferStatus
{
    public FileTransferStatus(
        string id,
        FileTransferDirection direction,
        string deviceIp,
        string fileName,
        long size,
        string sha256,
        FileTransferState state,
        string? text,
        bool isUpdate,
        DateTime timeUtc)
    {
        Id = id;
        Direction = direction;
        DeviceIp = deviceIp;
        FileName = fileName;
        Size = size;
        Sha256 = sha256;
        State = state;
        Text = text;
        IsUpdate = isUpdate;
        TimeUtc = timeUtc;
    }

    /// <summary>Токен передачи; до выдачи токена — id предложения планшета (загрузка).</summary>
    public string Id { get; }

    public FileTransferDirection Direction { get; }

    /// <summary>IPv4 планшета, к которому привязан токен.</summary>
    public string DeviceIp { get; }

    /// <summary>Имя файла только (без пути).</summary>
    public string FileName { get; }

    public long Size { get; }

    /// <summary>SHA-256 файла (64 hex, нижний регистр).</summary>
    public string Sha256 { get; }

    public FileTransferState State { get; }

    /// <summary>Пояснение: имя сохранённого файла, причина ошибки или отказа.</summary>
    public string? Text { get; }

    /// <summary>Предложение ПК — пакет обновления клиента (update), а не обычный файл.</summary>
    public bool IsUpdate { get; }

    public DateTime TimeUtc { get; }
}

/// <summary>Ход передачи по байтам для прогресс-бара вкладки «Файлы».</summary>
public sealed class FileTransferProgress
{
    public FileTransferProgress(string id, FileTransferDirection direction, string fileName, long bytesTransferred, long totalBytes)
    {
        Id = id;
        Direction = direction;
        FileName = fileName;
        BytesTransferred = bytesTransferred;
        TotalBytes = totalBytes;
    }

    public string Id { get; }

    public FileTransferDirection Direction { get; }

    public string FileName { get; }

    public long BytesTransferred { get; }

    public long TotalBytes { get; }
}

/// <summary>Сформированное предложение ПК → планшет (FILE_OFFER).</summary>
public sealed class FileOffer
{
    public required string Token { get; init; }

    public required bool IsUpdate { get; init; }

    public required long Size { get; init; }

    public required string Sha256 { get; init; }

    public required string FileName { get; init; }
}

/// <summary>Предложение загрузки от планшета (FILE_SEND), ожидающее решения ПК.</summary>
public sealed class FileUploadProposal
{
    public required string Id { get; init; }

    public required string DeviceIp { get; init; }

    public required long Size { get; init; }

    public required string Sha256 { get; init; }

    public required string FileName { get; init; }
}

/// <summary>Одобренная загрузка: токен для FILE_UPLOAD и снимок файла для приёма.</summary>
public sealed class FileUploadApproval
{
    public required string Id { get; init; }

    public required string Token { get; init; }

    public required string DeviceIp { get; init; }

    public required long Size { get; init; }

    public required string Sha256 { get; init; }

    public required string FileName { get; init; }
}
