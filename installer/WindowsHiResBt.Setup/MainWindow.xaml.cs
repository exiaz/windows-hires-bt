using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Windows;
using Microsoft.Win32;

namespace WindowsHiResBt.Setup;

public partial class MainWindow : Window
{
    private enum WizardPage
    {
        Welcome,
        Options,
        UninstallConfirm,
        Progress,
        Complete,
    }

    private readonly SetupOptions _options;
    private readonly StringBuilder _logBuilder = new();
    private PreflightReport? _preflight;
    private WizardPage _page = WizardPage.Welcome;
    private bool _busy;
    private bool _wasUninstall;
    private bool _succeeded;

    public MainWindow(SetupOptions options)
    {
        InitializeComponent();
        _options = options;
        InstallDirBox.Text = _options.InstallDir;
        StageDriverCheck.IsChecked = _options.StageDriverPackage;
        RemoveDataCheck.IsChecked = _options.RemoveUserDataOnUninstall;
        LaunchAppCheck.IsChecked = _options.LaunchAfterInstall;
    }

    private async void OnWindowLoaded(object sender, RoutedEventArgs e)
    {
        WindowsIntegration.ApplyWindows11Chrome(this);

        _preflight = await Task.Run(() => InstallEngine.RunPreflight(_options.ExternalPayloadZip));
        ApplyPreflightToUi(_preflight);

        // If relaunched elevated with /install or /uninstall, start executing immediately.
        if (_options.Action == SetupAction.Install && (_preflight.IsAdministrator || _options.Sandbox))
        {
            await RunInstallAsync();
            return;
        }

        if (_options.Action == SetupAction.Uninstall)
        {
            if ((_preflight.IsAdministrator || _options.Sandbox) && (_options.Quiet || _options.Confirmed))
            {
                await RunUninstallAsync();
            }
            else
            {
                ShowPage(WizardPage.UninstallConfirm);
            }
            return;
        }

        ShowPage(WizardPage.Welcome);
    }

    private void ApplyPreflightToUi(PreflightReport report)
    {
        bool live = (_options.ServiceMode ?? report.ExistingServiceMode) == ServiceStartupMode.Live;
        ModeSimRadio.IsChecked = !live;
        ModeLiveRadio.IsChecked = live;
        ShortcutsCheck.IsChecked = _options.CreateStartMenuShortcuts ?? report.ExistingShortcuts;
        AutoStartCheck.IsChecked = _options.AutoStartTray ?? report.ExistingAutoStart;

        HeaderSubtitleText.Text = $"Independent Windows 11 LDAC & SBC A2DP audio suite · v{report.PackageVersion} (x64)";
        ElevationBadgeText.Text = report.IsAdministrator ? "Administrator" : "Will prompt UAC";

        OsStatusText.Text = report.OsVersionLabel;
        SinksStatusText.Text = report.DetectedA2dpSinks == 0
            ? "0 paired sinks detected (read-only)"
            : $"{report.DetectedA2dpSinks} detected ({report.MicrosoftInboxSinks} Microsoft BthA2dp, {report.CustomDriverSinks} custom) — untouched";

        SecurityStatusText.Text =
            $"Secure Boot: {(report.SecureBootEnabled ? "ON" : "OFF")} · " +
            $"Memory Integrity: {(report.HvciEnabled ? "ON" : "OFF")} · " +
            $"Test Signing: {(report.TestSigningEnabled ? "ON" : "OFF")}";

        if (report.AlreadyInstalled && !string.IsNullOrWhiteSpace(report.ExistingInstallDir))
        {
            ExistingStatusText.Text = $"v{report.ExistingVersion ?? "0.1.0"} at {report.ExistingInstallDir}";
            WelcomeHeadingText.Text = "Upgrade, repair, or uninstall Windows Audio Control";
            InstallDirBox.Text = report.ExistingInstallDir;
            UninstallPathText.Text = $"Install folder: {report.ExistingInstallDir}";
        }
        else
        {
            ExistingStatusText.Text = "None (fresh installation)";
            UninstallPathText.Text = $"Install folder: {_options.InstallDir}";
        }

        if (!report.CanStageLabDriver)
        {
            StageDriverCheck.IsChecked = false;
            StageDriverCheck.IsEnabled = false;
            StageDriverHintText.Text = !report.DriverPackageAvailable
                ? "This build contains user-mode components only; no kernel driver package is bundled."
                : "Disabled for safety: Secure Boot is ON or Test Signing is OFF. Driver files are still staged in the install folder's driver\\ directory without modifying Windows Driver Store or Bluetooth devices.";
        }
        else
        {
            StageDriverCheck.IsEnabled = true;
            StageDriverHintText.Text =
                "Lab mode detected (Test Signing ON, Secure Boot OFF). Optional staging adds WhbtBth.inf to the Driver Store without binding any headset automatically.";
        }
    }

