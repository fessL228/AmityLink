using System.Runtime.InteropServices;
using System.Text;
using System.Windows;

namespace AmityLink.Host;

/// <summary>
/// Точка входа. Обычный запуск открывает окно WPF, аргумент --headless
/// запускает те же сервисы без окна (для автотестов, выход по Ctrl+C).
/// </summary>
public static class Program
{
    private const uint AttachParentProcess = 0xFFFFFFFF;

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool AttachConsole(uint processId);

    [STAThread]
    public static int Main(string[] args)
    {
        // Кодировка CP1251 нужна до первого сетевого обмена.
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
        Encoding.GetEncoding(1251);

        var headless = args.Any(a => string.Equals(a, "--headless", StringComparison.OrdinalIgnoreCase));

        if (headless) return RunHeadless();

        // Один экземпляр на пользователя: повторный запуск показывает окно первого.
        var acquisition = SingleInstance.TryAcquire(out var guard);
        if (acquisition == SingleInstance.Acquisition.AlreadyRunning)
        {
            SingleInstance.SignalShowWindow();
            return 0;
        }

        var app = new App
        {
            SingleInstanceGuard = guard,
            StartMinimized = args.Any(a => string.Equals(a, AutostartManager.AutostartArg, StringComparison.OrdinalIgnoreCase)),
        };
        app.InitializeComponent();
        return app.Run();
    }

    private static int RunHeadless()
    {
        PrepareConsole();

        var log = new LogBuffer();
        var settings = new SettingsStore();
        settings.Load();

        var core = new HostCore(settings, log);
        log.EntryAdded += entry => WriteLine(entry.ToString());

        using var cancellation = new CancellationTokenSource();
        Console.CancelKeyPress += (_, eventArgs) =>
        {
            eventArgs.Cancel = true;
            cancellation.Cancel();
        };

        var exitCode = 0;
        try
        {
            core.StartAsync().GetAwaiter().GetResult();
            WriteLine("AmityLink: режим --headless, сервер запущен. Выход — Ctrl+C.");
            cancellation.Token.WaitHandle.WaitOne();
        }
        catch (Exception ex)
        {
            WriteLine("AmityLink: ошибка запуска — " + ex);
            exitCode = 1;
        }
        finally
        {
            try
            {
                core.StopAsync().GetAwaiter().GetResult();
            }
            catch (Exception ex)
            {
                WriteLine("AmityLink: ошибка остановки — " + ex.Message);
            }
        }

        return exitCode;
    }

    /// <summary>
    /// WinExe не имеет консоли: при headless подключаемся к консоли родителя,
    /// чтобы работали вывод и Ctrl+C. Если консоли нет — просто пропускаем.
    /// </summary>
    private static void PrepareConsole()
    {
        try
        {
            AttachConsole(AttachParentProcess);
        }
        catch (Exception)
        {
            // консоли нет — работаем без неё
        }

        try
        {
            if (Console.IsOutputRedirected)
            {
                Console.OutputEncoding = new UTF8Encoding(false);
            }
        }
        catch (Exception)
        {
            // кодировку вывода изменить нельзя — не критично
        }
    }

    private static void WriteLine(string text)
    {
        try
        {
            Console.WriteLine(text);
        }
        catch (Exception)
        {
            // нет консоли или поток закрыт
        }
    }
}
