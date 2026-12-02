using System.ComponentModel;
using System.Windows;
using System.Windows.Controls;

namespace AmityLink.Host;

/// <summary>
/// Частичный класс главного окна: закрытие в трей, показ из трея и настройка
/// автозапуска с Windows. Отдельный файл, чтобы не пересекаться с остальными
/// частями MainWindow.
/// </summary>
public partial class MainWindow
{
    /// <summary>Разрешает настоящее закрытие окна (выход из меню трея, завершение сеанса Windows).</summary>
    internal bool AllowRealClose { get; set; }

    protected override void OnInitialized(EventArgs e)
    {
        base.OnInitialized(e);
        UpdateAutoStartView();
    }

    protected override void OnClosing(CancelEventArgs e)
    {
        base.OnClosing(e);
        if (AllowRealClose) return;

        // Крестик сворачивает окно в область уведомлений; сервисы продолжают работать.
        e.Cancel = true;
        HideToTray();
    }

    /// <summary>Скрывает окно в область уведомлений, не останавливая сервисы.</summary>
    internal void HideToTray()
    {
        Hide();
        _core.Log.Add("СИСТЕМА", "окно свёрнуто в область уведомлений — сервисы продолжают работать");
    }

    /// <summary>Показывает и активирует окно из трея.</summary>
    internal void ShowFromTray()
    {
        Show();
        if (WindowState == WindowState.Minimized) WindowState = WindowState.Normal;
        Activate();
    }

    // ----- Автозапуск с Windows (opt-in, только текущий пользователь) -----

    private void AutoStartCheck_Click(object sender, RoutedEventArgs e)
    {
        var checkbox = (CheckBox)sender;
        var enable = checkbox.IsChecked == true;

        bool ok;
        string message;
        if (enable)
        {
            ok = AutostartManager.Enable(out message);
        }
        else
        {
            ok = AutostartManager.Disable(out message);
        }

        if (ok)
        {
            _core.Log.Add("СИСТЕМА", message);
            checkbox.IsChecked = enable;
        }
        else
        {
            _core.Log.Add("СИСТЕМА", message);
            checkbox.IsChecked = !enable; // вернуть прежнее состояние
            MessageBox.Show(this, message, "AmityLink", MessageBoxButton.OK, MessageBoxImage.Warning);
        }

        UpdateAutoStartView();
    }

    /// <summary>Показывает фактическое состояние автозапуска (реестр — источник истины).</summary>
    private void UpdateAutoStartView()
    {
        if (AutoStartCheck == null) return; // XAML ещё не загружен

        var enabled = AutostartManager.IsEnabled();
        AutoStartCheck.IsChecked = enabled;
        AutoStartStatusText.Text = enabled ? "включён (этот пользователь)" : "выключен";
        AutoStartStatusText.ToolTip = AutostartManager.TryGetRegisteredValue() ?? "значение в реестре не задано";
    }
}
