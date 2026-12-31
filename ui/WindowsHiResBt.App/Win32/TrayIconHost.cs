using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;

namespace WindowsHiResBt.App.Win32;

// Pure Win32 notification area icon host supporting Explorer restarts (TaskbarCreated),
// Per-Monitor V2 DPI flyout anchoring, and Windows toast/balloon notifications.
internal sealed class TrayIconHost : IDisposable
{
    private const uint TrayIconId = 1u;
    private const int WmTrayCallback = 0x8000 + 0x100; // WM_APP + 0x100
    private const int WmContextMenu = 0x007B;
    private const int NinSelect = 0x0400;
    private const int NinKeySelect = 0x0401;

    private const uint NimAdd = 0x00000000;
    private const uint NimModify = 0x00000001;
    private const uint NimDelete = 0x00000002;
    private const uint NimSetVersion = 0x00000004;
    private const uint NotifyIconVersion4 = 4;

    private const uint NifMessage = 0x00000001;
    private const uint NifIcon = 0x00000002;
    private const uint NifTip = 0x00000004;
    private const uint NifInfo = 0x00000010;
    private const uint NifShowTip = 0x00000080;
    private const uint NiifInfo = 0x00000001;
    private const uint NiifNoSound = 0x00000010;

    private const uint MonitorDefaultToNearest = 2;
    private const uint SwpNoSize = 0x0001, SwpNoZOrder = 0x0004, SwpNoActivate = 0x0010;

    private readonly HwndSource _messageWindow;
    private readonly uint _taskbarCreatedMsg;
    private IntPtr _iconHandle;
    private string _tooltip = "Windows Hi-res BT";
    private (string Tooltip, bool Streaming, bool Dark)? _shown;
    private bool _disposed;

    public event Action? LeftClick;
    public event Action? RightClick;

    public TrayIconHost()
    {
        _taskbarCreatedMsg = RegisterWindowMessageW("TaskbarCreated");

        var p = new HwndSourceParameters("WindowsHiResBtTrayHost")
        {
            Width = 0,
            Height = 0,
            WindowStyle = 0,
        };
        _messageWindow = new HwndSource(p);
        _messageWindow.AddHook(WndProc);
        _iconHandle = CreateHeadphoneIcon(streaming: false);
        AddIcon();
    }

    public void UpdateStatus(string tooltip, bool streaming)
    {
        if (_disposed) return;
        _tooltip = string.IsNullOrWhiteSpace(tooltip) ? "Windows Hi-res BT" : tooltip;
        if (_tooltip.Length > 127) _tooltip = _tooltip[..127];

        var next = (_tooltip, streaming, FluentWindowHelper.IsTaskbarDark());
        if (_shown == next) return;
        _shown = next;

        IntPtr nextIcon = CreateHeadphoneIcon(streaming);
        if (nextIcon != IntPtr.Zero)
        {
            IntPtr old = _iconHandle;
            _iconHandle = nextIcon;
            if (old != IntPtr.Zero) DestroyIcon(old);
        }

        var data = CreateBaseData();
        data.uFlags = NifTip | NifShowTip | NifIcon;
        data.hIcon = _iconHandle;
        data.szTip = _tooltip;
        _ = Shell_NotifyIconW(NimModify, ref data);
    }

    public void ShowNotification(string title, string body)
    {
        if (_disposed) return;
        var data = CreateBaseData();
        data.uFlags = NifInfo | NifShowTip;
        data.dwInfoFlags = NiifInfo | NiifNoSound;
        data.szInfoTitle = title.Length > 63 ? title[..63] : title;
        data.szInfo = body.Length > 255 ? body[..255] : body;
        _ = Shell_NotifyIconW(NimModify, ref data);
    }

