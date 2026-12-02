using System.Diagnostics;

namespace AmityLink.Host;

public sealed class MacroResult
{
    public MacroResult(bool ok, string text)
    {
        Ok = ok;
        Text = text;
    }

    public bool Ok { get; }

    public string Text { get; }
}

/// <summary>
/// Список макросов и их выполнение. Макросы выполняются строго по одному.
/// Хост запускает только заранее настроенные программы по идентификатору.
/// </summary>
public sealed class MacroRunner
{
    private readonly LogBuffer _log;
    private readonly SemaphoreSlim _gate = new(1, 1);
    private volatile IReadOnlyList<MacroDefinition> _macros = Array.Empty<MacroDefinition>();

    public MacroRunner(LogBuffer log)
    {
        _log = log;
    }

    public IReadOnlyList<MacroDefinition> Macros => _macros;

    public void SetMacros(IEnumerable<MacroDefinition> macros)
    {
        var list = new List<MacroDefinition>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var macro in macros)
        {
            var id = (macro.Id ?? string.Empty).Trim();
            if (id.Length == 0 || !seen.Add(id)) continue;
            list.Add(macro);
        }

        _macros = list;
    }

    public MacroDefinition? Find(string id)
    {
        foreach (var macro in _macros)
        {
            if (string.Equals(macro.Id, id, StringComparison.OrdinalIgnoreCase)) return macro;
        }

        return null;
    }

    public async Task<MacroResult> RunAsync(string id, CancellationToken cancellationToken)
    {
        await _gate.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            return await RunCoreAsync(id, cancellationToken).ConfigureAwait(false);
        }
        finally
        {
            _gate.Release();
        }
    }

    private async Task<MacroResult> RunCoreAsync(string id, CancellationToken cancellationToken)
    {
        var macro = Find(id);
        if (macro == null)
        {
            _log.Add("СИСТЕМА", $"макрос «{id}» не найден в settings.json");
            return new MacroResult(false, "макрос не найден");
        }

        var label = string.IsNullOrWhiteSpace(macro.Label) ? macro.Id : macro.Label;
        var kind = (macro.Kind ?? string.Empty).Trim();
        if (!kind.Equals("process", StringComparison.OrdinalIgnoreCase))
        {
            _log.Add("СИСТЕМА", $"макрос «{label}»: тип «{kind}» не поддерживается");
            return new MacroResult(false, "тип макроса не поддерживается");
        }

        if (string.IsNullOrWhiteSpace(macro.File))
        {
            _log.Add("СИСТЕМА", $"макрос «{label}»: не указан файл");
            return new MacroResult(false, "не указан файл программы");
        }

        var file = Environment.ExpandEnvironmentVariables(macro.File.Trim());
        var info = new ProcessStartInfo
        {
            FileName = file,
            Arguments = macro.Args ?? string.Empty,
            WorkingDirectory = AppContext.BaseDirectory,
            UseShellExecute = true,
        };

        Process? process;
        try
        {
            process = Process.Start(info);
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", $"макрос «{label}»: не удалось запустить — {ex.Message}");
            return new MacroResult(false, "не удалось запустить: " + ex.Message);
        }

        if (process == null)
        {
            _log.Add("СИСТЕМА", $"макрос «{label}»: программа не запустилась");
            return new MacroResult(false, "программа не запустилась");
        }

        _log.Add("СИСТЕМА", $"макрос «{label}» запущен: {file} {macro.Args}".TrimEnd());

        var exited = false;
        try
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            timeout.CancelAfter(TimeSpan.FromSeconds(3));
            await process.WaitForExitAsync(timeout.Token).ConfigureAwait(false);
            exited = true;
        }
        catch (OperationCanceledException)
        {
            // Небольшие программы успевают завершиться, долгие считаются запущенными.
        }
        catch (Exception ex)
        {
            _log.Add("СИСТЕМА", $"макрос «{label}»: ожидание завершения — {ex.Message}");
        }

        if (!exited)
        {
            try
            {
                exited = process.HasExited;
            }
            catch (Exception)
            {
                exited = false;
            }
        }

        if (exited)
        {
            int code;
            try
            {
                code = process.ExitCode;
            }
            catch (Exception)
            {
                code = 1;
            }

            process.Dispose();
            var text = code == 0 ? "выполнено" : $"код выхода {code}";
            _log.Add("СИСТЕМА", $"макрос «{label}»: {text}");
            return new MacroResult(code == 0, text);
        }

        process.Dispose();
        return new MacroResult(true, "запущено");
    }
}
