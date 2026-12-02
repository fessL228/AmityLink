using System.Windows;

namespace AmityLink.Host;

/// <summary>
/// Частичный класс App: жизнь иконки в трее, показ окна из трея, повторный запуск
/// и завершение сеанса Windows. Отдельный файл, чтобы правки App.xaml.cs были
/// минимальными.
/// </summary>
public partial class App
{
    private TrayIcon? _tray;

    /// <summary>
    /// Настраивает иконку в области уведомлений. Возвращает True, если иконка
    /// активна. Если показать иконку не удалось, приложение не должно оставаться
    /// невидимым без иконки: крестик окна тогда закрывает приложение по-настоящему
    /// (AllowRealClose), а автозапуск всё равно показывает окно.
    /// </summary>
    private bool SetupTray(MainWindow window)
    {
        var tray = new TrayIcon();
        tray.OpenRequested += () => ShowMainWindow(window);
        tray.ExitRequested += () =>
        {
            window.AllowRealClose = true;
            Shutdown();
        };
        tray.SetServerState(_core!.IsRunning);

        SessionEnding += OnSessionEnding;

        if (tray.Show())
        {
            _tray = tray;
            _core.StateChanged += running =>
                Dispatcher.BeginInvoke(() => _tray?.SetServerState(running));
            _core.Log.Add("СИСТЕМА",
                "иконка в области уведомлений: правый клик — меню, «Выход» закрывает приложение");
            return true;
        }

        tray.Dispose();
        window.AllowRealClose = true;
        _core.Log.Add("СИСТЕМА",
            "не удалось показать иконку в области уведомлений — крестик окна закрывает приложение");
        return false;
    }

    private void TeardownTray()
    {
        SessionEnding -= OnSessionEnding;

        _tray?.Dispose();
        _tray = null;

        SingleInstanceGuard?.Dispose();
        SingleInstanceGuard = null;
    }

    private static void ShowMainWindow(MainWindow window)
    {
        window.ShowFromTray();
    }

    /// <summary>Завершение сеанса Windows: не отменяем, разрешаем настоящее закрытие окна.</summary>
    private void OnSessionEnding(object? sender, SessionEndingCancelEventArgs e)
    {
        e.Cancel = false;
        _core?.Log.Add("СИСТЕМА", "Windows завершает сеанс: останавливаю сервисы и закрываю окно");
        if (MainWindow is MainWindow window) window.AllowRealClose = true;
    }
}