    private void ShowPage(WizardPage page)
    {
        _page = page;
        WelcomePage.Visibility = page == WizardPage.Welcome ? Visibility.Visible : Visibility.Collapsed;
        OptionsPage.Visibility = page == WizardPage.Options ? Visibility.Visible : Visibility.Collapsed;
        UninstallConfirmPage.Visibility = page == WizardPage.UninstallConfirm ? Visibility.Visible : Visibility.Collapsed;
        ProgressPage.Visibility = page == WizardPage.Progress ? Visibility.Visible : Visibility.Collapsed;
        CompletePage.Visibility = page == WizardPage.Complete ? Visibility.Visible : Visibility.Collapsed;

        bool alreadyInstalled = _preflight?.AlreadyInstalled == true;
        bool isAdmin = _preflight?.IsAdministrator == true || _options.Sandbox;

        SecondaryLeftButton.Visibility = (page == WizardPage.Welcome && alreadyInstalled)
            ? Visibility.Visible
            : Visibility.Collapsed;
        BackButton.Visibility = page is WizardPage.Options or WizardPage.UninstallConfirm
            ? Visibility.Visible
            : Visibility.Collapsed;

        switch (page)
        {
            case WizardPage.Welcome:
                PrimaryButton.Content = alreadyInstalled ? "Upgrade / Repair" : "Next";
                PrimaryButton.IsEnabled = true;
                CancelButton.Content = "Cancel";
                CancelButton.IsEnabled = true;
                break;

            case WizardPage.Options:
                PrimaryButton.Content = isAdmin ? "Install" : "Install (Admin)";
                PrimaryButton.IsEnabled = true;
                CancelButton.Content = "Cancel";
                CancelButton.IsEnabled = true;
                break;

            case WizardPage.UninstallConfirm:
                PrimaryButton.Content = isAdmin ? "Uninstall" : "Uninstall (Admin)";
                PrimaryButton.IsEnabled = true;
                CancelButton.Content = "Cancel";
                CancelButton.IsEnabled = true;
                break;

            case WizardPage.Progress:
                PrimaryButton.IsEnabled = false;
                CancelButton.IsEnabled = false;
                break;

            case WizardPage.Complete:
                PrimaryButton.Content = "Finish";
                PrimaryButton.IsEnabled = true;
                CancelButton.Visibility = Visibility.Collapsed;
                LaunchCard.Visibility = (!_wasUninstall && _succeeded && !_options.Sandbox)
                    ? Visibility.Visible
                    : Visibility.Collapsed;
                break;
        }
    }

    private void CollectUiOptions()
    {
        if (!string.IsNullOrWhiteSpace(InstallDirBox.Text))
        {
            _options.InstallDir = InstallDirBox.Text.Trim();
        }
        _options.ServiceMode = ModeLiveRadio.IsChecked == true
            ? ServiceStartupMode.Live
            : ServiceStartupMode.Simulation;
        _options.CreateStartMenuShortcuts = ShortcutsCheck.IsChecked == true;
        _options.AutoStartTray = AutoStartCheck.IsChecked == true;
        _options.StageDriverPackage = StageDriverCheck.IsEnabled && StageDriverCheck.IsChecked == true;
        _options.RemoveUserDataOnUninstall = RemoveDataCheck.IsChecked == true;
        _options.LaunchAfterInstall = LaunchAppCheck.IsChecked == true;
    }

