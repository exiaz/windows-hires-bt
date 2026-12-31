using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Automation.Peers;
using System.Windows.Interop;
using System.Windows.Media;
using Microsoft.Win32;

namespace WindowsHiResBt.App.Win32;

internal static class FluentWindowHelper
{
    private const int DwmwaUseImmersiveDarkMode = 20;
    private const int DwmwaWindowCornerPreference = 33;
    private const int DwmwaSystemBackdropType = 38;
    private const int DwmwcpRound = 2;
    private const int DwmsbtNone = 1;
    private const int DwmsbtMainWindow = 2;      // Mica
    private const int DwmsbtTransientWindow = 3; // Acrylic

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);

    [DllImport("user32.dll")]
    private static extern IntPtr GetForegroundWindow();

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool AllowSetForegroundWindow(int dwProcessId);

    public static void AllowOtherProcessToTakeForeground() => _ = AllowSetForegroundWindow(-1); // ASFW_ANY

    public static IntPtr CaptureForegroundWindow() => GetForegroundWindow();

    public static void RestoreForegroundWindow(IntPtr hwnd)
    {
        if (hwnd != IntPtr.Zero)
        {
            _ = SetForegroundWindow(hwnd);
        }
    }

    // WPF does not tell screen readers when the text of a live region changes.
    public static void AnnounceLiveRegion(UIElement element) =>
        UIElementAutomationPeer.CreatePeerForElement(element)?.RaiseAutomationEvent(AutomationEvents.LiveRegionChanged);

    public static bool IsTransparencyEnabled()
    {
        if (SystemParameters.HighContrast) return false;
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(
                @"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize", writable: false);
            if (key?.GetValue("EnableTransparency") is int v) return v != 0;
        }
        catch
        {
            // Fall back to solid surface if registry read fails.
        }
        return false;
    }

    // Windows has one color mode for the taskbar and another for apps.
    public static bool IsTaskbarDark() =>
        SystemParameters.HighContrast ? SystemColors.WindowColor.R < 128 : IsDarkModeEnabled("SystemUsesLightTheme");

    public static bool IsDarkModeEnabled(string modeValue = "AppsUseLightTheme")
    {
        if (SystemParameters.HighContrast) return false;
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(
                @"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize", writable: false);
            if (key?.GetValue(modeValue) is int v) return v == 0;
        }
        catch
        {
            // Default light if unreadable.
        }
        return false;
    }

    public static void ApplyWindows11Chrome(Window window, bool transientAcrylic)
    {
        var hwnd = new WindowInteropHelper(window).Handle;
        if (hwnd == IntPtr.Zero) return;

        int round = DwmwcpRound;
        _ = DwmSetWindowAttribute(hwnd, DwmwaWindowCornerPreference, ref round, sizeof(int));

        int dark = IsDarkModeEnabled() ? 1 : 0;
        _ = DwmSetWindowAttribute(hwnd, DwmwaUseImmersiveDarkMode, ref dark, sizeof(int));

        bool transparency = IsTransparencyEnabled();
        int backdrop = transparency
            ? (transientAcrylic ? DwmsbtTransientWindow : DwmsbtMainWindow)
            : DwmsbtNone;
        int hr = DwmSetWindowAttribute(hwnd, DwmwaSystemBackdropType, ref backdrop, sizeof(int));

        // Use solid native background when High Contrast is active or transparency effects are disabled (DESIGN.md).
        if (!transparency || hr != 0)
        {
            window.ClearValue(Window.BackgroundProperty);
        }
        else
        {
            window.Background = Brushes.Transparent;
        }
    }
}
