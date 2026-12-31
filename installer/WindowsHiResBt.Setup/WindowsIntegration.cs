using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Windows;
using System.Windows.Interop;
using Microsoft.Win32;

namespace WindowsHiResBt.Setup;

internal static class WindowsIntegration
{
    public const string ProductName = "Windows Audio Control";
    // Versions before 0.1.9 used this name in the installation manifest and the Start Menu.
    public const string LegacyProductName = "Windows Hi-res BT";
    public const string PublisherName = "Windows Audio Control";
    public const string ServiceName = "WindowsHiResBtSvc";
    public const string ServiceDisplayName = "Windows Audio Control Codec Service";
    public const string ServiceDescription =
        "Manages local Bluetooth A2DP LDAC/SBC streaming, per-device codec preferences, and Named Pipe IPC for Windows Audio Control.";
    public const string UninstallRegistrySubKey = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\WindowsHiResBT";
    public const string RunRegistrySubKey = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Run";
    public const string RunValueName = "WindowsHiResBT";

    public static bool IsCurrentProcessAdministrator()
    {
        using var identity = WindowsIdentity.GetCurrent();
        var principal = new WindowsPrincipal(identity);
        return principal.IsInRole(WindowsBuiltInRole.Administrator);
    }

    public static bool ReadSecureBootEnabled()
    {
        try
        {
            using var key = Registry.LocalMachine.OpenSubKey(@"SYSTEM\CurrentControlSet\Control\SecureBoot\State");
            return key?.GetValue("UEFISecureBootEnabled") is int v && v != 0;
        }
        catch
        {
            return false;
        }
    }

    public static bool ReadHvciEnabled()
    {
        try
        {
            using var key = Registry.LocalMachine.OpenSubKey(
                @"SYSTEM\CurrentControlSet\Control\DeviceGuard\Scenarios\HypervisorEnforcedCodeIntegrity");
            return key?.GetValue("Enabled") is int v && v != 0;
        }
        catch
        {
            return false;
        }
    }

    public static (bool Installed, string? InstallDir, string? Version) ReadExistingInstall()
    {
        try
        {
            using var key = Registry.LocalMachine.OpenSubKey(UninstallRegistrySubKey);
            if (key is null) return (false, null, null);
            string? dir = key.GetValue("InstallLocation") as string;
            string? ver = key.GetValue("DisplayVersion") as string;
            return (!string.IsNullOrWhiteSpace(dir), dir, ver);
        }
        catch
        {
            return (false, null, null);
        }
    }

    public static void WriteUninstallRegistration(string installDir, string version, long totalBytes)
    {
        string uninstallExe = Path.Combine(installDir, "Uninstall.exe");
        string mainExe = Path.Combine(installDir, "WindowsHiResBt.exe");
        int estimatedKb = (int)Math.Max(1, totalBytes / 1024);

        using var key = Registry.LocalMachine.CreateSubKey(UninstallRegistrySubKey, writable: true)
            ?? throw new InvalidOperationException("Failed creating Uninstall registry key.");
        key.SetValue("DisplayName", ProductName, RegistryValueKind.String);
        key.SetValue("DisplayVersion", version, RegistryValueKind.String);
        key.SetValue("Publisher", PublisherName, RegistryValueKind.String);
        key.SetValue("InstallLocation", installDir, RegistryValueKind.String);
        key.SetValue("DisplayIcon", $"{mainExe},0", RegistryValueKind.String);
        key.SetValue("UninstallString", $"\"{uninstallExe}\" /uninstall", RegistryValueKind.String);
        key.SetValue("QuietUninstallString", $"\"{uninstallExe}\" /uninstall /quiet", RegistryValueKind.String);
        key.SetValue("InstallDate", DateTime.UtcNow.ToString("yyyyMMdd"), RegistryValueKind.String);
        key.SetValue("EstimatedSize", estimatedKb, RegistryValueKind.DWord);
        key.SetValue("NoModify", 1, RegistryValueKind.DWord);
        key.SetValue("NoRepair", 0, RegistryValueKind.DWord);
    }

    public static void RemoveUninstallRegistration()
    {
        Registry.LocalMachine.DeleteSubKeyTree(UninstallRegistrySubKey, throwOnMissingSubKey: false);
    }

