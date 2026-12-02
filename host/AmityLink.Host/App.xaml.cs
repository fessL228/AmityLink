using System.Windows;

namespace AmityLink.Host;

public partial class App : Application
{
    private HostCore? _core;

    /// <summary>Запуск из автозагрузки Windows (аргумент --autostart): окно не показываем.</summary>
    internal bool StartMinimized { get; set; }

    /// <summary>Защита от второго экземпляра; освобождается в OnExit.</summary>
    internal SingleInstance? SingleInstanceGuard { get; set; }

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        var log = new LogBuffer();
        var settings = new SettingsStore();
        settings.Load();

        _core = new HostCore(settings, log);
        var window = new AmityLink.Host.MainWindow(_core);
        MainWindow = window;

        var trayActive = SetupTray(window);

        if (StartMinimized)
        {
            if (trayActive)
            {
                _core.Log.Add("СИСТЕМА", "запуск из автозагрузки Windows: окно свёрнуто в область уведомлений");
            }
            else
            {
                // Иконки нет — невидимое окно без возможности выйти недопустимо.
                _core.Log.Add("СИСТЕМА", "иконка недоступна — при автозапуске окно всё равно показано");
                window.Show();
            }
        }
        else
        {
            window.Show();
        }

        if (settings.Current.AutoStart)
        {
            _ = _core.StartAsync();
        }
    }

    protected override void OnExit(ExitEventArgs e)
    {
        try
        {
            _core?.StopAsync().GetAwaiter().GetResult();
        }
        catch (Exception)
        {
            // приложение завершается, ошибку остановки показывать некому
        }

        TeardownTray();
        base.OnExit(e);
    }
}
