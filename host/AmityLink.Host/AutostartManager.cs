using System.Reflection;
using Microsoft.Win32;

namespace AmityLink.Host;

/// <summary>
/// Автозапуск хоста с Windows: только текущий пользователь, раздел
/// HKCU\Software\Microsoft\Windows\CurrentVersion\Run (без прав администратора).
/// Источник истины — реестр; settings.json в этом не участвует.
/// </summary>
public static class AutostartManager
{
    public const string RunKeyPath = @"Software\Microsoft\Windows\CurrentVersion\Run";
    public const string ValueName = "AmityLinkHost";

    /// <summary>Маркер в строке автозапуска: при таком запуске окно не показывается.</summary>
    public const string AutostartArg = "--autostart";

    /// <summary>Режим без записи в реестр: Enable/Disable только отчитываются (для тестов).</summary>
    public static bool DryRun { get; set; }

    /// <summary>Путь к исполняемому файлу (без кавычек).</summary>
    public static string ProcessPath { get; } = ResolveProcessPath();

    /// <summary>Значение в Run: путь в кавычках плюс маркер --autostart.</summary>
    public static string CommandLine => "\"" + ProcessPath + "\" " + AutostartArg;

    /// <summary>Включён ли автозапуск (значение в реестре совпадает с текущей командной строкой).</summary>
    public static bool IsEnabled()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(RunKeyPath, writable: false);
            var value = key?.GetValue(ValueName) as string;
            return !string.IsNullOrWhiteSpace(value) &&
                   string.Equals(value.Trim(), CommandLine, StringComparison.OrdinalIgnoreCase);
        }
        catch (Exception)
        {
            return false;
        }
    }

    /// <summary>Текущее значение в реестре (для отображения состояния), null — записи нет.</summary>
    public static string? TryGetRegisteredValue()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(RunKeyPath, writable: false);
            return key?.GetValue(ValueName) as string;
        }
        catch (Exception)
        {
            return null;
        }
    }

    public static bool Enable(out string message)
    {
        if (DryRun)
        {
            message = "сухой прогон: запись в реестр пропущена, команда — " + CommandLine;
            return true;
        }

        try
        {
            using var key = Registry.CurrentUser.CreateSubKey(RunKeyPath, writable: true);
            key?.SetValue(ValueName, CommandLine, RegistryValueKind.String);
            message = "автозапуск включён (этот пользователь): " + CommandLine;
            return true;
        }
        catch (Exception ex)
        {
            message = "не удалось включить автозапуск: " + ex.Message;
            return false;
        }
    }

    public static bool Disable(out string message)
    {
        if (DryRun)
        {
            message = "сухой прогон: удаление из реестра пропущено";
            return true;
        }

        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(RunKeyPath, writable: true);
            if (key != null && key.GetValue(ValueName) != null)
            {
                key.DeleteValue(ValueName, throwOnMissingValue: false);
            }

            message = "автозапуск выключен (этот пользователь)";
            return true;
        }
        catch (Exception ex)
        {
            message = "не удалось выключить автозапуск: " + ex.Message;
            return false;
        }
    }

    private static string ResolveProcessPath()
    {
        try
        {
            var path = Environment.ProcessPath;
            if (!string.IsNullOrWhiteSpace(path)) return path;
        }
        catch (Exception)
        {
            // ниже — запасной вариант
        }

        try
        {
            return Assembly.GetEntryAssembly()?.Location ?? "AmityLink.Host.exe";
        }
        catch (Exception)
        {
            return "AmityLink.Host.exe";
        }
    }
}
