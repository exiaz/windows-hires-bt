using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;

namespace WindowsHiResBt.Setup;

public sealed class InstallEngine
{
    private const string EmbeddedPayloadName = "WindowsHiResBt.Setup.Payload.payload.zip";
    private static readonly string[] AppFiles = ["WindowsHiResBt.exe", "README.md", "THIRD_PARTY_NOTICES.txt"];

    public static Stream OpenPayloadStream(string? externalPayloadZip)
    {
        if (!string.IsNullOrWhiteSpace(externalPayloadZip))
        {
            return File.OpenRead(externalPayloadZip);
        }
        var asm = Assembly.GetExecutingAssembly();
        var stream = asm.GetManifestResourceStream(EmbeddedPayloadName);
        if (stream is not null) return stream;

        string sidecar = Path.Combine(AppContext.BaseDirectory, "payload.zip");
        if (File.Exists(sidecar))
        {
            return File.OpenRead(sidecar);
        }
        throw new FileNotFoundException("Embedded installer payload (payload.zip) was not found.");
    }

    public static PayloadManifest ReadManifest(string? externalPayloadZip)
    {
        using var stream = OpenPayloadStream(externalPayloadZip);
        using var zip = new ZipArchive(stream, ZipArchiveMode.Read);
        var entry = zip.GetEntry("payload-manifest.json")
            ?? throw new InvalidDataException("Installer payload is missing payload-manifest.json.");
        using var es = entry.Open();
        return JsonSerializer.Deserialize<PayloadManifest>(es)
            ?? throw new InvalidDataException("Installer payload manifest is invalid.");
    }

