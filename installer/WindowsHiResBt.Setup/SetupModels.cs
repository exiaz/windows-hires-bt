using System.IO;
using System.Text.Json.Serialization;

namespace WindowsHiResBt.Setup;

public enum SetupAction
{
    Interactive,
    Install,
    Uninstall,
}

public enum ServiceStartupMode
{
    Simulation,
    Live,
}

public sealed class SetupOptions
{
    public SetupAction Action { get; set; } = SetupAction.Interactive;
    public bool Quiet { get; set; }
    public bool Confirmed { get; set; }
    public bool Sandbox { get; set; }
    public string InstallDir { get; set; } = DefaultInstallDir;
    // Null keeps the mode of an existing installation. A new installation then uses Simulation.
    public ServiceStartupMode? ServiceMode { get; set; }
    // Null keeps the choice of an existing installation. A new installation then has all three.
    public bool? RegisterService { get; set; }
    public bool? CreateStartMenuShortcuts { get; set; }
    public bool? AutoStartTray { get; set; }
    public bool StageDriverPackage { get; set; }
    public bool RemoveUserDataOnUninstall { get; set; }
    public bool LaunchAfterInstall { get; set; } = true;
    public string? ExternalPayloadZip { get; set; }

    // An upgrade must use the folder of the existing installation, which can have the earlier product name.
    public static string DefaultInstallDir => WindowsIntegration.ReadExistingInstall() is (true, { } existing, _)
        ? existing
        : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "Windows Audio Control");

    public static SetupOptions ParseArgs(string[] args)
    {
        var opts = new SetupOptions();
        for (int i = 0; i < args.Length; i++)
        {
            string a = args[i].Trim();
            string lower = a.ToLowerInvariant();
            if (lower is "/install" or "--install")
            {
                opts.Action = SetupAction.Install;
            }
            else if (lower is "/uninstall" or "--uninstall")
            {
                opts.Action = SetupAction.Uninstall;
            }
            else if (lower is "/quiet" or "--quiet" or "/s")
            {
                opts.Quiet = true;
            }
            else if (lower is "/confirmed" or "--confirmed")
            {
                opts.Confirmed = true;
            }
            else if (lower is "/sandbox" or "--sandbox")
            {
                opts.Sandbox = true;
                opts.RegisterService = false;
                opts.CreateStartMenuShortcuts = false;
                opts.AutoStartTray = false;
                opts.StageDriverPackage = false;
                opts.LaunchAfterInstall = false;
            }
            else if (lower is "/no-service" or "--no-service")
            {
                opts.RegisterService = false;
            }
            else if (lower.StartsWith("/service=", StringComparison.Ordinal))
            {
                opts.RegisterService = lower.EndsWith("=1", StringComparison.Ordinal) || lower.EndsWith("=true", StringComparison.Ordinal);
            }
            else if (lower is "/stage-driver" or "--stage-driver")
            {
                opts.StageDriverPackage = true;
            }
            else if (lower is "/remove-data" or "--remove-data")
            {
                opts.RemoveUserDataOnUninstall = true;
            }
            else if (lower is "/no-launch" or "--no-launch")
            {
                opts.LaunchAfterInstall = false;
            }
            else if (lower.StartsWith("/dir=", StringComparison.Ordinal) || lower.StartsWith("--dir=", StringComparison.Ordinal))
            {
                int eq = a.IndexOf('=');
                string val = a[(eq + 1)..].Trim('"');
                if (!string.IsNullOrWhiteSpace(val)) opts.InstallDir = val;
            }
            else if (lower.StartsWith("/mode=", StringComparison.Ordinal) || lower.StartsWith("--mode=", StringComparison.Ordinal))
            {
                int eq = a.IndexOf('=');
                string val = a[(eq + 1)..].Trim().ToLowerInvariant();
                opts.ServiceMode = val == "live" ? ServiceStartupMode.Live : ServiceStartupMode.Simulation;
            }
            else if (lower.StartsWith("/autostart=", StringComparison.Ordinal))
            {
                opts.AutoStartTray = lower.EndsWith("=1", StringComparison.Ordinal) || lower.EndsWith("=true", StringComparison.Ordinal);
            }
            else if (lower.StartsWith("/shortcuts=", StringComparison.Ordinal))
            {
                opts.CreateStartMenuShortcuts = lower.EndsWith("=1", StringComparison.Ordinal) || lower.EndsWith("=true", StringComparison.Ordinal);
            }
            else if (lower.StartsWith("/payload=", StringComparison.Ordinal))
            {
                int eq = a.IndexOf('=');
                opts.ExternalPayloadZip = a[(eq + 1)..].Trim('"');
            }
        }
        return opts;
    }

    public string ToElevationArguments(SetupAction targetAction)
    {
        var parts = new List<string>
        {
            targetAction == SetupAction.Uninstall ? "/uninstall" : "/install",
            $"/dir=\"{InstallDir}\"",
        };
        if (ServiceMode is { } mode) parts.Add($"/mode={(mode == ServiceStartupMode.Live ? "live" : "sim")}");
        if (CreateStartMenuShortcuts is { } shortcuts) parts.Add($"/shortcuts={(shortcuts ? "1" : "0")}");
        if (AutoStartTray is { } autoStart) parts.Add($"/autostart={(autoStart ? "1" : "0")}");
        if (RegisterService is { } service) parts.Add($"/service={(service ? "1" : "0")}");
        if (StageDriverPackage) parts.Add("/stage-driver");
        if (RemoveUserDataOnUninstall) parts.Add("/remove-data");
        if (!LaunchAfterInstall) parts.Add("/no-launch");
        if (Quiet) parts.Add("/quiet");
        parts.Add("/confirmed");
        if (!string.IsNullOrWhiteSpace(ExternalPayloadZip)) parts.Add($"/payload=\"{ExternalPayloadZip}\"");
        return string.Join(' ', parts);
    }
}

