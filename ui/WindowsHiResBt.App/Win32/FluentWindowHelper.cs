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

    public static void UpdatePalette(ResourceDictionary resources)
    {
        bool dark = IsDarkModeEnabled(), contrast = SystemParameters.HighContrast;
        bool clear = IsTransparencyEnabled();
        void Paint(string key, Color fallback, string night, string day, string? end = null)
        {
            Color first = (Color)ColorConverter.ConvertFromString(dark ? night : day);
            Brush brush = contrast ? new SolidColorBrush(fallback) :
                end is null ? new SolidColorBrush(first) :
                new LinearGradientBrush(first, (Color)ColorConverter.ConvertFromString(dark ? end : "#CEDFF8"), 45);
            brush.Freeze();
            resources[key] = brush;
        }
        Paint("Surface", SystemColors.WindowColor, clear ? "#CD253E68" : "#304973", "#EFF6FF", clear ? "#DE101A32" : "#101A32");
        Paint("Hero", SystemColors.WindowColor, "#365A92", "#DFEEFF", "#668BCE");
        Paint("Ink", SystemColors.WindowTextColor, "#F6FAFF", "#102746");
        Paint("SelectedInk", SystemColors.HighlightTextColor, "#FFFFFF", "#102746");
        Paint("Sub", SystemColors.WindowTextColor, "#D2E2FF", "#294568");
        Paint("Rim", SystemColors.WindowTextColor, "#56E1EFFF", "#555273A1");
        Paint("Frost", SystemColors.WindowColor, "#16D0E5FF", "#80FFFFFF");
        Paint("Active", SystemColors.HighlightColor, "#406699", "#ACCFFA");
        Paint("Ice", SystemColors.WindowTextColor, "#B4E2FF", "#145DA0");
        Paint("Mint", SystemColors.WindowTextColor, "#91F9E0", "#055349");
        Paint("Pill", SystemColors.WindowColor, "#BA12364C", "#AEF9E8");
        Paint("Warn", SystemColors.WindowTextColor, "#FFDC9A", "#6B4100");
        Paint("WarnPill", SystemColors.WindowColor, "#CC433320", "#FFE3AD");
        Paint("Track", SystemColors.GrayTextColor, "#3DE1EFFF", "#33143760");
        Paint("Popup", SystemColors.WindowColor, "#223A63", "#F3F8FF");
        Paint("Chip", SystemColors.WindowColor, "#8C10203A", "#00FFFFFF");
        Paint("Ripple", SystemColors.WindowColor, "#D8F1FF", "#3F7FC4");
        Paint("Grip", SystemColors.HighlightColor, "#FFFFFF", "#FFFFFF");
        Paint("Knob", SystemColors.WindowColor, "#223A63", "#F3F8FF");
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