    public static PreflightReport RunPreflight(string? externalPayloadZip)
    {
        var existing = WindowsIntegration.ReadExistingInstall();
        bool sb = WindowsIntegration.ReadSecureBootEnabled();
        bool hvci = WindowsIntegration.ReadHvciEnabled();
        bool testSigning = false;
        int totalSinks = 0;
        int msSinks = 0;
        int customSinks = 0;
        string pkgVersion = "0.1.0";
        bool hasDriver = false;
        var existingMode = ServiceStartupMode.Simulation;
        bool existingCodec = false;

        try
        {
            if (existing.InstallDir is not null)
            {
                existingMode = ReadInstalledService(existing.InstallDir).Mode;
                existingCodec = ReadInstalledFiles(existing.InstallDir, false).Contains("whbt_svc.exe");
            }
        }
        catch
        {
            // Setup reports a damaged installation manifest when the upgrade starts.
        }

        try
        {
            var manifest = ReadManifest(externalPayloadZip);
            pkgVersion = manifest.Version;
            hasDriver = manifest.IncludesDriverPackage;
        }
        catch
        {
            // During uninstall-only runs or standalone inspection, manifest may not be needed.
        }

        // Probe with the bundled tool, including when a previous install is damaged.
        try
        {
            string? probeExe = null;
            string? tempProbeDir = Directory.CreateTempSubdirectory("whbt-preflight-").FullName;
            {
                using var stream = OpenPayloadStream(null);
                using var zip = new ZipArchive(stream, ZipArchiveMode.Read);
                var ctlEntry = zip.GetEntry("whbt_driver_ctl.exe");
                if (ctlEntry is not null)
                {
                    probeExe = Path.Combine(tempProbeDir, "whbt_driver_ctl.exe");
                    ctlEntry.ExtractToFile(probeExe, overwrite: true);
                }
            }

            if (probeExe is not null && File.Exists(probeExe))
            {
                var (exitCode, stdout, _) = RunTool(probeExe, "status", timeoutMs: 8000);
                if (exitCode == 0)
                {
                    foreach (string rawLine in stdout.Split('\n', StringSplitOptions.RemoveEmptyEntries))
                    {
                        string line = rawLine.Trim();
                        if (line.StartsWith("secure_boot=", StringComparison.Ordinal)) sb = line.EndsWith("=1", StringComparison.Ordinal);
                        else if (line.StartsWith("test_signing=", StringComparison.Ordinal)) testSigning = line.EndsWith("=1", StringComparison.Ordinal);
                        else if (line.StartsWith("hvci=", StringComparison.Ordinal)) hvci = line.EndsWith("=1", StringComparison.Ordinal);
                        else if (line.StartsWith("a2dp_sinks_total=", StringComparison.Ordinal)) _ = int.TryParse(line["a2dp_sinks_total=".Length..], out totalSinks);
                        else if (line.StartsWith("a2dp_sinks_microsoft=", StringComparison.Ordinal)) _ = int.TryParse(line["a2dp_sinks_microsoft=".Length..], out msSinks);
                        else if (line.StartsWith("a2dp_sinks_custom=", StringComparison.Ordinal)) _ = int.TryParse(line["a2dp_sinks_custom=".Length..], out customSinks);
                    }
                }
            }

            if (tempProbeDir is not null && Directory.Exists(tempProbeDir))
            {
                try
                {
                    File.Delete(Path.Combine(tempProbeDir, "whbt_driver_ctl.exe"));
                    Directory.Delete(tempProbeDir);
                }
                catch { }
            }
        }
        catch
        {
            // Keep registry-detected defaults if read-only probe is unavailable.
        }

        var osVer = Environment.OSVersion.Version;
        bool isWin11 = osVer.Major >= 10 && osVer.Build >= 22000;
        return new PreflightReport
        {
            IsAdministrator = WindowsIntegration.IsCurrentProcessAdministrator(),
            IsWindows11OrLater = isWin11,
            OsVersionLabel = $"Windows {(isWin11 ? "11" : "10")} x64 (build {osVer.Build})",
            SecureBootEnabled = sb,
            HvciEnabled = hvci,
            TestSigningEnabled = testSigning,
            AlreadyInstalled = existing.Installed,
            ExistingInstallDir = existing.InstallDir,
            ExistingVersion = existing.Version,
            ExistingServiceMode = existingMode,
            ExistingCodec = existingCodec,
            ExistingAutoStart = !existing.Installed || WindowsIntegration.IsAutoStartEnabled(),
            ExistingShortcuts = !existing.Installed || WindowsIntegration.HasStartMenuShortcuts(),
            DetectedA2dpSinks = totalSinks,
            MicrosoftInboxSinks = msSinks,
            CustomDriverSinks = customSinks,
            DriverPackageAvailable = hasDriver,
            PackageVersion = pkgVersion,
        };
    }

