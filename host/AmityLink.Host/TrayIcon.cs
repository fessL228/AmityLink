using System.Runtime.InteropServices;

namespace AmityLink.Host;

/// <summary>
/// Иконка хоста в области уведомлений Windows через Shell_NotifyIcon (без WinForms).
/// Левый клик или двойной клик — показать окно, правый клик — нативное контекстное
/// меню («Открыть окно AmityLink» и «Выход»).
///
/// Callback-версия иконки — «легаси» (NIM_SETVERSION не вызывается): тогда сообщения
/// приходят как wParam = идентификатор иконки, lParam = сообщение мыши
/// (WM_LBUTTONUP / WM_RBUTTONUP). Версия 4 использует другой формат (wParam — экранные
/// координаты, lParam = MAKELONG(сообщение, id)) и требует разбора NIN_SELECT/
/// NIN_KEYSELECT для клавиатуры; легаси-формат проще и надёжнее.
///
/// Окно-приёмник — скрытое окно верхнего уровня (WS_POPUP без WS_VISIBLE), а не
/// HWND_MESSAGE: в него приходят сообщения от Shell_NotifyIcon, его видно через
/// EnumThreadWindows, и для контекстного меню работает документированный приём
/// SetForegroundWindow + TrackPopupMenu + WM_NULL (иначе меню не закрывается по клику
/// мимо него). WPF-овское HwndSource-окно здесь не подходит: его внутренний WndProc
/// не доставляет кастомные сообщения (WM_TRAYICON) в хуки — иконка не реагирует.
/// Меню строится через TrackPopupMenu: WPF-попапы из трея не открываются, когда
/// у приложения нет активного окна.
/// Иконка удаляется явно через Dispose.
/// </summary>
internal sealed class TrayIcon : IDisposable
{
    private const uint NIM_ADD = 0x00000000;
    private const uint NIM_DELETE = 0x00000002;

    private const uint NIF_MESSAGE = 0x00000001;
    private const uint NIF_ICON = 0x00000002;
    private const uint NIF_TIP = 0x00000004;

    private const int WmContextMenu = 0x007B;
    private const int WmLeftButtonUp = 0x0202;
    private const int WmLeftButtonDoubleClick = 0x0203;
    private const int WmRightButtonUp = 0x0205;
    private const uint WmUser = 0x0400;
    private const uint WmTrayIcon = WmUser + 0x0019;
    private const uint WmNull = 0x0000;

    private const uint TrayId = 1001;
    private const string TrayTip = "AmityLink — хост планшета AMiTY";

    private const string TrayWindowClassName = "AmityLink.TrayMessageWindow";
    private const uint WsPopup = 0x80000000;

    // --- Нативное меню ---
    private const int CmdOpen = 1;
    private const int CmdExit = 2;

