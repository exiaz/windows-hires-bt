using Microsoft.Win32;

namespace WindowsHiResBt.App;

/// <summary>Opens the app when the user signs in. Setup writes the same value.</summary>
internal static class SignIn
{
    private const string Run = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Run", Name = "WindowsHiResBT";
    // Task Manager and Windows Settings keep their own switch here. An odd first byte means off.
    private const string Approved = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run";

    public static bool Enabled
    {
        get
        {
            using var run = Registry.CurrentUser.OpenSubKey(Run);
            using var approved = Registry.CurrentUser.OpenSubKey(Approved);
            return run?.GetValue(Name) is string && !(approved?.GetValue(Name) is byte[] { Length: > 0 } state && state[0] % 2 == 1);
        }
        set
        {
            using var run = Registry.CurrentUser.CreateSubKey(Run);
            using var approved = Registry.CurrentUser.OpenSubKey(Approved, writable: true);
            approved?.DeleteValue(Name, throwOnMissingValue: false);
            if (value) run.SetValue(Name, $"\"{Environment.ProcessPath}\"");
            else run.DeleteValue(Name, throwOnMissingValue: false);
        }
    }
}
