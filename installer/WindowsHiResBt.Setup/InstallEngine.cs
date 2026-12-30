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

        // Probe read-only driver/system status using installed or temporary whbt_driver_ctl.exe.
        try
        {
            string? probeExe = existing.InstallDir is not null
                ? Path.Combine(existing.InstallDir, "whbt_driver_ctl.exe")
                : null;
            string? tempProbeDir = null;
            if (probeExe is null || !File.Exists(probeExe))
            {
                tempProbeDir = Directory.CreateTempSubdirectory("whbt-preflight-").FullName;
                using var stream = OpenPayloadStream(externalPayloadZip);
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
            DetectedA2dpSinks = totalSinks,
            MicrosoftInboxSinks = msSinks,
            CustomDriverSinks = customSinks,
            DriverPackageAvailable = hasDriver,
            PackageVersion = pkgVersion,
        };
    }

    private static HashSet<string> ReadInstalledFiles(string installDir, bool sandbox)
    {
        using var document = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(installDir, "install-manifest.json")));
        var root = document.RootElement;
        if (root.GetProperty("product").GetString() != WindowsIntegration.ProductName ||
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
        if (!files.IsSubsetOf(packaged) || !files.Contains("whbt_svc.exe") || !files.Contains("whbt_driver_ctl.exe"))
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

        try
        {
            progress(5, "Verifying installer payload integrity...");
            log($"Target directory: {installDir}");
            log(options.Sandbox
                ? "Mode: Isolated sandbox (no Windows Services, registry, or Driver Store changes)."
                : $"Mode: Standard Windows installation (Service mode: {options.ServiceMode}).");

            var manifest = ReadManifest(options.ExternalPayloadZip);
            log($"Package: {manifest.Product} v{manifest.Version} ({manifest.Architecture}), {manifest.Files.Count} verified file(s).");

            CheckDirectories(installDir, programData);
            string installMetaPath = Path.Combine(installDir, "install-manifest.json");
            if (File.Exists(installMetaPath))
            {
                ReadInstalledFiles(installDir, options.Sandbox);
            }
            else if (Directory.Exists(installDir) && Directory.EnumerateFileSystemEntries(installDir)
                         .Any(path => !options.Sandbox || !string.Equals(path, programData, StringComparison.OrdinalIgnoreCase)))
            {
                throw new IOException("Choose an empty folder or an existing Windows Hi-res BT installation.");
            }

            if (!options.Sandbox)
            {
                progress(15, "Stopping existing tray application and service (if running)...");
                WindowsIntegration.StopRunningTrayProcesses(installDir);
                try
                {
                    WindowsIntegration.StopAndDeleteWindowsService(log);
                }
                catch (Exception ex)
                {
                    log($"Note while stopping prior service: {ex.Message}");
                }
            }

            progress(28, "Extracting and verifying SHA-256 checksums...");
            Directory.CreateDirectory(installDir);
            Directory.CreateDirectory(programData);
            long totalBytes = ExtractAndVerifyPayload(options.ExternalPayloadZip, manifest, installDir, log);

            // Copy current installer binary as Uninstall.exe inside install directory.
            progress(48, "Installing standalone Uninstaller...");
            string? selfPath = Environment.ProcessPath;
            string uninstallDest = Path.Combine(installDir, "Uninstall.exe");
            if (!string.IsNullOrWhiteSpace(selfPath) &&
                File.Exists(selfPath) &&
                !string.Equals(Path.GetFullPath(selfPath), Path.GetFullPath(uninstallDest), StringComparison.OrdinalIgnoreCase))
            {
                File.Copy(selfPath, uninstallDest, overwrite: true);
                totalBytes += new FileInfo(uninstallDest).Length;
                log("Installed Uninstall.exe.");
            }

            // Capture read-only Bluetooth A2DP baseline before any optional actions.
            progress(60, "Saving read-only Bluetooth A2DP baseline...");
            string pnpProbe = Path.Combine(installDir, "pnp_probe.exe");
            string? savedBaseline = null;
            if (File.Exists(baselinePath))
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
                serviceMode = options.ServiceMode.ToString(),
                baselinePath = savedBaseline,
                files = manifest.Files.Select(f => f.Path).ToArray(),
            };
            File.WriteAllText(installMetaPath, JsonSerializer.Serialize(installMeta, new JsonSerializerOptions { WriteIndented = true }));

            bool serviceRunning = false;
            if (!options.Sandbox)
            {
                if (options.RegisterService)
                {
                    progress(72, "Registering and starting WindowsHiResBtSvc...");
                    string svcExe = Path.Combine(installDir, "whbt_svc.exe");
                    WindowsIntegration.InstallAndStartWindowsService(svcExe, options.ServiceMode, log);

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
                            log($"Service started, IPC ping returned {pingRc}: {(pingErr + pingOut).Trim()}");
                        }
                    }
                    else
                    {
                        serviceRunning = true;
                    }
                }

                if (options.CreateStartMenuShortcuts)
                {
                    progress(84, "Creating Start Menu shortcuts...");
                    WindowsIntegration.CreateStartMenuShortcuts(installDir);
                    log("Created Start Menu shortcuts.");
                }

                WindowsIntegration.SetAutoStart(options.AutoStartTray, installDir);
                log(options.AutoStartTray ? "Enabled launch at Windows sign-in." : "Launch at Windows sign-in left disabled.");

                progress(90, "Registering in Windows Installed Apps...");
                WindowsIntegration.WriteUninstallRegistration(installDir, manifest.Version, totalBytes);
                log("Registered Windows Hi-res BT in Installed Apps (Add/Remove Programs).");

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
                            // Never abort user-mode install if Secure Boot safety guard blocked test-signed driver staging.
                            log($"Driver Store staging skipped by safety guard (exit {rc}): {(stderr + stdout).Trim()}");
                        }
                    }
                }
            }

            progress(100, "Installation complete.");
            log("Windows Hi-res BT installed cleanly. Existing Bluetooth drivers were NOT modified.");
            return new InstallResult
            {
                Success = true,
                Summary = options.Sandbox
                    ? $"Sandbox installation verified in {installDir} ({manifest.Files.Count} SHA-256 verified files)."
                    : $"Windows Hi-res BT v{manifest.Version} installed cleanly to {installDir}.",
                BaselinePath = savedBaseline,
                ServiceRunning = serviceRunning,
            };
        }
        catch (Exception ex)
        {
            log($"ERROR: {ex.Message}");
            return new InstallResult
            {
                Success = false,
                Summary = $"Installation failed: {ex.Message}",
            };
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
                Summary = "Administrator privileges are required to uninstall Windows Hi-res BT.",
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
            log($"Uninstalling Windows Hi-res BT from: {installDir}");
            CheckDirectories(installDir, programData);
            var files = ReadInstalledFiles(installDir, options.Sandbox);

            // 1. Restore any custom-switched A2DP instances back to Microsoft inbox BthA2dp first.
            if (!options.Sandbox)
            {
                progress(15, "Verifying and restoring Bluetooth A2DP drivers...");
                string driverCtl = Path.Combine(installDir, "whbt_driver_ctl.exe");
                if (!File.Exists(driverCtl))
                    throw new FileNotFoundException("Repair the installation before removing the driver recovery tool.", driverCtl);
                var (rc, stdout, stderr) = RunTool(driverCtl, "restore-all --remove-package", timeoutMs: 25000);
                string msg = (stdout + " " + stderr).Trim();
                if (!string.IsNullOrWhiteSpace(msg)) log(msg);
                if (rc != 0 || File.Exists(Path.Combine(programData, "driver-transactions.tsv")))
                {
                    throw new InvalidOperationException("Driver recovery is incomplete. Setup kept the recovery tools and data.");
                }

                progress(35, "Closing tray application and stopping WindowsHiResBtSvc...");
                WindowsIntegration.StopRunningTrayProcesses(installDir);
                WindowsIntegration.StopAndDeleteWindowsService(log);

                progress(55, "Removing Start Menu shortcuts and registry entries...");
                WindowsIntegration.SetAutoStart(false, installDir);
                WindowsIntegration.RemoveStartMenuShortcuts();
                WindowsIntegration.RemoveUninstallRegistration();
                log("Removed Start Menu shortcuts, sign-in entry, and Installed Apps registration.");
            }

            progress(75, "Removing installed application files...");
            string? selfPath = Environment.ProcessPath is not null ? Path.GetFullPath(Environment.ProcessPath) : null;
            if (options.Sandbox) files.Add("whbt-setup-last.log");
            foreach (string file in files.Append("Uninstall.exe").Append("install-manifest.json"))
            {
                string full = Path.GetFullPath(Path.Combine(installDir, file));
                if (!File.Exists(full)) continue;
                if (string.Equals(full, selfPath, StringComparison.OrdinalIgnoreCase))
                {
                    if (!options.Sandbox)
                    {
                        WindowsIntegration.ScheduleDeleteOnReboot(full);
                        rebootRecommended = true;
                        log("Scheduled active Uninstall.exe for automatic removal on next restart.");
                    }
                    continue;
                }

                try
                {
                    File.Delete(full);
                }
                catch (IOException) when (!options.Sandbox)
                {
                    WindowsIntegration.ScheduleDeleteOnReboot(full);
                    rebootRecommended = true;
                }
            }

            if (options.RemoveUserDataOnUninstall && Directory.Exists(programData))
            {
                progress(90, "Removing saved preferences and baseline data...");
                File.Delete(Path.Combine(programData, "prefs.cfg"));
                File.Delete(Path.Combine(programData, "baseline-preinstall.tsv"));
                DeleteIfEmpty(programData);
            }

            if (files.Any(f => f.StartsWith("driver/", StringComparison.OrdinalIgnoreCase)))
                DeleteIfEmpty(Path.Combine(installDir, "driver"));
            DeleteIfEmpty(installDir);
            if (rebootRecommended && Directory.Exists(installDir))
                WindowsIntegration.ScheduleDeleteOnReboot(installDir);

            progress(100, "Uninstall complete.");
            log("Windows Hi-res BT has been removed cleanly.");
            return new InstallResult
            {
                Success = true,
                Summary = "Windows Hi-res BT was uninstalled cleanly.",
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
        string stdout = proc.StandardOutput.ReadToEnd();
        string stderr = proc.StandardError.ReadToEnd();
        if (!proc.WaitForExit(timeoutMs))
        {
            try { proc.Kill(); } catch { }
            return (-1, stdout, "Process timed out.");
        }
        return (proc.ExitCode, stdout, stderr);
    }
}