    private const uint MfString = 0x0000;
    private const uint MfGrayed = 0x0001;
    private const uint MfSeparator = 0x0800;
    private const uint TpmLeftAlign = 0x0000;
    private const uint TpmRightButton = 0x0002;
    private const uint TpmNonotify = 0x0080;
    private const uint TpmReturnCmd = 0x0100;

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct NotifyIconData
    {
        public uint cbSize;
        public IntPtr hWnd;
        public uint uID;
        public uint uFlags;
        public uint uCallbackMessage;
        public IntPtr hIcon;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string szTip;
        public uint dwState;
        public uint dwStateMask;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)]
        public string szInfo;
        public uint uTimeoutOrVersion;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)]
        public string szInfoTitle;
        public uint dwInfoFlags;
        public Guid guidItem;
        public IntPtr hBalloonIcon;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct WndClass
    {
        public uint style;
        public IntPtr lpfnWndProc;
        public int cbClsExtra;
        public int cbWndExtra;
        public IntPtr hInstance;
        public IntPtr hIcon;
        public IntPtr hCursor;
        public IntPtr hbrBackground;
        [MarshalAs(UnmanagedType.LPWStr)]
        public string? lpszMenuName;
        [MarshalAs(UnmanagedType.LPWStr)]
        public string? lpszClassName;
    }

    private delegate IntPtr NativeWndProc(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern bool Shell_NotifyIcon(uint message, ref NotifyIconData data);

    [DllImport("user32.dll")]
    private static extern bool DestroyIcon(IntPtr hIcon);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern ushort RegisterClassW(ref WndClass wc);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr CreateWindowExW(
        uint dwExStyle,
        string lpClassName,
        string lpWindowName,
        uint dwStyle,
        int x,
        int y,
        int nWidth,
        int nHeight,
        IntPtr hWndParent,
        IntPtr hMenu,
        IntPtr hInstance,
        IntPtr lpParam);

    [DllImport("user32.dll")]
    private static extern bool DestroyWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    private static extern IntPtr DefWindowProcW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr GetModuleHandleW(string? lpModuleName);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr CreatePopupMenu();

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern bool AppendMenu(IntPtr hMenu, uint flags, IntPtr idNewItem, string? newItem);

    [DllImport("user32.dll")]
    private static extern bool DestroyMenu(IntPtr hMenu);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int TrackPopupMenuEx(IntPtr hMenu, uint flags, int x, int y, IntPtr hwnd, IntPtr lptpm);

    [DllImport("user32.dll")]
    private static extern bool GetCursorPos(out NativePoint point);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential)]
    private struct NativePoint
    {
        public int X;
        public int Y;
    }

    /// <summary>Показать главное окно (левый клик или пункт меню).</summary>
    public event Action? OpenRequested;

    /// <summary>Выход из приложения (пункт меню «Выход»).</summary>
    public event Action? ExitRequested;

    // Делегат WndProc нужно хранить в поле: иначе сборщик мусора уберёт его,
    // а окно будет слать сообщения в освобождённую память.
    private NativeWndProc? _wndProcDelegate;
    private IntPtr _hwnd = IntPtr.Zero;
    private IntPtr _icon = IntPtr.Zero;
    private bool _disposed;
    private string _statusText = "Сервер: состояние неизвестно";

    public void SetServerState(bool running)
    {
        _statusText = running ? "Сервер: работает" : "Сервер: остановлен";
    }

    /// <summary>Добавляет иконку в область уведомлений. False — показать не удалось.</summary>
    public bool Show()
    {
        if (_disposed) return false;
        if (_hwnd != IntPtr.Zero) return true;

        if (!CreateMessageWindow()) return false;

        _icon = CreateIcon();

        var data = BuildData();
        if (!Shell_NotifyIcon(NIM_ADD, ref data))
        {
            DestroyIcon(_icon);
            _icon = IntPtr.Zero;
            DestroyWindow(_hwnd);
            _hwnd = IntPtr.Zero;
            return false;
        }

        // NIM_SETVERSION сознательно не вызываем: легаси-callback (wParam = id,
        // lParam = сообщение мыши) надёжнее и проще, чем формат версии 4.
        return true;
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;

        if (_hwnd != IntPtr.Zero)
        {
            var data = BuildData();
            Shell_NotifyIcon(NIM_DELETE, ref data);
            DestroyWindow(_hwnd);
            _hwnd = IntPtr.Zero;
        }

        if (_icon != IntPtr.Zero)
        {
            DestroyIcon(_icon);
            _icon = IntPtr.Zero;
        }
    }

    /// <summary>
    /// Регистрирует класс и создаёт скрытое окно верхнего уровня (WS_POPUP без
    /// WS_VISIBLE): приёмник сообщений иконки. Возвращает False, если окно создать
    /// не удалось.
    /// </summary>
    private bool CreateMessageWindow()
    {
        _wndProcDelegate = WndProc;

        var hInstance = GetModuleHandleW(null);
        if (hInstance == IntPtr.Zero) return false;

        var wc = new WndClass
        {
            lpfnWndProc = Marshal.GetFunctionPointerForDelegate(_wndProcDelegate),
            hInstance = hInstance,
            lpszClassName = TrayWindowClassName,
        };

        // Повторная регистрация того же класса вернёт 0 с ERROR_CLASS_ALREADY_EXISTS — это нормально.
        RegisterClassW(ref wc);

        _hwnd = CreateWindowExW(
            0,
            TrayWindowClassName,
            string.Empty,
            WsPopup,
            0, 0, 0, 0,
            IntPtr.Zero,
            IntPtr.Zero,
            hInstance,
            IntPtr.Zero);

        return _hwnd != IntPtr.Zero;
    }

    private NotifyIconData BuildData()
    {
        return new NotifyIconData
        {
            cbSize = (uint)Marshal.SizeOf<NotifyIconData>(),
            hWnd = _hwnd,
            uID = TrayId,
            uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP,
            uCallbackMessage = WmTrayIcon,
            hIcon = _icon,
            szTip = TrayTip,
        };
    }

    private IntPtr WndProc(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam)
    {
        if (msg == WmTrayIcon && wParam.ToInt64() == TrayId)
        {
            switch (unchecked((int)(long)lParam))
            {
                case WmLeftButtonUp:
                case WmLeftButtonDoubleClick:
                    OpenRequested?.Invoke();
                    return IntPtr.Zero;

                case WmContextMenu:
                case WmRightButtonUp:
                    // Правый клик: меню показываем в позиции курсора (координаты
                    // в легаси-формате не передаются, берём GetCursorPos).
                    ShowMenu();
                    return IntPtr.Zero;
            }
        }

        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    /// <summary>
    /// Показывает нативное контекстное меню. По MSDN перед TrackPopupMenu окно
    /// делаем foreground, а после — отправляем WM_NULL, иначе меню не закроется
    /// при клике мимо него.
    /// </summary>
    private void ShowMenu()
    {
        GetCursorPos(out var cursor);

        var menu = CreatePopupMenu();
        if (menu == IntPtr.Zero) return;

        AppendMenu(menu, MfString | MfGrayed, IntPtr.Zero, _statusText);
        AppendMenu(menu, MfString, (IntPtr)CmdOpen, "Открыть окно AmityLink");
        AppendMenu(menu, MfSeparator, IntPtr.Zero, null);
        AppendMenu(menu, MfString, (IntPtr)CmdExit, "Выход");

        SetForegroundWindow(_hwnd);

        var command = TrackPopupMenuEx(
            menu,
            TpmLeftAlign | TpmRightButton | TpmNonotify | TpmReturnCmd,
            cursor.X,
            cursor.Y,
            _hwnd,
            IntPtr.Zero);

        PostMessageW(_hwnd, WmNull, IntPtr.Zero, IntPtr.Zero);
        DestroyMenu(menu);

        if (command == CmdOpen) OpenRequested?.Invoke();
        else if (command == CmdExit) ExitRequested?.Invoke();
    }

    /// <summary>Рисует простую иконку: синий скруглённый квадрат с белой буквой «A».</summary>
    private static IntPtr CreateIcon()
    {
        const int size = 32;
        using var bitmap = new System.Drawing.Bitmap(size, size);
        using (var graphics = System.Drawing.Graphics.FromImage(bitmap))
        {
            graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
            graphics.Clear(System.Drawing.Color.Transparent);

            using var path = CreateRoundedRectPath(new System.Drawing.Rectangle(1, 1, size - 2, size - 2), 8);
            using var brush = new System.Drawing.SolidBrush(System.Drawing.Color.FromArgb(45, 108, 223));
            graphics.FillPath(brush, path);

            using var font = new System.Drawing.Font("Segoe UI", 18f, System.Drawing.FontStyle.Bold, System.Drawing.GraphicsUnit.Pixel);
            using var format = new System.Drawing.StringFormat
            {
                Alignment = System.Drawing.StringAlignment.Center,
                LineAlignment = System.Drawing.StringAlignment.Center,
            };
            graphics.DrawString("A", font, System.Drawing.Brushes.White,
                new System.Drawing.RectangleF(0, 0, size, size), format);
        }

        return bitmap.GetHicon();
    }

    private static System.Drawing.Drawing2D.GraphicsPath CreateRoundedRectPath(System.Drawing.Rectangle bounds, int radius)
    {
        var path = new System.Drawing.Drawing2D.GraphicsPath();
        var d = radius * 2;
        path.AddArc(bounds.X, bounds.Y, d, d, 180, 90);
        path.AddArc(bounds.Right - d, bounds.Y, d, d, 270, 90);
        path.AddArc(bounds.Right - d, bounds.Bottom - d, d, d, 0, 90);
        path.AddArc(bounds.X, bounds.Bottom - d, d, d, 90, 90);
        path.CloseFigure();
        return path;
    }
}