public sealed class PayloadManifest
{
    [JsonPropertyName("product")]
    public string Product { get; set; } = "Windows Audio Control";

    [JsonPropertyName("version")]
    public string Version { get; set; } = "0.1.0";

    [JsonPropertyName("architecture")]
    public string Architecture { get; set; } = "x64";

    [JsonPropertyName("builtUtc")]
    public string BuiltUtc { get; set; } = string.Empty;

    [JsonPropertyName("includesDriverPackage")]
    public bool IncludesDriverPackage { get; set; }

    [JsonPropertyName("files")]
    public List<PayloadFileEntry> Files { get; set; } = [];
}

public sealed class PayloadFileEntry
{
    [JsonPropertyName("path")]
    public string Path { get; set; } = string.Empty;

    [JsonPropertyName("sha256")]
    public string Sha256 { get; set; } = string.Empty;

    [JsonPropertyName("size")]
    public long Size { get; set; }
}

public sealed class PreflightReport
{
    public bool IsAdministrator { get; init; }
    public bool IsWindows11OrLater { get; init; }
    public string OsVersionLabel { get; init; } = string.Empty;
    public bool SecureBootEnabled { get; init; }
    public bool HvciEnabled { get; init; }
    public bool TestSigningEnabled { get; init; }
    public bool AlreadyInstalled { get; init; }
    public string? ExistingInstallDir { get; init; }
    public string? ExistingVersion { get; init; }
    public ServiceStartupMode ExistingServiceMode { get; init; }
    public bool ExistingAutoStart { get; init; }
    public bool ExistingShortcuts { get; init; }
    public int DetectedA2dpSinks { get; init; }
    public int MicrosoftInboxSinks { get; init; }
    public int CustomDriverSinks { get; init; }
    public bool DriverPackageAvailable { get; init; }
    public string PackageVersion { get; init; } = "0.1.0";

    public bool CanStageLabDriver => DriverPackageAvailable && !SecureBootEnabled && TestSigningEnabled;
}

public sealed class InstallResult
{
    public bool Success { get; init; }
    public string Summary { get; init; } = string.Empty;
    public string? BaselinePath { get; init; }
    public bool ServiceRunning { get; init; }
    public bool RebootRecommended { get; init; }
}