    // Positions a flyout window cleanly inside the tray icon's monitor work area
    // across multi-monitor setups, 100/150/200% DPI scaling, and auto-hide taskbars.
    public void PositionFlyoutWindow(Window flyout, double widthDip, double heightDip)
    {
        RECT anchorPx;
        var ident = new NOTIFYICONIDENTIFIER
        {
            cbSize = (uint)Marshal.SizeOf<NOTIFYICONIDENTIFIER>(),
            hWnd = _messageWindow.Handle,
            uID = TrayIconId,
        };
        if (Shell_NotifyIconGetRect(ref ident, out anchorPx) != 0)
        {
            GetCursorPos(out var pt);
            anchorPx = new RECT { Left = pt.X, Top = pt.Y, Right = pt.X + 1, Bottom = pt.Y + 1 };
        }

        IntPtr hMon = MonitorFromRect(ref anchorPx, MonitorDefaultToNearest);
        var monInfo = new MONITORINFO { cbSize = (uint)Marshal.SizeOf<MONITORINFO>() };
        if (!GetMonitorInfoW(hMon, ref monInfo))
        {
            flyout.Left = SystemParameters.WorkArea.Right - widthDip - 12;
            flyout.Top = SystemParameters.WorkArea.Bottom - heightDip - 12;
            return;
        }

        double scale = GetMonitorScale(hMon);
        double workLeft = monInfo.rcWork.Left / scale;
        double workTop = monInfo.rcWork.Top / scale;
        double workRight = monInfo.rcWork.Right / scale;
        double workBottom = monInfo.rcWork.Bottom / scale;

        double anchorCenterX = ((anchorPx.Left + anchorPx.Right) * 0.5) / scale;
        double anchorTop = anchorPx.Top / scale;
        double anchorBottom = anchorPx.Bottom / scale;
        const double margin = 12.0;

        double left = anchorCenterX - (widthDip * 0.5);
        left = Math.Clamp(left, workLeft + margin, Math.Max(workLeft + margin, workRight - widthDip - margin));

        // Prefer above taskbar if icon is near bottom; otherwise below icon, clamped to work area.
        double top;
        if (anchorTop >= workBottom - 4)
        {
            top = workBottom - heightDip - margin;
        }
        else if (anchorBottom <= workTop + 4)
        {
            top = workTop + margin;
        }
        else
        {
            top = anchorTop - heightDip - margin;
            if (top < workTop + margin) top = anchorBottom + margin;
        }
        top = Math.Clamp(top, workTop + margin, Math.Max(workTop + margin, workBottom - heightDip - margin));

        // Window.Left/Top use the DPI of the monitor that the window is on now, not of the target monitor.
        _ = SetWindowPos(new WindowInteropHelper(flyout).EnsureHandle(), IntPtr.Zero,
                         (int)Math.Round(left * scale), (int)Math.Round(top * scale), 0, 0,
                         SwpNoSize | SwpNoZOrder | SwpNoActivate);
    }

    private void AddIcon()
    {
        var data = CreateBaseData();
        data.uFlags = NifMessage | NifIcon | NifTip | NifShowTip;
        data.uCallbackMessage = WmTrayCallback;
        data.hIcon = _iconHandle;
        data.szTip = _tooltip;
        _ = Shell_NotifyIconW(NimAdd, ref data);
        data.uTimeoutOrVersion = NotifyIconVersion4;
        _ = Shell_NotifyIconW(NimSetVersion, ref data);
    }

    private NOTIFYICONDATAW CreateBaseData() => new()
    {
        cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
        hWnd = _messageWindow.Handle,
        uID = TrayIconId,
        szTip = string.Empty,
        szInfo = string.Empty,
        szInfoTitle = string.Empty,
    };

    private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        if (_taskbarCreatedMsg != 0 && (uint)msg == _taskbarCreatedMsg)
        {
            // Explorer restarted: re-register tray icon automatically (DESIGN.md).
            AddIcon();
            handled = true;
            return IntPtr.Zero;
        }

