using System.Collections.ObjectModel;
using System.Globalization;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Threading;

namespace AmityLink.Host;

/// <summary>Главное окно: состояние сервера, время и будильник, календарь, макросы, журнал.</summary>
public partial class MainWindow : Window
{
    private static readonly Brush RunningBrush = new SolidColorBrush(Color.FromRgb(0x2F, 0xA6, 0x5B));
    private static readonly Brush StoppedBrush = new SolidColorBrush(Color.FromRgb(0xB0, 0xB8, 0xC4));

    private readonly HostCore _core;
    private readonly ObservableCollection<LogEntry> _logView = new();
    private readonly ObservableCollection<CalendarEventDefinition> _calendarView = new();
    private readonly ObservableCollection<FileTransferRow> _fileView = new();
    private readonly DispatcherTimer _clockTimer;
    private string _addressText = "0.0.0.0";

    public MainWindow(HostCore core)
    {
        _core = core;
        InitializeComponent();

        LogList.ItemsSource = _logView;
        CalendarEventsList.ItemsSource = _calendarView;
        FilesList.ItemsSource = _fileView;

        _core.Log.EntryAdded += OnLogEntryAdded;
        _core.Log.Cleared += OnLogCleared;
        _core.ClientsChanged += OnClientCountChanged;
        _core.StateChanged += OnServerStateChanged;
        _core.SettingsReloaded += OnSettingsReloaded;
        _core.Alarm.Changed += OnAlarmStateChanged;
        _core.Calendar.RemoteChanged += OnCalendarRemoteChanged;
        _core.Files.StatusChanged += OnFileStatusChanged;
        _core.Files.ProgressChanged += OnFileProgressChanged;

        _clockTimer = new DispatcherTimer(TimeSpan.FromSeconds(1), DispatcherPriority.Normal,
            (_, _) => UpdateClock(), Dispatcher);
        _clockTimer.Start();

        foreach (var entry in _core.Log.Snapshot()) _logView.Add(entry);

        IcsUrlBox.Text = _core.Settings.Current.Calendar.IcsUrl;
        EventYearBox.Text = DateTime.Today.Year.ToString(CultureInfo.InvariantCulture);
        EventMonthBox.Text = DateTime.Today.Month.ToString(CultureInfo.InvariantCulture);
        EventDayBox.Text = DateTime.Today.Day.ToString(CultureInfo.InvariantCulture);

        WeatherEnabledCheck.IsChecked = _core.Settings.Current.Weather.Enabled;
        WeatherLatBox.Text = _core.Settings.Current.Weather.Latitude == 0
            ? string.Empty
            : _core.Settings.Current.Weather.Latitude.ToString(CultureInfo.InvariantCulture);
        WeatherLonBox.Text = _core.Settings.Current.Weather.Longitude == 0
            ? string.Empty
            : _core.Settings.Current.Weather.Longitude.ToString(CultureInfo.InvariantCulture);
        WeatherLocationBox.Text = _core.Settings.Current.Weather.Location;
        RssFeedsBox.Text = string.Join(Environment.NewLine, _core.Settings.Current.Rss.Feeds);
        NotesDirectoryBox.Text = _core.Settings.Current.Notes.Directory;
        FilesDirectoryBox.Text = _core.Settings.Current.Files.Directory;

        _core.Weather.Changed += OnWeatherChanged;
        _core.Rss.Changed += OnRssChanged;
        _core.Playback.Changed += OnPlaybackChanged;

        RefreshCalendarView();
        MacrosTab.Attach(_core);
        UpdateAlarmView();
        UpdateIcsStatus();
        UpdateExtensionsView();
        UpdateFilesView();
        UpdateClock();
        UpdateServerState();
        UpdateClientCount(_core.Tcp.ClientCount);
        UpdateLogCount();
        UpdateAddresses();
        UpdatePorts();
    }

    // ----- Состояние -----

    private void UpdateAddresses()
    {
        var addresses = new List<string>();
        try
        {
            foreach (var nic in NetworkInterface.GetAllNetworkInterfaces())
            {
                if (nic.OperationalStatus != OperationalStatus.Up) continue;
                if (nic.NetworkInterfaceType == NetworkInterfaceType.Loopback) continue;
                foreach (var unicast in nic.GetIPProperties().UnicastAddresses)
                {
                    if (unicast.Address.AddressFamily != AddressFamily.InterNetwork) continue;
                    if (!addresses.Contains(unicast.Address.ToString())) addresses.Add(unicast.Address.ToString());
                }
            }
        }
        catch (Exception)
        {
            // перечисление интерфейсов может быть недоступно
        }

        _addressText = addresses.Count == 0
            ? "0.0.0.0"
            : "0.0.0.0 (в сети: " + string.Join(", ", addresses) + ")";
        UpdateNetworkSummary();
    }