    public static bool IsAutoStartEnabled()
    {
        using var key = Registry.CurrentUser.OpenSubKey(RunRegistrySubKey);
        return key?.GetValue(RunValueName) is not null;
    }

    public static void SetAutoStart(bool enable, string installDir)
    {
        using var key = Registry.CurrentUser.CreateSubKey(RunRegistrySubKey, writable: true);
        if (key is null) return;
        if (enable)
        {
            string appExe = Path.Combine(installDir, "WindowsHiResBt.exe");
            key.SetValue(RunValueName, $"\"{appExe}\"", RegistryValueKind.String);
        }
        else
        {
            key.DeleteValue(RunValueName, throwOnMissingValue: false);
        }
    }

    private static string StartMenuFolder(string product) =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.CommonPrograms), product);

    public static string StartMenuFolderPath => StartMenuFolder(ProductName);

    public static void CreateStartMenuShortcuts(string installDir)
    {
        RemoveStartMenuShortcuts();
        string folder = StartMenuFolderPath;
        Directory.CreateDirectory(folder);

        string appExe = Path.Combine(installDir, "WindowsHiResBt.exe");
        string uninstallExe = Path.Combine(installDir, "Uninstall.exe");
        string driverCtl = Path.Combine(installDir, "whbt_driver_ctl.exe");

        CreateShortcut(
            Path.Combine(folder, "Windows Audio Control.lnk"),
            appExe,
            "--open-settings",
            installDir,
            "Open Windows Audio Control Device Settings and system tray");

        CreateShortcut(
            Path.Combine(folder, "Windows Audio Control Tray.lnk"),
            appExe,
            string.Empty,
            installDir,
            "Start Windows Audio Control in the notification area");

        CreateShortcut(
            Path.Combine(folder, "Uninstall Windows Audio Control.lnk"),
            uninstallExe,
            "/uninstall",
            installDir,
            "Uninstall Windows Audio Control and restore default Bluetooth drivers");

        if (File.Exists(driverCtl))
        {
            CreateShortcut(
                Path.Combine(folder, "Bluetooth Driver Status.lnk"),
                driverCtl,
                "status",
                installDir,
                "Inspect Bluetooth A2DP driver status (read-only)");
        }
    }

    private static readonly string[] ShortcutPaths =
    [
        .. new[] { ProductName, LegacyProductName }.SelectMany(product =>
            new[] { product, $"{product} Tray", $"Uninstall {product}", "Bluetooth Driver Status" }
                .Select(name => Path.Combine(StartMenuFolder(product), name + ".lnk"))),
    ];

    public static bool HasStartMenuShortcuts() => ShortcutPaths.Any(File.Exists);

    public static Action CaptureShellRegistration()
    {
        using var registration = Registry.LocalMachine.OpenSubKey(UninstallRegistrySubKey);
        var values = registration?.GetValueNames().Select(name =>
            (name, value: registration.GetValue(name)!, kind: registration.GetValueKind(name))).ToArray();
        using var run = Registry.CurrentUser.OpenSubKey(RunRegistrySubKey);
        string? autoStart = run?.GetValue(RunValueName) as string;
        var shortcuts = ShortcutPaths.Where(File.Exists).ToDictionary(path => path, File.ReadAllBytes);
        return () =>
        {
            if (values is null) RemoveUninstallRegistration();
            else
            {
                using var key = Registry.LocalMachine.CreateSubKey(UninstallRegistrySubKey);
                foreach (var (name, value, kind) in values) key.SetValue(name, value, kind);
            }
            using var startup = Registry.CurrentUser.CreateSubKey(RunRegistrySubKey);
            if (autoStart is null) startup.DeleteValue(RunValueName, false);
            else startup.SetValue(RunValueName, autoStart);
            RemoveStartMenuShortcuts();
            foreach (var (path, bytes) in shortcuts)
            {
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                File.WriteAllBytes(path, bytes);
            }
        };
    }

    public static void RemoveStartMenuShortcuts()
    {
        foreach (string path in ShortcutPaths.Where(File.Exists)) File.Delete(path);
        foreach (string folder in new[] { StartMenuFolderPath, StartMenuFolder(LegacyProductName) })
        {
            if (Directory.Exists(folder) && !Directory.EnumerateFileSystemEntries(folder).Any()) Directory.Delete(folder);
        }
    }

    public static void LaunchViaDesktopShell(string targetPath, string? arguments = null)
    {
        // Opening via Explorer ensures the tray application starts in the user's standard desktop session.
        if (string.IsNullOrWhiteSpace(arguments))
        {
            Process.Start(new ProcessStartInfo("explorer.exe", $"\"{targetPath}\"")
            {
                UseShellExecute = true,
            });
            return;
        }

        string shortcut = Path.Combine(StartMenuFolderPath, "Windows Audio Control.lnk");
        if (File.Exists(shortcut))
        {
            Process.Start(new ProcessStartInfo("explorer.exe", $"\"{shortcut}\"")
            {
                UseShellExecute = true,
            });
        }
        else
        {
            Process.Start(new ProcessStartInfo(targetPath, arguments)
            {
                UseShellExecute = true,
                WorkingDirectory = Path.GetDirectoryName(targetPath) ?? string.Empty,
            });
        }
    }

    public static void StopRunningTrayProcesses(string? installDir)
    {
        foreach (var proc in Process.GetProcessesByName("WindowsHiResBt"))
        {
            try
            {
                if (!string.IsNullOrWhiteSpace(installDir))
                {
                    string? path = proc.MainModule?.FileName;
                    if (path is not null && !path.StartsWith(installDir, StringComparison.OrdinalIgnoreCase))
                    {
                        continue;
                    }
                }
                proc.CloseMainWindow();
                if (!proc.WaitForExit(2000))
                {
                    proc.Kill(entireProcessTree: false);
                    proc.WaitForExit(2000);
                }
            }
            catch
            {
                // Ignore inaccessible processes.
            }
            finally
            {
                proc.Dispose();
            }
        }
    }

    public static void InstallAndStartWindowsService(string svcExePath, ServiceStartupMode mode, Action<string> log,
                                                    bool start = true)
    {
        string binaryPath = mode == ServiceStartupMode.Simulation
            ? $"\"{svcExePath}\" --sim --audio sim"
            : $"\"{svcExePath}\" --audio loopback";

        IntPtr scm = OpenSCManagerW(null, null, ScManagerAllAccess);
        if (scm == IntPtr.Zero)
        {
            throw new Win32Exception(Marshal.GetLastWin32Error(), "Failed opening Windows Service Control Manager.");
        }

        try
        {
            IntPtr existing = OpenServiceW(scm, ServiceName, ServiceAllAccess);
            if (existing != IntPtr.Zero)
            {
                try
                {
                    log("Updating existing WindowsHiResBtSvc registration...");
                    StopServiceHandle(existing);
                    if (!ChangeServiceConfigW(
                            existing,
                            ServiceWin32OwnProcess,
                            ServiceAutoStart,
                            ServiceErrorNormal,
                            binaryPath,
                            null,
                            IntPtr.Zero,
                            null,
                            null,
                            null,
                            ServiceDisplayName))
                    {
                        throw new Win32Exception(Marshal.GetLastWin32Error(), "Failed updating WindowsHiResBtSvc configuration.");
                    }
                    ConfigureServiceMetadataAndSid(existing);
                    if (start) StartServiceHandle(existing);
                    return;
                }
                finally
                {
                    CloseServiceHandle(existing);
                }
            }

            log("Creating Windows service WindowsHiResBtSvc...");
            IntPtr svc = CreateServiceW(
                scm,
                ServiceName,
                ServiceDisplayName,
                ServiceAllAccess,
                ServiceWin32OwnProcess,
                ServiceAutoStart,
                ServiceErrorNormal,
                binaryPath,
                null,
                IntPtr.Zero,
                null,
                null,
                null);
            if (svc == IntPtr.Zero)
            {
                throw new Win32Exception(Marshal.GetLastWin32Error(), "Failed creating WindowsHiResBtSvc.");
            }

            try
            {
                ConfigureServiceMetadataAndSid(svc);
                if (start) StartServiceHandle(svc);
            }
            finally
            {
                CloseServiceHandle(svc);
            }
        }
        finally
        {
            CloseServiceHandle(scm);
        }
    }

    // Null means there was no registration to restore.
    public static bool? StopWindowsService(Action<string> log, bool delete = false, bool recoverOnTimeout = false)
        => WithService(log, svc =>
        {
            log("Stopping WindowsHiResBtSvc...");
            if (!QueryServiceStatus(svc, out var status))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot query WindowsHiResBtSvc.");
            bool running = status.CurrentState == ServiceRunning;
            try { StopServiceHandle(svc); }
            catch (TimeoutException) when (running && recoverOnTimeout)
            {
                // A stop already accepted by SCM may finish after the setup deadline.
                for (int i = 0; i < 40; ++i)
                {
                    if (QueryServiceStatus(svc, out status) && status.CurrentState == ServiceStopped)
                    {
                        StartServiceHandle(svc);
                        throw;
                    }
                    Thread.Sleep(250);
                }
                throw new TimeoutException("Service stop timed out. Check WindowsHiResBtSvc before retrying.");
            }
            if (delete && !DeleteService(svc))
            {
                int err = Marshal.GetLastWin32Error();
                if (err != ErrorServiceMarkedForDelete)
                    throw new Win32Exception(err, "Failed deleting WindowsHiResBtSvc.");
            }
            return running;
        });

    public static void RestartExistingService(Action<string> log)
    {
        if (WithService(log, svc => { StartServiceHandle(svc); return true; }) is null)
            throw new IOException("Cannot restart the missing WindowsHiResBtSvc service.");
    }

    private static bool? WithService(Action<string> log, Func<IntPtr, bool> action)
    {
        IntPtr scm = OpenSCManagerW(null, null, ScManagerAllAccess);
        if (scm == IntPtr.Zero)
        {
            throw new Win32Exception(Marshal.GetLastWin32Error(), "Failed opening Service Control Manager.");
        }

        try
        {
            IntPtr svc = OpenServiceW(scm, ServiceName, ServiceAllAccess);
            if (svc == IntPtr.Zero)
            {
                int err = Marshal.GetLastWin32Error();
                if (err == ErrorServiceDoesNotExist)
                {
                    log("WindowsHiResBtSvc is not registered.");
                    return null;
                }
                throw new Win32Exception(err, "Failed opening WindowsHiResBtSvc.");
            }

            try
            {
                return action(svc);
            }
            finally
            {
                CloseServiceHandle(svc);
            }
        }
        finally
        {
            CloseServiceHandle(scm);
        }
    }

    public static void ScheduleDeleteOnReboot(string path)
    {
        if (!MoveFileExW(path, null, MovefileDelayUntilReboot))
            throw new Win32Exception(Marshal.GetLastWin32Error(), $"Cannot schedule removal of {path}.");
    }

    public static void ApplyWindows11Chrome(Window window)
    {
        var helper = new WindowInteropHelper(window);
        IntPtr hwnd = helper.EnsureHandle();
        if (hwnd == IntPtr.Zero) return;

        int corner = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, 33, ref corner, sizeof(int));

        bool transparencyEnabled = IsTransparencyEnabled() && !SystemParameters.HighContrast;
        int backdrop = transparencyEnabled ? 2 : 1; // Mica vs None (solid)
        DwmSetWindowAttribute(hwnd, 38, ref backdrop, sizeof(int));
    }

    private static bool IsTransparencyEnabled()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(
                @"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
            return key?.GetValue("EnableTransparency") is int v ? v != 0 : true;
        }
        catch
        {
            return true;
        }
    }

    private static void ConfigureServiceMetadataAndSid(IntPtr svc)
    {
        // Set service description.
        var desc = new ServiceDescriptionNative
        {
            Description = Marshal.StringToCoTaskMemUni(ServiceDescription),
        };
        try
        {
            ChangeServiceConfig2W(svc, ServiceConfigDescription, ref desc);
        }
        finally
        {
            Marshal.FreeCoTaskMem(desc.Description);
        }

        // Enable NT SERVICE\WindowsHiResBtSvc SID in token to match WhbtBth.inf device ACL.
        var sidInfo = new ServiceSidInfoNative
        {
            ServiceSidType = ServiceSidTypeUnrestricted,
        };
        ChangeServiceConfig2W(svc, ServiceConfigServiceSidInfo, ref sidInfo);

        // Configure failure recovery: restart after 5s, 15s, then take no action.
        var actions = new ScActionNative[]
        {
            new() { Type = ScActionRestart, DelayMs = 5000 },
            new() { Type = ScActionRestart, DelayMs = 15000 },
            new() { Type = ScActionNone, DelayMs = 0 },
        };
        IntPtr actionBuf = Marshal.AllocHGlobal(Marshal.SizeOf<ScActionNative>() * actions.Length);
        try
        {
            for (int i = 0; i < actions.Length; i++)
            {
                Marshal.StructureToPtr(actions[i], IntPtr.Add(actionBuf, i * Marshal.SizeOf<ScActionNative>()), false);
            }
            var failure = new ServiceFailureActionsNative
            {
                ResetPeriodSec = 86400,
                RebootMsg = IntPtr.Zero,
                Command = IntPtr.Zero,
                ActionsCount = actions.Length,
                Actions = actionBuf,
            };
            ChangeServiceConfig2W(svc, ServiceConfigFailureActions, ref failure);
        }
        finally
        {
            Marshal.FreeHGlobal(actionBuf);
        }
    }

    private static void StopServiceHandle(IntPtr svc)
    {
        if (QueryServiceStatus(svc, out var status) && status.CurrentState == ServiceStopped)
        {
            return;
        }
        ControlService(svc, ServiceControlStop, out _);
        for (int i = 0; i < 40; i++)
        {
            if (QueryServiceStatus(svc, out status) && status.CurrentState == ServiceStopped)
            {
                return;
            }
            Thread.Sleep(250);
        }
        throw new TimeoutException("WindowsHiResBtSvc did not stop. Setup kept the installed files.");
    }

    private static void StartServiceHandle(IntPtr svc)
    {
        if (!StartServiceW(svc, 0, IntPtr.Zero))
        {
            int err = Marshal.GetLastWin32Error();
            if (err != ErrorServiceAlreadyRunning)
            {
                throw new Win32Exception(err, "Failed starting WindowsHiResBtSvc.");
            }
        }
        for (int i = 0; i < 40; i++)
        {
            if (QueryServiceStatus(svc, out var status) && status.CurrentState == ServiceRunning)
            {
                return;
            }
            Thread.Sleep(200);
        }
        throw new InvalidOperationException("WindowsHiResBtSvc did not reach Running state in time.");
    }

    private static void CreateShortcut(string lnkPath, string targetPath, string arguments, string workDir, string description)
    {
        var link = (IShellLinkW)new ShellLinkCom();
        link.SetPath(targetPath);
        if (!string.IsNullOrEmpty(arguments)) link.SetArguments(arguments);
        link.SetWorkingDirectory(workDir);
        link.SetDescription(description);
        link.SetIconLocation(targetPath, 0);
        var file = (IPersistFile)link;
        file.Save(lnkPath, false);
        Marshal.ReleaseComObject(link);
    }

    private const uint ScManagerAllAccess = 0x000F003F;
    private const uint ServiceAllAccess = 0x000F01FF;
    private const uint ServiceWin32OwnProcess = 0x00000010;
    private const uint ServiceAutoStart = 0x00000002;
    private const uint ServiceErrorNormal = 0x00000001;
    private const uint ServiceControlStop = 0x00000001;
    private const uint ServiceStopped = 0x00000001;
    private const uint ServiceRunning = 0x00000004;
    private const uint ServiceConfigDescription = 1;
    private const uint ServiceConfigFailureActions = 2;
    private const uint ServiceConfigServiceSidInfo = 5;
    private const uint ServiceSidTypeUnrestricted = 1;
    private const uint ScActionNone = 0;
    private const uint ScActionRestart = 1;
    private const int ErrorServiceAlreadyRunning = 1056;
    private const int ErrorServiceDoesNotExist = 1060;
    private const int ErrorServiceMarkedForDelete = 1072;
    private const uint MovefileDelayUntilReboot = 0x00000004;

    [StructLayout(LayoutKind.Sequential)]
    private struct ServiceStatusNative
    {
        public uint ServiceType;
        public uint CurrentState;
        public uint ControlsAccepted;
        public uint Win32ExitCode;
        public uint ServiceSpecificExitCode;
        public uint CheckPoint;
        public uint WaitHint;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct ServiceDescriptionNative
    {
        public IntPtr Description;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct ServiceSidInfoNative
    {
        public uint ServiceSidType;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct ScActionNative
    {
        public uint Type;
        public uint DelayMs;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct ServiceFailureActionsNative
    {
        public int ResetPeriodSec;
        public IntPtr RebootMsg;
        public IntPtr Command;
        public int ActionsCount;
        public IntPtr Actions;
    }

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr OpenSCManagerW(string? machineName, string? databaseName, uint desiredAccess);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr OpenServiceW(IntPtr scManager, string serviceName, uint desiredAccess);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr CreateServiceW(
        IntPtr scManager,
        string serviceName,
        string displayName,
        uint desiredAccess,
        uint serviceType,
        uint startType,
        uint errorControl,
        string binaryPathName,
        string? loadOrderGroup,
        IntPtr tagId,
        string? dependencies,
        string? serviceStartName,
        string? password);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool ChangeServiceConfigW(
        IntPtr service,
        uint serviceType,
        uint startType,
        uint errorControl,
        string binaryPathName,
        string? loadOrderGroup,
        IntPtr tagId,
        string? dependencies,
        string? serviceStartName,
        string? password,
        string displayName);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool ChangeServiceConfig2W(IntPtr service, uint infoLevel, ref ServiceDescriptionNative info);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool ChangeServiceConfig2W(IntPtr service, uint infoLevel, ref ServiceSidInfoNative info);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool ChangeServiceConfig2W(IntPtr service, uint infoLevel, ref ServiceFailureActionsNative info);

    [DllImport("advapi32.dll", SetLastError = true)]
    private static extern bool StartServiceW(IntPtr service, uint numServiceArgs, IntPtr serviceArgVectors);

    [DllImport("advapi32.dll", SetLastError = true)]
    private static extern bool ControlService(IntPtr service, uint control, out ServiceStatusNative status);

    [DllImport("advapi32.dll", SetLastError = true)]
    private static extern bool QueryServiceStatus(IntPtr service, out ServiceStatusNative status);

    [DllImport("advapi32.dll", SetLastError = true)]
    private static extern bool DeleteService(IntPtr service);

    [DllImport("advapi32.dll", SetLastError = true)]
    private static extern bool CloseServiceHandle(IntPtr handle);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool MoveFileExW(string existingFileName, string? newFileName, uint flags);

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);

    [ComImport]
    [Guid("00021401-0000-0000-C000-000000000046")]
    private class ShellLinkCom { }

    [ComImport]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    [Guid("000214F9-0000-0000-C000-000000000046")]
    private interface IShellLinkW
    {
        void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszFile, int cchMaxPath, IntPtr pfd, uint fFlags);
        void GetIDList(out IntPtr ppidl);
        void SetIDList(IntPtr pidl);
        void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszName, int cchMaxName);
        void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string pszName);
        void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszDir, int cchMaxPath);
        void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string pszDir);
        void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszArgs, int cchMaxPath);
        void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string pszArgs);
        void GetHotkey(out short pwHotkey);
        void SetHotkey(short wHotkey);
        void GetShowCmd(out int piShowCmd);
        void SetShowCmd(int iShowCmd);
        void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszIconPath, int cchIconPath, out int piIcon);
        void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string pszIconPath, int iIcon);
        void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string pszPathRel, uint dwReserved);
        void Resolve(IntPtr hwnd, uint fFlags);
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string pszFile);
    }

    [ComImport]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    [Guid("0000010b-0000-0000-C000-000000000046")]
    private interface IPersistFile
    {
        void GetClassID(out Guid pClassID);
        [PreserveSig] int IsDirty();
        void Load([MarshalAs(UnmanagedType.LPWStr)] string pszFileName, uint dwMode);
        void Save([MarshalAs(UnmanagedType.LPWStr)] string pszFileName, [MarshalAs(UnmanagedType.Bool)] bool fRemember);
        void SaveCompleted([MarshalAs(UnmanagedType.LPWStr)] string pszFileName);
        void GetCurFile([MarshalAs(UnmanagedType.LPWStr)] out string ppszFileName);
    }
}