    private bool RelaunchElevatedIfNeeded(SetupAction targetAction)
    {
        if (_options.Sandbox || WindowsIntegration.IsCurrentProcessAdministrator())
        {
            return false;
        }

        string? exe = Environment.ProcessPath;
        if (string.IsNullOrWhiteSpace(exe) || !File.Exists(exe))
        {
            MessageBox.Show(this, "Could not locate installer executable for elevation.", Title, MessageBoxButton.OK, MessageBoxImage.Error);
            return true;
        }

        try
        {
            var psi = new ProcessStartInfo(exe, _options.ToElevationArguments(targetAction))
            {
                UseShellExecute = true,
                Verb = "runas",
            };
            Process.Start(psi);
            Close();
            return true;
        }
        catch (Win32Exception ex) when (ex.NativeErrorCode == 1223)
        {
            // User declined UAC prompt; stay on current page.
            return true;
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, $"Elevation failed: {ex.Message}", Title, MessageBoxButton.OK, MessageBoxImage.Error);
            return true;
        }
    }

    private void OnBrowseFolderClick(object sender, RoutedEventArgs e)
    {
        var dlg = new OpenFolderDialog
        {
            Title = "Choose Windows Audio Control installation folder",
            InitialDirectory = Directory.Exists(InstallDirBox.Text)
                ? InstallDirBox.Text
                : Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
        };
        if (dlg.ShowDialog(this) == true && !string.IsNullOrWhiteSpace(dlg.FolderName))
        {
            InstallDirBox.Text = dlg.FolderName;
        }
    }

    private void OnSecondaryLeftClick(object sender, RoutedEventArgs e)
    {
        ShowPage(WizardPage.UninstallConfirm);
    }

    private void OnBackClick(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        ShowPage(WizardPage.Welcome);
    }

    private async void OnPrimaryClick(object sender, RoutedEventArgs e)
    {
        if (_busy) return;

        switch (_page)
        {
            case WizardPage.Welcome:
                ShowPage(WizardPage.Options);
                break;

            case WizardPage.Options:
                CollectUiOptions();
                if (RelaunchElevatedIfNeeded(SetupAction.Install)) return;
                await RunInstallAsync();
                break;

            case WizardPage.UninstallConfirm:
                CollectUiOptions();
                if (RelaunchElevatedIfNeeded(SetupAction.Uninstall)) return;
                await RunUninstallAsync();
                break;

            case WizardPage.Complete:
                if (!_wasUninstall && _succeeded && !_options.Sandbox && LaunchAppCheck.IsChecked == true)
                {
                    string appExe = Path.Combine(_options.InstallDir, "WindowsHiResBt.exe");
                    if (File.Exists(appExe))
                    {
                        try
                        {
                            WindowsIntegration.LaunchViaDesktopShell(appExe, "--open-settings");
                        }
                        catch (Exception ex)
                        {
                            MessageBox.Show(this, $"Installed successfully, but could not auto-launch app: {ex.Message}",
                                Title, MessageBoxButton.OK, MessageBoxImage.Warning);
                        }
                    }
                }
                Close();
                break;
        }
    }

    private void OnCancelClick(object sender, RoutedEventArgs e)
    {
        if (_busy) return;
        Close();
    }

    private async Task RunInstallAsync()
    {
        _busy = true;
        _wasUninstall = false;
        _logBuilder.Clear();
        LogTextBox.Clear();
        ProgressBar.Value = 0;
        ShowPage(WizardPage.Progress);

        var result = await Task.Run(() => InstallEngine.ExecuteInstall(
            _options,
            (pct, status) => Dispatcher.Invoke(() =>
            {
                ProgressBar.Value = pct;
                ProgressStatusText.Text = status;
            }),
            line => Dispatcher.Invoke(() => AppendLog(line))));

        _busy = false;
        _succeeded = result.Success;
        CompleteHeadingText.Text = result.Success ? "Windows Audio Control is ready" : "Installation did not complete";
        CompleteSummaryText.Text = result.Summary;

        var details = new StringBuilder();
        if (result.Success)
        {
            details.AppendLine($"Service status: {(result.ServiceRunning ? "WindowsHiResBtSvc Running (IPC verified)" : (_options.Sandbox ? "Sandbox (service skipped)" : "Installed"))}");
            if (!string.IsNullOrWhiteSpace(result.BaselinePath))
            {
                details.AppendLine($"Saved Bluetooth baseline: {result.BaselinePath}");
            }
            details.Append("Existing Bluetooth headsets remain on Microsoft BthA2dp until you choose Switch driver in Device Settings.");
        }
        CompleteDetailText.Text = details.ToString();
        CompleteLogTextBox.Text = _logBuilder.ToString();
        ShowPage(WizardPage.Complete);
    }

    private async Task RunUninstallAsync()
    {
        _busy = true;
        _wasUninstall = true;
        _logBuilder.Clear();
        LogTextBox.Clear();
        ProgressBar.Value = 0;
        ShowPage(WizardPage.Progress);

        var result = await Task.Run(() => InstallEngine.ExecuteUninstall(
            _options,
            (pct, status) => Dispatcher.Invoke(() =>
            {
                ProgressBar.Value = pct;
                ProgressStatusText.Text = status;
            }),
            line => Dispatcher.Invoke(() => AppendLog(line))));

        _busy = false;
        _succeeded = result.Success;
        CompleteHeadingText.Text = result.Success ? "Uninstall complete" : "Uninstall encountered an issue";
        CompleteSummaryText.Text = result.Summary;
        CompleteDetailText.Text = !result.Success ? "Review the setup log before trying again."
            : result.RebootRecommended
            ? "Windows will remove the last program files on the next restart. You can install again before that."
            : "All application files, shortcuts, and service registrations were removed cleanly.";
        CompleteLogTextBox.Text = _logBuilder.ToString();
        ShowPage(WizardPage.Complete);
    }

    private void AppendLog(string line)
    {
        _logBuilder.AppendLine($"[{DateTime.Now:HH:mm:ss}] {line}");
        LogTextBox.Text = _logBuilder.ToString();
        LogTextBox.ScrollToEnd();
    }
}