    private void UpdatePorts()
    {
        UpdateNetworkSummary();
    }

    private void UpdateNetworkSummary()
    {
        NetworkSummaryText.Text = string.Format(CultureInfo.InvariantCulture,
            "Адрес: {0}   ·   Порты: UDP {1}, TCP {2}",
            _addressText, _core.Discovery.Port, _core.Tcp.Port);
        NetworkSummaryText.ToolTip = NetworkSummaryText.Text;
    }

    private void StartStopButton_Click(object sender, RoutedEventArgs e)
    {
        StartStopButton.IsEnabled = false;
        _ = ToggleServerAsync();
    }

    private async Task ToggleServerAsync()
    {
        try
        {
            if (_core.IsRunning)
            {
                await _core.StopAsync();
            }
            else
            {
                await _core.StartAsync();
            }
        }
        catch (Exception ex)
        {
            _core.Log.Add("СИСТЕМА", "ошибка управления сервером: " + ex.Message);
        }
        finally
        {
            StartStopButton.IsEnabled = true;
            UpdateServerState();
            UpdateClientCount(_core.Tcp.ClientCount);
        }
    }

    private void UpdateServerState()
    {
        var running = _core.IsRunning;
        StartStopButton.Content = running ? "Остановить сервер" : "Запустить сервер";
        ServerStateText.Text = running ? "Сервер работает" : "Сервер остановлен";
        StateDot.Fill = running ? RunningBrush : StoppedBrush;
    }

    private void UpdateClientCount(int count)
    {
        ClientCountText.Text = count.ToString(CultureInfo.InvariantCulture);
    }

    // ----- Время -----

    private void UpdateClock()
    {
        var now = DateTime.Now;
        ClockText.Text = now.ToString("HH:mm:ss", CultureInfo.InvariantCulture);
        DateText.Text = now.ToString("dddd, d MMMM yyyy", CultureInfo.GetCultureInfo("ru-RU"));

        var offset = Protocol.UtcOffsetMinutes();
        var sign = offset < 0 ? "−" : "+";
        var absolute = Math.Abs(offset);
        TimeZoneText.Text = string.Format(CultureInfo.InvariantCulture,
            "Часовой пояс Windows: {0} (UTC{1}{2:00}:{3:00}) · epochSeconds: {4}",
            TimeZoneInfo.Local.DisplayName, sign, absolute / 60, absolute % 60, Protocol.EpochSeconds());

        ProtocolPreviewText.Text =
            Protocol.Time(Protocol.EpochSeconds(), offset, _core.Alarm.Hhmm, _core.Alarm.Enabled) + "\n" +
            Protocol.Alarm(Protocol.EpochSeconds(), offset, _core.Alarm.Hhmm, _core.Alarm.StartDate);
    }