        if (msg == WmTrayCallback)
        {
            int evt = unchecked((int)(lParam.ToInt64() & 0xFFFF));
            // Version 4 sends these in addition to the raw button messages. Handle only one of each pair.
            if (evt == NinSelect || evt == NinKeySelect)
            {
                LeftClick?.Invoke();
                handled = true;
            }
            else if (evt == WmContextMenu)
            {
                RightClick?.Invoke();
                handled = true;
            }
        }
        return IntPtr.Zero;
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        var data = CreateBaseData();
        _ = Shell_NotifyIconW(NimDelete, ref data);
        _messageWindow.RemoveHook(WndProc);
        _messageWindow.Dispose();
        if (_iconHandle != IntPtr.Zero)
        {
            DestroyIcon(_iconHandle);
            _iconHandle = IntPtr.Zero;
        }
    }

    private static double GetMonitorScale(IntPtr hMon)
    {
        if (GetDpiForMonitor(hMon, 0, out uint dpiX, out _) == 0 && dpiX >= 96)
        {
            return dpiX / 96.0;
        }
        return 1.0;
    }

    // Draws a clean 32x32 32-bit ARGB headphone glyph so the tray icon stays crisp at all DPIs.
    private static IntPtr CreateHeadphoneIcon(bool streaming)
    {
        const int size = 32;
        uint[] pixels = new uint[size * size];
        bool darkTaskbar = FluentWindowHelper.IsTaskbarDark();
        uint fg = darkTaskbar ? 0xFFFFFFFFu : 0xFF1A1A1Au;
        uint badge = streaming ? 0xFF0078D4u : 0xFF6B7280u; // Accent cue paired with glyph weight

        void Put(int x, int y, uint color)
        {
            if ((uint)x < size && (uint)y < size) pixels[y * size + x] = color;
        }

        // Headband arch
        for (int y = 4; y < 22; y++)
        {
            for (int x = 3; x < 29; x++)
            {
                double dx = x - 15.5;
                double dy = y - 16.5;
                double dist = Math.Sqrt(dx * dx + dy * dy);
                if (y <= 18 && dist >= 9.0 && dist <= 12.2)
                {
                    Put(x, y, fg);
                }
            }
        }
        // Left & right ear cups
        for (int y = 16; y <= 26; y++)
        {
            for (int x = 4; x <= 9; x++) Put(x, y, fg);
            for (int x = 22; x <= 27; x++) Put(x, y, fg);
        }
        // Center Hi-Res dot / streaming indicator
        for (int y = 21; y <= 27; y++)
        {
            for (int x = 13; x <= 18; x++)
            {
                double dx = x - 15.5;
                double dy = y - 24.0;
                if (dx * dx + dy * dy <= 7.5) Put(x, y, badge);
            }
        }

        var bmi = new BITMAPV5HEADER
        {
            bV5Size = (uint)Marshal.SizeOf<BITMAPV5HEADER>(),
            bV5Width = size,
            bV5Height = -size, // top-down
            bV5Planes = 1,
            bV5BitCount = 32,
            bV5Compression = 3, // BI_BITFIELDS
            bV5RedMask = 0x00FF0000,
            bV5GreenMask = 0x0000FF00,
            bV5BlueMask = 0x000000FF,
            bV5AlphaMask = 0xFF000000,
        };

        IntPtr hdc = GetDC(IntPtr.Zero);
        IntPtr hColor = CreateDIBSection(hdc, ref bmi, 0, out IntPtr bits, IntPtr.Zero, 0);
        ReleaseDC(IntPtr.Zero, hdc);
        if (hColor == IntPtr.Zero || bits == IntPtr.Zero) return IntPtr.Zero;

        int[] signedPixels = new int[pixels.Length];
        Buffer.BlockCopy(pixels, 0, signedPixels, 0, pixels.Length * sizeof(uint));
        Marshal.Copy(signedPixels, 0, bits, signedPixels.Length);

        IntPtr hMask = CreateBitmap(size, size, 1, 1, IntPtr.Zero);
        var ii = new ICONINFO
        {
            fIcon = true,
            hbmColor = hColor,
            hbmMask = hMask,
        };
        IntPtr hIcon = CreateIconIndirect(ref ii);
        DeleteObject(hColor);
        DeleteObject(hMask);
        return hIcon;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct NOTIFYICONDATAW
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

    [StructLayout(LayoutKind.Sequential)]
    private struct NOTIFYICONIDENTIFIER
    {
        public uint cbSize;
        public IntPtr hWnd;
        public uint uID;
        public Guid guidItem;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct RECT { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT { public int X, Y; }

    [StructLayout(LayoutKind.Sequential)]
    private struct MONITORINFO
    {
        public uint cbSize;
        public RECT rcMonitor;
        public RECT rcWork;
        public uint dwFlags;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct ICONINFO
    {
        [MarshalAs(UnmanagedType.Bool)]
        public bool fIcon;
        public int xHotspot;
        public int yHotspot;
        public IntPtr hbmMask;
        public IntPtr hbmColor;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct BITMAPV5HEADER
    {
        public uint bV5Size;
        public int bV5Width;
        public int bV5Height;
        public ushort bV5Planes;
        public ushort bV5BitCount;
        public uint bV5Compression;
        public uint bV5SizeImage;
        public int bV5XPelsPerMeter;
        public int bV5YPelsPerMeter;
        public uint bV5ClrUsed;
        public uint bV5ClrImportant;
        public uint bV5RedMask;
        public uint bV5GreenMask;
        public uint bV5BlueMask;
        public uint bV5AlphaMask;
        public uint bV5CSType;
        public int bV5Endpoints1, bV5Endpoints2, bV5Endpoints3, bV5Endpoints4, bV5Endpoints5, bV5Endpoints6, bV5Endpoints7, bV5Endpoints8, bV5Endpoints9;
        public uint bV5GammaRed, bV5GammaGreen, bV5GammaBlue;
        public uint bV5Intent, bV5ProfileData, bV5ProfileSize, bV5Reserved;
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool Shell_NotifyIconW(uint dwMessage, ref NOTIFYICONDATAW lpData);

    [DllImport("shell32.dll")]
    private static extern int Shell_NotifyIconGetRect(ref NOTIFYICONIDENTIFIER identifier, out RECT iconLocation);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern uint RegisterWindowMessageW(string lpString);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetCursorPos(out POINT lpPoint);

    [DllImport("user32.dll")]
    private static extern IntPtr MonitorFromRect(ref RECT lprc, uint dwFlags);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetMonitorInfoW(IntPtr hMonitor, ref MONITORINFO lpmi);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int x, int y, int cx, int cy, uint flags);

    [DllImport("shcore.dll")]
    private static extern int GetDpiForMonitor(IntPtr hmonitor, int dpiType, out uint dpiX, out uint dpiY);

    [DllImport("user32.dll")]
    private static extern IntPtr GetDC(IntPtr hWnd);

    [DllImport("user32.dll")]
    private static extern int ReleaseDC(IntPtr hWnd, IntPtr hDC);

    [DllImport("gdi32.dll")]
    private static extern IntPtr CreateDIBSection(IntPtr hdc, ref BITMAPV5HEADER pbmi, uint usage, out IntPtr ppvBits, IntPtr hSection, uint offset);

    [DllImport("gdi32.dll")]
    private static extern IntPtr CreateBitmap(int nWidth, int nHeight, uint nPlanes, uint nBitCount, IntPtr lpBits);

    [DllImport("gdi32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeleteObject(IntPtr ho);

    [DllImport("user32.dll")]
    private static extern IntPtr CreateIconIndirect(ref ICONINFO piconinfo);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DestroyIcon(IntPtr hIcon);
}