    private static (ServiceStartupMode Mode, bool Registered) ReadInstalledService(string installDir)
    {
        using var document = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(installDir, "install-manifest.json")));
        var root = document.RootElement;
        // Versions before 0.1.4 did not save this choice. Register the service then, so that a repair restores it.
        return (Enum.Parse<ServiceStartupMode>(root.GetProperty("serviceMode").GetString()!),
            !root.TryGetProperty("registerService", out var registered) || registered.GetBoolean());
    }

    private static HashSet<string> ReadInstalledFiles(string installDir, bool sandbox)
    {
        using var document = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(installDir, "install-manifest.json")));
        var root = document.RootElement;
        if (root.GetProperty("product").GetString() is not (WindowsIntegration.ProductName or WindowsIntegration.LegacyProductName) ||
            root.GetProperty("sandbox").GetBoolean() != sandbox ||
            !string.Equals(Path.TrimEndingDirectorySeparator(root.GetProperty("installDir").GetString()!),
                Path.TrimEndingDirectorySeparator(installDir), StringComparison.OrdinalIgnoreCase))
        {
            throw new InvalidDataException("The installation manifest does not match this folder or setup mode.");
        }

        // The installed manifest cannot authorize deletion of files outside the packaged file list.
        var packaged = ReadManifest(null).Files.Select(f => f.Path).ToHashSet(StringComparer.OrdinalIgnoreCase);
        var files = root.GetProperty("files").EnumerateArray().Select(f => f.GetString()!)
            .ToHashSet(StringComparer.OrdinalIgnoreCase);
        // Legacy manifests always include the recovery tools, even with /no-service.
        bool codec = !root.TryGetProperty("codecAddon", out var addon) || addon.GetBoolean();
        bool valid = codec
            ? files.Contains("whbt_svc.exe") && files.Contains("whbt_driver_ctl.exe") && files.Contains("WindowsHiResBt.exe")
            : files.SetEquals(AppFiles) && !root.GetProperty("registerService").GetBoolean()
              && !File.Exists(Path.Combine(installDir, "whbt_svc.exe")) && !File.Exists(Path.Combine(installDir, "whbt_driver_ctl.exe"));
        if (!files.IsSubsetOf(packaged) || !valid)
            throw new InvalidDataException("The installation manifest is incomplete or contains unknown files.");
        foreach (string file in files)
        {
            string? folder = Path.GetDirectoryName(file);
            if ((!string.IsNullOrEmpty(folder) && !string.Equals(folder, "driver", StringComparison.OrdinalIgnoreCase))
                || Path.IsPathRooted(file) || file.Contains(':'))
                throw new InvalidDataException($"Unsafe installation path: {file}");
        }
        return files;
    }

    private static void CheckDirectories(string installDir, string programData)
    {
        foreach (var path in new[] { installDir, Path.Combine(installDir, "driver"), programData })
        {
            if (Directory.Exists(path) && File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint))
                throw new IOException($"Setup cannot use a linked directory: {path}");
        }
    }

    public static InstallResult ExecuteInstall(
        SetupOptions options,
        Action<int, string> progress,
        Action<string> log)
    {
        if (!options.Sandbox && !WindowsIntegration.IsCurrentProcessAdministrator())
        {
            return new InstallResult
            {
                Success = false,
                Summary = "Administrator privileges are required for standard installation.",
            };
        }

        string installDir = Path.GetFullPath(options.InstallDir);
        string programData = options.Sandbox
            ? Path.Combine(installDir, "_sandbox_data")
            : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData), "WindowsHiResBT");
        string baselinePath = Path.Combine(programData, "baseline-preinstall.tsv");
        string stage = Path.Combine(installDir, ".whbt-" + Guid.NewGuid().ToString("N"));
        var undo = new Stack<Action>();
        bool keepBackup = false;
        bool staged = false;

        try
        {
            progress(5, "Verifying installer payload integrity...");
            log($"Target directory: {installDir}");
            log(options.Sandbox
                ? "Mode: Isolated sandbox (no Windows Services, registry, or Driver Store changes)."
                : "Mode: Standard Windows installation.");

            var manifest = ReadManifest(null);
            // An external archive must match the file hashes embedded in this Setup.
            var supplied = options.ExternalPayloadZip is null ? manifest : ReadManifest(options.ExternalPayloadZip);
            var packaged = manifest.Files.Select(f => f.Path).ToHashSet(StringComparer.OrdinalIgnoreCase);
            if (supplied.Product != WindowsIntegration.ProductName || supplied.Architecture != "x64" ||
                supplied.Files.Count != packaged.Count || !packaged.SetEquals(supplied.Files.Select(f => f.Path)))
                throw new InvalidDataException("The payload does not match this installer.");
            log($"Package: {manifest.Product} v{manifest.Version} ({manifest.Architecture}), {manifest.Files.Count} file(s).");

            CheckDirectories(installDir, programData);
            string installMetaPath = Path.Combine(installDir, "install-manifest.json");
            var owned = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var (previousMode, previousRegistered) = (ServiceStartupMode.Simulation, true);
            if (File.Exists(installMetaPath))
            {
                owned = ReadInstalledFiles(installDir, options.Sandbox);
                owned.Add("Uninstall.exe");
                owned.Add("install-manifest.json");
                (previousMode, previousRegistered) = ReadInstalledService(installDir);
            }
            else if (Directory.Exists(installDir) && Directory.EnumerateFileSystemEntries(installDir)
                         .Any(path => !options.Sandbox || !string.Equals(path, programData, StringComparison.OrdinalIgnoreCase)))
            {
                throw new IOException("Choose an empty folder or an existing Windows Audio Control installation.");
            }
            ServiceStartupMode serviceMode = options.ServiceMode ?? previousMode;
            bool hadCodec = owned.Contains("whbt_svc.exe");
            bool codecAddon = hadCodec || options.InstallCodec;
            bool registerService = codecAddon && (options.RegisterService ?? (!hadCodec || previousRegistered));
            if (!codecAddon)
            {
                manifest.Files.RemoveAll(f => !AppFiles.Contains(f.Path));
                packaged.IntersectWith(AppFiles);
                if (!packaged.SetEquals(AppFiles)) throw new InvalidDataException("Incomplete application package.");
            }
            log(codecAddon ? $"Codec add-on: {serviceMode}." : "Application only. No codec service, tools or driver.");
            bool shortcuts = options.CreateStartMenuShortcuts ?? (owned.Count == 0 || WindowsIntegration.HasStartMenuShortcuts());
            bool autoStart = options.AutoStartTray ?? (owned.Count == 0 || WindowsIntegration.IsAutoStartEnabled());

            progress(20, "Extracting and verifying selected files...");
            Directory.CreateDirectory(stage);
            staged = true;
            long totalBytes = ExtractAndVerifyPayload(options.ExternalPayloadZip, manifest, stage, log);
            string uninstallDest = Path.Combine(stage, "Uninstall.exe");
            File.Copy(Environment.ProcessPath ?? throw new IOException("Cannot locate Setup."), uninstallDest);
            totalBytes += new FileInfo(uninstallDest).Length;
            if (codecAddon) Directory.CreateDirectory(programData);

            // Capture read-only Bluetooth A2DP baseline before any optional actions.
            if (codecAddon) progress(42, "Saving read-only Bluetooth A2DP baseline...");
            string pnpProbe = Path.Combine(stage, "pnp_probe.exe");
            string? savedBaseline = null;
            if (codecAddon && File.Exists(baselinePath))
            {
                savedBaseline = baselinePath;
                log("Kept the original pre-install Bluetooth baseline.");
            }
            else if (File.Exists(pnpProbe))
            {
                var (rc, stdout, stderr) = RunTool(pnpProbe, $"--save-baseline \"{baselinePath}\"", timeoutMs: 10000);
                if (rc == 0 && File.Exists(baselinePath))
                {
                    savedBaseline = baselinePath;
                    log($"Saved read-only Bluetooth baseline: {baselinePath}");
                }
                else
                {
                    log($"Baseline probe warning (exit {rc}): {(stderr + stdout).Trim()}");
                }
            }

            // Save install manifest metadata.
            var installMeta = new
            {
                product = manifest.Product,
                version = manifest.Version,
                installedUtc = DateTime.UtcNow.ToString("O"),
                installDir,
                sandbox = options.Sandbox,
                serviceMode = serviceMode.ToString(),
                registerService,
                codecAddon,
                baselinePath = savedBaseline,
                files = manifest.Files.Select(f => f.Path).ToArray(),
            };
            File.WriteAllText(Path.Combine(stage, "install-manifest.json"),
                JsonSerializer.Serialize(installMeta, new JsonSerializerOptions { WriteIndented = true }));

            progress(56, "Preparing to replace installed files...");
            bool? previousService = null;
            string svcExe = Path.Combine(installDir, "whbt_svc.exe");
            if (!options.Sandbox)
            {
                var existing = WindowsIntegration.ReadExistingInstall();
                if (existing.Installed && (!File.Exists(installMetaPath) ||
                    !string.Equals(Path.TrimEndingDirectorySeparator(Path.GetFullPath(existing.InstallDir!)),
                                   Path.TrimEndingDirectorySeparator(installDir), StringComparison.OrdinalIgnoreCase)))
                    throw new IOException("Use the existing installation folder for an upgrade.");
                WindowsIntegration.StopRunningTrayProcesses(installDir);
                if (codecAddon) previousService = WindowsIntegration.StopWindowsService(log, recoverOnTimeout: true);
                if (previousService is bool wasRunning)
                    undo.Push(() => WindowsIntegration.InstallAndStartWindowsService(svcExe, previousMode, log, wasRunning));
            }

            foreach (string name in packaged.Append("Uninstall.exe").Append("install-manifest.json"))
            {
                string dest = Path.Combine(installDir, name);
                string backup = Path.Combine(stage, "previous", name);
                string parent = Path.GetDirectoryName(dest)!;
                if (!Directory.Exists(parent))
                {
                    Directory.CreateDirectory(parent);
                    undo.Push(() => DeleteIfEmpty(parent));
                }
                if (File.Exists(dest))
                {
                    if (!owned.Contains(name)) throw new IOException($"Setup does not own {name}.");
                    Directory.CreateDirectory(Path.GetDirectoryName(backup)!);
                    File.Move(dest, backup);
                    undo.Push(() => File.Move(backup, dest, overwrite: true));
                }
                File.Move(Path.Combine(stage, name), dest);
                undo.Push(() => File.Delete(dest));
            }

            bool serviceRunning = false;
            if (!options.Sandbox)
            {
                if (registerService)
                {
                    progress(72, "Registering and starting the audio service...");
                    undo.Push(() => WindowsIntegration.StopWindowsService(log, delete: previousService is null));
                    WindowsIntegration.InstallAndStartWindowsService(svcExe, serviceMode, log);

                    // Verify service responds on local Named Pipe IPC.
                    string ctlExe = Path.Combine(installDir, "whbt_ctl.exe");
                    if (File.Exists(ctlExe))
                    {
                        var (pingRc, pingOut, pingErr) = RunTool(ctlExe, "ping", timeoutMs: 6000);
                        if (pingRc == 0)
                        {
                            serviceRunning = true;
                            log($"Service IPC verified: {pingOut.Trim()}");
                        }
                        else
                        {
                            throw new IOException($"Service IPC ping returned {pingRc}: {(pingErr + pingOut).Trim()}");
                        }
                    }
                    else
                    {
                        throw new FileNotFoundException("Cannot verify service IPC.", ctlExe);
                    }
                }

                undo.Push(WindowsIntegration.CaptureShellRegistration());
                if (shortcuts)
                {
                    progress(84, "Creating Start Menu shortcuts...");
                    WindowsIntegration.CreateStartMenuShortcuts(installDir, codecAddon);
                    log("Created Start Menu shortcuts.");
                }
                else
                {
                    WindowsIntegration.RemoveStartMenuShortcuts();
                    log("Start Menu shortcuts left out.");
                }

                WindowsIntegration.SetAutoStart(autoStart, installDir);
                log(autoStart ? "Enabled launch at Windows sign-in." : "Launch at Windows sign-in left disabled.");

                progress(90, "Registering in Windows Installed Apps...");
                WindowsIntegration.WriteUninstallRegistration(installDir, manifest.Version, totalBytes);
                log("Registered Windows Audio Control in Installed Apps (Add/Remove Programs).");
                if (!registerService)
                {
                    if (previousService.HasValue) WindowsIntegration.StopWindowsService(log, delete: true);
                    log("Windows service left out.");
                }
                undo.Clear();

                // The app works without this session and then shows an unknown codec.
                try
                {
                    CodecSession.Register();
                    log("Registered the Bluetooth codec reader.");
                }
                catch (Exception ex)
                {
                    log($"Could not register the Bluetooth codec reader: {ex.Message}");
                }

                if (options.StageDriverPackage)
                {
                    progress(95, "Checking optional Driver Store staging (guarded)...");
                    string driverCtl = Path.Combine(installDir, "whbt_driver_ctl.exe");
                    string infPath = Path.Combine(installDir, "driver", "WhbtBth.inf");
                    if (File.Exists(driverCtl) && File.Exists(infPath))
                    {
                        var (rc, stdout, stderr) = RunTool(driverCtl, $"stage-driver --inf \"{infPath}\"", timeoutMs: 15000);
                        if (rc == 0)
                        {
                            log(stdout.Trim());
                        }
                        else
                        {
                            log($"Optional Driver Store staging did not complete (exit {rc}): {(stderr + stdout).Trim()}");
                        }
                    }
                }
            }

            progress(100, "Installation complete.");
            log("Windows Audio Control installed cleanly. Existing Bluetooth drivers were NOT modified.");
            return new InstallResult
            {
                Success = true,
                Summary = options.Sandbox
                    ? $"Sandbox installation verified in {installDir} ({manifest.Files.Count} SHA-256 verified files)."
                    : $"Windows Audio Control v{manifest.Version} installed cleanly to {installDir}.",
                BaselinePath = savedBaseline,
                ServiceRunning = serviceRunning,
            };
        }
        catch (Exception ex)
        {
            log($"ERROR: {ex.Message}");
            while (undo.TryPop(out var restore))
            {
                try { restore(); }
                catch (Exception failure)
                {
                    keepBackup = true;
                    log($"Rollback failed: {failure.Message}. Backup folder: {stage}");
                }
            }
            return new InstallResult
            {
                Success = false,
                Summary = keepBackup ? $"Recovery required. Keep the backup at {stage}. {ex.Message}"
                    : $"Installation failed: {ex.Message}",
            };
        }
        finally
        {
            if (staged && !keepBackup)
            {
                try { Directory.Delete(stage, recursive: true); }
                catch (Exception cleanup) { log($"Could not remove staging folder: {cleanup.Message}"); }
            }
        }
    }

    public static InstallResult ExecuteUninstall(
        SetupOptions options,
        Action<int, string> progress,
        Action<string> log)
    {
        if (!options.Sandbox && !WindowsIntegration.IsCurrentProcessAdministrator())
        {
            return new InstallResult
            {
                Success = false,
                Summary = "Administrator privileges are required to uninstall Windows Audio Control.",
            };
        }

        string installDir = Path.GetFullPath(options.InstallDir);
        if (!options.Sandbox)
        {
            var existing = WindowsIntegration.ReadExistingInstall();
            if (!string.IsNullOrWhiteSpace(existing.InstallDir))
            {
                installDir = Path.GetFullPath(existing.InstallDir);
            }
        }

        string programData = options.Sandbox
            ? Path.Combine(installDir, "_sandbox_data")
            : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData), "WindowsHiResBT");

        bool rebootRecommended = false;
        try
        {
            log($"Uninstalling Windows Audio Control from: {installDir}");
            CheckDirectories(installDir, programData);
            var files = ReadInstalledFiles(installDir, options.Sandbox);

            bool codecAddon = files.Contains("whbt_driver_ctl.exe");
            if (!options.Sandbox) WindowsIntegration.StopRunningTrayProcesses(installDir);
            if (!options.Sandbox && codecAddon)
            {
                progress(15, "Closing the tray and stopping the audio service...");
                string driverCtl = Path.Combine(installDir, "whbt_driver_ctl.exe");
                if (!File.Exists(driverCtl))
                    throw new FileNotFoundException("Repair the installation before removing the driver recovery tool.", driverCtl);
                bool restart = WindowsIntegration.StopWindowsService(log, recoverOnTimeout: true) == true;
                try
                {
                    progress(35, "Verifying and restoring Bluetooth A2DP drivers...");
                    var (rc, stdout, stderr) = RunTool(driverCtl, "restore-all --remove-package", timeoutMs: 25000);
                    if (rc == -1)
                    {
                        // Do not reopen a device while the PnP helper may still be modifying it.
                        restart = false;
                        throw new TimeoutException(stderr + " Check the service after recovery finishes.");
                    }
                    string msg = (stdout + " " + stderr).Trim();
                    if (!string.IsNullOrWhiteSpace(msg)) log(msg);
                    if (rc != 0 || File.Exists(Path.Combine(programData, "driver-transactions.tsv")))
                        throw new InvalidOperationException("Driver recovery is incomplete. Setup kept the recovery tools and data.");
                }
                catch
                {
                    if (restart) WindowsIntegration.RestartExistingService(log);
                    throw;
                }
            }

            progress(75, "Removing installed application files...");
            string? selfPath = Environment.ProcessPath is not null ? Path.GetFullPath(Environment.ProcessPath) : null;
            if (options.Sandbox) files.Add("whbt-setup-last.log");
            void RemoveOnRestart(string full)
            {
                // Windows can rename a running program but cannot delete it. Move it out of the folder on the same
                // volume, so that a new installation can use the folder at once and the restart does not delete its files.
                string parent = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(installDir)) ?? installDir;
                string moved = Path.Combine(parent, $".whbt-{Guid.NewGuid():N}.removed");
                try { File.Move(full, moved); }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { moved = full; }
                WindowsIntegration.ScheduleDeleteOnReboot(moved);
                rebootRecommended = true;
                log($"Scheduled {Path.GetFileName(full)} for automatic removal on next restart: {moved}");
            }
            void RemoveInstalledFile(string file)
            {
                string full = Path.GetFullPath(Path.Combine(installDir, file));
                if (!File.Exists(full)) return;
                if (string.Equals(full, selfPath, StringComparison.OrdinalIgnoreCase))
                {
                    if (!options.Sandbox) RemoveOnRestart(full);
                    return;
                }

                try
                {
                    File.Delete(full);
                }
                catch (Exception ex) when (!options.Sandbox && ex is IOException or UnauthorizedAccessException)
                {
                    RemoveOnRestart(full);
                }
            }
            files.Remove("whbt_driver_ctl.exe");
            foreach (string file in files) RemoveInstalledFile(file);

            if (codecAddon && options.RemoveUserDataOnUninstall && Directory.Exists(programData))
            {
                progress(90, "Removing saved preferences and baseline data...");
                File.Delete(Path.Combine(programData, "prefs.cfg"));
                File.Delete(Path.Combine(programData, "baseline-preinstall.tsv"));
                DeleteIfEmpty(programData);
            }

            if (files.Any(f => f.StartsWith("driver/", StringComparison.OrdinalIgnoreCase)))
                DeleteIfEmpty(Path.Combine(installDir, "driver"));
            if (!options.Sandbox)
            {
                progress(95, "Removing startup registration and shortcuts...");
                if (codecAddon) WindowsIntegration.StopWindowsService(log, delete: true);
                CodecSession.Remove();
                WindowsIntegration.SetAutoStart(false, installDir);
                WindowsIntegration.RemoveStartMenuShortcuts();
            }
            if (codecAddon) RemoveInstalledFile("whbt_driver_ctl.exe");
            RemoveInstalledFile("Uninstall.exe");
            RemoveInstalledFile("install-manifest.json");
            if (!options.Sandbox) WindowsIntegration.RemoveUninstallRegistration();
            DeleteIfEmpty(installDir);
            if (rebootRecommended && Directory.Exists(installDir))
                WindowsIntegration.ScheduleDeleteOnReboot(installDir);

            progress(100, "Uninstall complete.");
            log("Windows Audio Control has been removed cleanly.");
            return new InstallResult
            {
                Success = true,
                Summary = "Windows Audio Control was uninstalled cleanly.",
                RebootRecommended = rebootRecommended,
            };
        }
        catch (Exception ex)
        {
            log($"ERROR: {ex.Message}");
            return new InstallResult
            {
                Success = false,
                Summary = $"Uninstall failed: {ex.Message}",
            };
        }
    }

    private static void DeleteIfEmpty(string directory)
    {
        if (Directory.Exists(directory) && !Directory.EnumerateFileSystemEntries(directory).Any())
            Directory.Delete(directory);
    }

    private static long ExtractAndVerifyPayload(
        string? externalPayloadZip,
        PayloadManifest manifest,
        string installDir,
        Action<string> log)
    {
        long totalBytes = 0;
        string fullRoot = Path.GetFullPath(installDir);
        if (!fullRoot.EndsWith(Path.DirectorySeparatorChar))
        {
            fullRoot += Path.DirectorySeparatorChar;
        }

        using var stream = OpenPayloadStream(externalPayloadZip);
        using var zip = new ZipArchive(stream, ZipArchiveMode.Read);

        foreach (var fileEntry in manifest.Files)
        {
            string normalizedRel = fileEntry.Path.Replace('/', Path.DirectorySeparatorChar);
            string destFull = Path.GetFullPath(Path.Combine(installDir, normalizedRel));
            if (!destFull.StartsWith(fullRoot, StringComparison.OrdinalIgnoreCase))
            {
                throw new InvalidDataException($"Refusing unsafe payload path: {fileEntry.Path}");
            }

            var zipEntry = zip.GetEntry(fileEntry.Path)
                ?? zip.GetEntry(fileEntry.Path.Replace('/', '\\'))
                ?? zip.Entries.FirstOrDefault(e =>
                    string.Equals(e.FullName.Replace('\\', '/'), fileEntry.Path.Replace('\\', '/'), StringComparison.OrdinalIgnoreCase))
                ?? throw new InvalidDataException($"Payload archive is missing declared file: {fileEntry.Path}");

            string? parentDir = Path.GetDirectoryName(destFull);
            if (!string.IsNullOrEmpty(parentDir)) Directory.CreateDirectory(parentDir);

            string tempDest = destFull + ".whbt_tmp";
            using (var src = zipEntry.Open())
            using (var dst = File.Create(tempDest))
            {
                src.CopyTo(dst);
            }

            string actualHash = ComputeSha256Hex(tempDest);
            if (!string.Equals(actualHash, fileEntry.Sha256, StringComparison.OrdinalIgnoreCase))
            {
                File.Delete(tempDest);
                throw new InvalidDataException(
                    $"SHA-256 verification failed for {fileEntry.Path} (expected {fileEntry.Sha256}, got {actualHash}).");
            }

            File.Move(tempDest, destFull, overwrite: true);
            long len = new FileInfo(destFull).Length;
            totalBytes += len;
            log($"Verified & extracted {fileEntry.Path} ({len:N0} B)");
        }

        return totalBytes;
    }

    private static string ComputeSha256Hex(string filePath)
    {
        using var sha = SHA256.Create();
        using var fs = File.OpenRead(filePath);
        byte[] hash = sha.ComputeHash(fs);
        return Convert.ToHexString(hash).ToLowerInvariant();
    }

    private static (int ExitCode, string StdOut, string StdErr) RunTool(string exePath, string arguments, int timeoutMs)
    {
        var psi = new ProcessStartInfo(exePath, arguments)
        {
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            CreateNoWindow = true,
            WorkingDirectory = Path.GetDirectoryName(exePath) ?? string.Empty,
        };
        using var proc = Process.Start(psi)
            ?? throw new InvalidOperationException($"Failed launching {Path.GetFileName(exePath)}");
        var stdout = proc.StandardOutput.ReadToEndAsync();
        var stderr = proc.StandardError.ReadToEndAsync();
        var completion = Task.WhenAll(proc.WaitForExitAsync(), stdout, stderr);
        if (!completion.Wait(timeoutMs))
        {
            // A PnP transaction must finish even if the wizard stops waiting.
            if (arguments.StartsWith("restore-all", StringComparison.Ordinal) ||
                arguments.StartsWith("stage-driver", StringComparison.Ordinal))
                return (-1, "", "Driver operation timed out and may still be running. Check driver status before retrying.");
            if (!proc.HasExited) proc.Kill();
            return (-1, "", "Process timed out.");
        }
        return (proc.ExitCode, stdout.Result, stderr.Result);
    }
}