    private void ApplyAlarm_Click(object sender, RoutedEventArgs e)
    {
        if (!Protocol.TryParseAlarmText(AlarmTimeBox.Text, out var time))
        {
            MessageBox.Show(this, "Укажите время будильника в формате ЧЧ:ММ, например 07:30.",
                "AmityLink", MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }

        _core.SetAlarm(time, AlarmEnabledCheck.IsChecked == true);
        UpdateAlarmView();
        UpdateClock();
    }

    private void UpdateAlarmView()
    {
        AlarmTimeBox.Text = _core.Alarm.DisplayTime;
        AlarmEnabledCheck.IsChecked = _core.Alarm.Enabled;
        AlarmStartText.Text = _core.Alarm.Enabled
            ? $"Будильник включён на {_core.Alarm.DisplayTime}, действует с {_core.Alarm.StartDate:dd.MM.yyyy}."
            : "Будильник выключен: поле времени в TIME/ALARM пустое.";
    }

    // ----- Календарь -----

    private void RefreshCalendarView()
    {
        _calendarView.Clear();
        foreach (var item in _core.Settings.Current.Calendar.Events)
        {
            _calendarView.Add(item);
        }
    }

    private void AddEvent_Click(object sender, RoutedEventArgs e)
    {
        if (!int.TryParse(EventYearBox.Text, out var year) ||
            !int.TryParse(EventMonthBox.Text, out var month) ||
            !int.TryParse(EventDayBox.Text, out var day))
        {
            MessageBox.Show(this, "Укажите год, месяц и день числами.", "AmityLink",
                MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }

        if (!_core.AddCalendarEvent(year, month, day, EventTextBox.Text))
        {
            MessageBox.Show(this, "Проверьте дату и текст события (текст не может быть пустым).", "AmityLink",
                MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }

        EventTextBox.Clear();
        RefreshCalendarView();
    }

    private void RemoveEvent_Click(object sender, RoutedEventArgs e)
    {
        if (CalendarEventsList.SelectedItem is not CalendarEventDefinition selected) return;
        if (!_core.RemoveCalendarEvent(selected)) return;

        RefreshCalendarView();
    }

    private void SaveIcs_Click(object sender, RoutedEventArgs e)
    {
        if (!_core.SetIcsUrl(IcsUrlBox.Text)) return;
        UpdateIcsStatus();
    }

    private async void RefreshIcs_Click(object sender, RoutedEventArgs e)
    {
        var button = sender as Button;
        if (button != null) button.IsEnabled = false;
        try
        {
            await _core.Calendar.RefreshRemoteAsync(CancellationToken.None);
        }
        catch (Exception ex)
        {
            _core.Log.Add("СИСТЕМА", "календарь .ics: " + ex.Message);
        }
        finally
        {
            if (button != null) button.IsEnabled = true;
            UpdateIcsStatus();
        }
    }

    private void UpdateIcsStatus()
    {
        var url = _core.Calendar.IcsUrl;
        var status = _core.Calendar.RemoteStatus;
        var sync = _core.Calendar.LastSync;
        IcsStatusText.Text = url.Length == 0
            ? "Внешний календарь не настроен. Используются только свои события."
            : $"Адрес: {url} · {status}" + (sync.HasValue ? $" · синхронизация {sync.Value:dd.MM HH:mm}" : string.Empty);
    }

    // ----- Расширения -----

    private void SaveWeather_Click(object sender, RoutedEventArgs e)
    {
        var lat = double.TryParse(WeatherLatBox.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out var latValue)
            ? latValue : double.NaN;
        var lon = double.TryParse(WeatherLonBox.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out var lonValue)
            ? lonValue : double.NaN;
        _core.SaveWeatherSettings(WeatherEnabledCheck.IsChecked == true, lat, lon, WeatherLocationBox.Text);
        UpdateExtensionsView();
    }

    private async void RefreshWeather_Click(object sender, RoutedEventArgs e)
    {
        var button = sender as Button;
        if (button != null) button.IsEnabled = false;
        try
        {
            await _core.RefreshWeatherAsync(CancellationToken.None);
        }
        catch (Exception ex)
        {
            _core.Log.Add("СИСТЕМА", "погода: " + ex.Message);
        }
        finally
        {
            if (button != null) button.IsEnabled = true;
            UpdateExtensionsView();
        }
    }

    private void SaveRss_Click(object sender, RoutedEventArgs e)
    {
        var feeds = RssFeedsBox.Text
            .Split(new[] { '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries)
            .ToList();
        _core.SaveRssSettings(feeds);
        UpdateExtensionsView();
    }

    private async void RefreshRss_Click(object sender, RoutedEventArgs e)
    {
        var button = sender as Button;
        if (button != null) button.IsEnabled = false;
        try
        {
            await _core.RefreshRssAsync(CancellationToken.None);
        }
        catch (Exception ex)
        {
            _core.Log.Add("СИСТЕМА", "новости RSS: " + ex.Message);
        }
        finally
        {
            if (button != null) button.IsEnabled = true;
            UpdateExtensionsView();
        }
    }

    private void SaveNotes_Click(object sender, RoutedEventArgs e)
    {
        _core.SaveNotesDirectory(NotesDirectoryBox.Text);
        UpdateExtensionsView();
    }

    private void OpenNotesFolder_Click(object sender, RoutedEventArgs e)
    {
        var directory = _core.Notes.Directory;
        try
        {
            System.IO.Directory.CreateDirectory(directory);
            System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo
            {
                FileName = directory,
                UseShellExecute = true,
            });
        }
        catch (Exception ex)
        {
            _core.Log.Add("СИСТЕМА", "открытие папки заметок: " + ex.Message);
        }
    }

    private void UpdateExtensionsView()
    {
        WeatherStatusText.Text = _core.Weather.StatusText;
        RssStatusText.Text = _core.Rss.StatusText;
        PlaybackStatusText.Text = _core.Playback.StatusText;
        NotesStatusText.Text = "Папка: " + _core.Notes.Directory;
    }

    private void OnWeatherChanged()
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(OnWeatherChanged));
            return;
        }

        WeatherStatusText.Text = _core.Weather.StatusText;
    }

    private void OnRssChanged()
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(OnRssChanged));
            return;
        }

        RssStatusText.Text = _core.Rss.StatusText;
    }

    private void OnPlaybackChanged()
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(OnPlaybackChanged));
            return;
        }

        PlaybackStatusText.Text = _core.Playback.StatusText;
    }

    // ----- Файлы -----

    private void UpdateFilesView()
    {
        // Список планшетов с поддержкой файлов; сохраняем выбор, если он ещё актуален.
        // Обновляется по ClientsChanged: и при подключении, и после HELLO, когда версия
        // клиента уже известна (иначе список остаётся пустым при известном устройстве).
        var devices = _core.FileCapableDeviceIps();
        var selected = FilesDeviceBox.SelectedItem as string;
        FilesDeviceBox.ItemsSource = devices;
        if (selected != null && devices.Contains(selected))
        {
            FilesDeviceBox.SelectedItem = selected;
        }
        else if (devices.Length > 0)
        {
            FilesDeviceBox.SelectedIndex = 0;
        }

        FilesStatusText.Text =
            $"Планшетов с передачей файлов: {devices.Length} · папка приёма: {_core.Files.Settings.ResolveReceiveDirectory()} · передач: {_fileView.Count}";
    }

    private void RefreshFileRows()
    {
        _fileView.Clear();
        foreach (var status in _core.Files.SnapshotStatuses())
        {
            _fileView.Add(FileTransferRow.From(status));
        }
    }

    private async void SendFile_Click(object sender, RoutedEventArgs e)
    {
        var deviceIp = FilesDeviceBox.SelectedItem as string;
        if (string.IsNullOrEmpty(deviceIp))
        {
            FilesStatusText.Text = "Выберите планшет в списке.";
            return;
        }

        var dialog = new Microsoft.Win32.OpenFileDialog
        {
            Title = "Файл для планшета",
            CheckFileExists = true,
        };
        if (dialog.ShowDialog(this) != true) return;

        FilesStatusText.Text = "Подготовка файла (хеш)…";
        var path = dialog.FileName;
        var isUpdate = SendAsUpdateCheck.IsChecked == true;
        try
        {
            var offer = await Task.Run(() => _core.OfferFileToDevice(deviceIp, path, isUpdate), CancellationToken.None);
            FilesStatusText.Text = offer == null
                ? "Предложение не создано (файл недоступен, больше 16 МиБ или неверный адрес). См. журнал."
                : $"Предложено: «{offer.FileName}» ({offer.Size} байт) для {deviceIp}. Ждёт нажатия на планшете.";
        }
        catch (Exception ex)
        {
            FilesStatusText.Text = "Ошибка предложения: " + ex.Message;
            _core.Log.Add("СИСТЕМА", "файл: " + ex.Message);
        }
    }

    private void ApproveFile_Click(object sender, RoutedEventArgs e)
    {
        if (FilesList.SelectedItem is not FileTransferRow row || !row.CanApprove) return;
        var approval = _core.ApproveUpload(row.DeviceIp, row.Id);
        FilesStatusText.Text = approval == null
            ? $"Загрузка {row.Id} уже неактуальна."
            : $"Загрузка «{approval.FileName}» одобрена: планшету отправлен FILE_UPLOAD.";
        RefreshFileRows();
    }

    private void DeclineFile_Click(object sender, RoutedEventArgs e)
    {
        if (FilesList.SelectedItem is not FileTransferRow row || !row.CanApprove) return;
        var line = _core.DeclineUpload(row.DeviceIp, row.Id, null);
        FilesStatusText.Text = $"Загрузка {row.Id} отклонена.";
        RefreshFileRows();
    }

    private void RevokeFile_Click(object sender, RoutedEventArgs e)
    {
        if (FilesList.SelectedItem is not FileTransferRow row || !row.CanRevoke) return;
        if (_core.RevokeOffer(row.Id))
        {
            FilesStatusText.Text = $"Предложение «{row.FileName}» отозвано.";
        }

        RefreshFileRows();
    }

    private void SaveFilesDirectory_Click(object sender, RoutedEventArgs e)
    {
        _core.SaveFilesDirectory(FilesDirectoryBox.Text);
        UpdateFilesView();
    }

    private void OpenFilesFolder_Click(object sender, RoutedEventArgs e)
    {
        var directory = _core.Files.Settings.ResolveReceiveDirectory();
        try
        {
            System.IO.Directory.CreateDirectory(directory);
            System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo
            {
                FileName = directory,
                UseShellExecute = true,
            });
        }
        catch (Exception ex)
        {
            _core.Log.Add("СИСТЕМА", "открытие папки приёма: " + ex.Message);
        }
    }

    private void OnFileStatusChanged(FileTransferStatus status)
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(() => OnFileStatusChanged(status)));
            return;
        }

        RefreshFileRows();
        UpdateFilesView();
    }

    private void OnFileProgressChanged(FileTransferProgress progress)
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(() => OnFileProgressChanged(progress)));
            return;
        }

        var percent = progress.TotalBytes <= 0 ? 0 : (int)(progress.BytesTransferred * 100 / progress.TotalBytes);
        FilesProgressText.Text = $"{progress.FileName}: {progress.BytesTransferred} из {progress.TotalBytes} байт ({percent}%)";
    }

    /// <summary>Строка очереди файлов для окна хоста (готовые подписи без ссылок на сервис).</summary>
    private sealed class FileTransferRow
    {
        public required string Id { get; init; }

        public required FileTransferDirection Direction { get; init; }

        public required string DeviceIp { get; init; }

        public required string FileName { get; init; }

        public required long Size { get; init; }

        public required FileTransferState State { get; init; }

        public string? Text { get; init; }

        public string DirectionText => Direction == FileTransferDirection.Download ? "ПК → планшет" : "планшет → ПК";

        public string StateText => State switch
        {
            FileTransferState.Offered => "предложено ПК",
            FileTransferState.Proposed => "ждёт решения",
            FileTransferState.Approved => "одобрено",
            FileTransferState.Declined => "отклонено",
            FileTransferState.Transferring => "передача",
            FileTransferState.Completed => "готово",
            FileTransferState.Failed => "ошибка",
            FileTransferState.Expired => "срок истёк",
            FileTransferState.Revoked => "отозвано",
            _ => State.ToString(),
        };

        public string SizeText => Size.ToString(CultureInfo.InvariantCulture);

        /// <summary>Загрузка с планшета, ждущая решения пользователя ПК.</summary>
        public bool CanApprove => Direction == FileTransferDirection.Upload && State == FileTransferState.Proposed;

        /// <summary>Предложение ПК, ещё не принятое планшетом.</summary>
        public bool CanRevoke => Direction == FileTransferDirection.Download && State == FileTransferState.Offered;

        public static FileTransferRow From(FileTransferStatus status) => new()
        {
            Id = status.Id,
            Direction = status.Direction,
            DeviceIp = status.DeviceIp,
            FileName = status.FileName,
            Size = status.Size,
            State = status.State,
            Text = status.Text,
        };
    }

    // ----- Журнал -----

    private void OnLogEntryAdded(LogEntry entry)
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(() => OnLogEntryAdded(entry)));
            return;
        }

        _logView.Add(entry);
        while (_logView.Count > _core.Log.MaxEntries)
        {
            _logView.RemoveAt(0);
        }

        if (AutoScrollCheck.IsChecked == true)
        {
            LogList.ScrollIntoView(entry);
        }

        UpdateLogCount();
    }

    private void OnLogCleared()
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(OnLogCleared));
            return;
        }

        _logView.Clear();
        UpdateLogCount();
    }

    private void ClearLog_Click(object sender, RoutedEventArgs e)
    {
        _core.Log.Clear();
    }

    private void UpdateLogCount()
    {
        LogCountText.Text = $"записей: {_logView.Count}";
    }

    // ----- События из фоновых потоков -----

    private void OnClientCountChanged(int count)
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(() => OnClientCountChanged(count)));
            return;
        }

        UpdateClientCount(count);
        UpdateFilesView();
    }

    private void OnServerStateChanged(bool running)
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(() => OnServerStateChanged(running)));
            return;
        }

        UpdateServerState();
        UpdateClientCount(_core.Tcp.ClientCount);
    }

    private void OnSettingsReloaded()
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(OnSettingsReloaded));
            return;
        }

        RefreshCalendarView();
        UpdateAlarmView();
        UpdateClock();
        UpdateIcsStatus();
        UpdatePorts();
        UpdateExtensionsView();
        UpdateFilesView();
        RefreshFileRows();
    }

    private void OnAlarmStateChanged()
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(OnAlarmStateChanged));
            return;
        }

        UpdateAlarmView();
        UpdateClock();
    }

    private void OnCalendarRemoteChanged()
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(new Action(OnCalendarRemoteChanged));
            return;
        }

        UpdateIcsStatus();
    }
}
