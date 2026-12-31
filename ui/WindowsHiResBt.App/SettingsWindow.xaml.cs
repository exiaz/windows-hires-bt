using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using WindowsHiResBt.App.Win32;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

public partial class SettingsWindow : Window
{
    private const double NarrowBreakpoint = 680.0;
    private readonly MainViewModel _vm;
    private readonly DemoServiceBackend? _demoBackend;
    private bool _syncingControls;
    private bool _showingNarrowDetail = true;
    private string _announcedFeedback = string.Empty;

    public SettingsWindow(MainViewModel vm, DemoServiceBackend? demoBackend)
    {
        InitializeComponent();
        _vm = vm;
        _demoBackend = demoBackend;
        DataContext = _vm;
        Height = Math.Min(Height, SystemParameters.WorkArea.Height); // 1920x1080 at 150% has 672 DIP.
        VersionText.Text = $"Windows Hi-res BT {typeof(App).Assembly.GetName().Version?.ToString(3)}";
        _vm.PropertyChanged += OnViewModelChanged;

        if (_demoBackend is not null)
        {
            DemoBar.Visibility = Visibility.Visible;
            DemoScenarioCombo.ItemsSource = Enum.GetValues<DemoScenario>();
            DemoScenarioCombo.SelectedIndex = 0;
        }

        SyncControlsFromViewModel();
        UpdateResponsiveLayout();
    }

    protected override void OnClosed(EventArgs e)
    {
        _vm.PropertyChanged -= OnViewModelChanged;
        base.OnClosed(e);
    }

    private void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape && ActualWidth < NarrowBreakpoint && _showingNarrowDetail)
        {
            _showingNarrowDetail = false;
            UpdateResponsiveLayout();
            e.Handled = true;
        }
    }

    private void OnWindowSizeChanged(object sender, SizeChangedEventArgs e)
    {
        UpdateResponsiveLayout();
    }

    private void UpdateResponsiveLayout()
    {
        bool narrow = ActualWidth > 0 && ActualWidth < NarrowBreakpoint;
        if (!narrow)
        {
            ListColumn.Width = new GridLength(252);
            DetailColumn.Width = new GridLength(1, GridUnitType.Star);
            DeviceListPane.Visibility = Visibility.Visible;
            DetailPane.Visibility = Visibility.Visible;
            BackButton.Visibility = Visibility.Collapsed;
            return;
        }

        if (_showingNarrowDetail)
        {
            ListColumn.Width = new GridLength(0);
            DetailColumn.Width = new GridLength(1, GridUnitType.Star);
            DeviceListPane.Visibility = Visibility.Collapsed;
            DetailPane.Visibility = Visibility.Visible;
            BackButton.Visibility = Visibility.Visible;
        }
        else
        {
            ListColumn.Width = new GridLength(1, GridUnitType.Star);
            DetailColumn.Width = new GridLength(0);
            DeviceListPane.Visibility = Visibility.Visible;
            DetailPane.Visibility = Visibility.Collapsed;
            BackButton.Visibility = Visibility.Collapsed;
        }
    }

    private void OnBackToListClick(object sender, RoutedEventArgs e)
    {
        _showingNarrowDetail = false;
        UpdateResponsiveLayout();
        DevicesListBox.Focus();
    }

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        SyncControlsFromViewModel();
        if (_vm.ActionFeedback == _announcedFeedback) return; // Each poll also comes here.
        _announcedFeedback = _vm.ActionFeedback;
        if (_announcedFeedback.Length > 0) FluentWindowHelper.AnnounceLiveRegion(ActionFeedbackText);
    }

    private void SyncControlsFromViewModel()
    {
        _syncingControls = true;
        try
        {
            var sel = _vm.Devices.FirstOrDefault(d => d.DeviceKey == _vm.SelectedDeviceKey);
            if (!Equals(DevicesListBox.SelectedItem, sel))
            {
                DevicesListBox.SelectedItem = sel;
            }

            SelectComboByTag(CodecCombo, _vm.DraftCodec.ToString());
            SelectComboByTag(SampleRateCombo, _vm.DraftSampleRate.ToString());
            SelectComboByTag(LdacQualityCombo, _vm.DraftLdacQuality.ToString());

            // Disable 88.2 / 96 kHz choices when SBC is drafted.
            foreach (ComboBoxItem item in SampleRateCombo.Items)
            {
                if (uint.TryParse(item.Tag?.ToString(), out uint rate))
                {
                    item.IsEnabled = _vm.DraftCodec == CodecChoice.Ldac || rate <= 48000;
                }
            }
        }
        finally
        {
            _syncingControls = false;
        }
    }

    private static void SelectComboByTag(ComboBox combo, string tag)
    {
        foreach (ComboBoxItem item in combo.Items)
        {
            if (string.Equals(item.Tag?.ToString(), tag, StringComparison.OrdinalIgnoreCase))
            {
                combo.SelectedItem = item;
                return;
            }
        }
    }

    private void OnDeviceSelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncingControls) return;
        if (DevicesListBox.SelectedItem is DeviceEntry dev)
        {
            _vm.SelectDevice(dev.DeviceKey);
            if (ActualWidth < NarrowBreakpoint)
            {
                _showingNarrowDetail = true;
                UpdateResponsiveLayout();
            }
        }
    }

    private void OnDemoScenarioChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_demoBackend is not null && DemoScenarioCombo.SelectedItem is DemoScenario sc)
        {
            _demoBackend.ApplyScenario(sc);
            _vm.Refresh();
        }
    }

    private void OnRetryClick(object sender, RoutedEventArgs e) => _ = _vm.RefreshAsync();
    private void OnProfileHighQualityClick(object sender, RoutedEventArgs e) => _vm.SetProfileImmediate(ListeningProfile.HighQuality);
    private void OnProfileLowLatencyClick(object sender, RoutedEventArgs e) => _vm.SetProfileImmediate(ListeningProfile.LowLatency);

    private void OnCodecComboChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncingControls) return;
        if (CodecCombo.SelectedItem is ComboBoxItem item &&
            Enum.TryParse<CodecChoice>(item.Tag?.ToString(), out var choice))
        {
            _vm.DraftCodec = choice;
            SyncControlsFromViewModel();
        }
    }

    private void OnSampleRateComboChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncingControls) return;
        if (SampleRateCombo.SelectedItem is ComboBoxItem item &&
            uint.TryParse(item.Tag?.ToString(), out uint rate))
        {
            _vm.DraftSampleRate = rate;
        }
    }

    private void OnLdacQualityComboChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncingControls) return;
        if (LdacQualityCombo.SelectedItem is ComboBoxItem item &&
            Enum.TryParse<LdacQualityMode>(item.Tag?.ToString(), out var q))
        {
            _vm.DraftLdacQuality = q;
        }
    }

    private void OnApplyCodecClick(object sender, RoutedEventArgs e)
    {
        // Apply is now disabled. Without a new focus, the next Tab starts again at the top of the page.
        if (_vm.ApplyCodecPreferences(renegotiateNow: false)) ReconnectButton.Focus();
    }

    private void OnReconnectNowClick(object sender, RoutedEventArgs e)
    {
        var result = MessageBox.Show(
            this,
            "This connects the headset again, or renegotiates the stream if it is connected. Audio on this headset will briefly pause. Continue?",
            "Reconnect headset",
            MessageBoxButton.YesNo,
            MessageBoxImage.Information);
        if (result == MessageBoxResult.Yes)
        {
            _vm.ReconnectNow();
        }
    }

    private void OnRollbackLastGoodClick(object sender, RoutedEventArgs e)
    {
        _vm.RollbackLastGood();
    }

    private void OnSwitchDriverClick(object sender, RoutedEventArgs e)
    {
        var key = _vm.SelectedDeviceKey;
        if (_demoBackend is not null || _vm.CurrentSnapshot?.IsSimulated != false || string.IsNullOrWhiteSpace(key))
        {
            ShowSimulatedDriverInfo("Switch driver");
            return;
        }

        string appDir = AppContext.BaseDirectory;
        string ctlPath = Path.Combine(appDir, "whbt_driver_ctl.exe");
        string infPath = Path.Combine(appDir, "driver", "WhbtBth.inf");
        if (!File.Exists(ctlPath) || !File.Exists(infPath) || !IsSafeDeviceKey(key))
        {
            MessageBox.Show(
                this,
                "Driver control package (whbt_driver_ctl.exe and driver\\WhbtBth.inf) is not present in this installation directory.",
                "Driver package unavailable",
                MessageBoxButton.OK,
                MessageBoxImage.Warning);
            return;
        }

        var confirm = MessageBox.Show(
            this,
            $"Switch ONLY '{_vm.HeaderDeviceName}' to the Windows Hi-res BT driver?\n\n" +
            "• The headset disconnects for a few seconds. End any call on it first.\n" +
            "• If the headset does not reconnect by itself, connect it again in Windows Bluetooth settings.\n" +
            "• Other Bluetooth headsets remain on the Microsoft Windows default driver.\n" +
            "• Administrator elevation (UAC) is required.\n" +
            "• On Secure Boot systems without a WHQL-signed driver, the safety guard will block switching rather than breaking audio.",
            "Switch driver (elevation required)",
            MessageBoxButton.YesNo,
            MessageBoxImage.Question);
        if (confirm != MessageBoxResult.Yes || _vm.SelectedDeviceKey != key || _vm.CurrentSnapshot?.IsSimulated != false) return;

        RunElevatedDriverCtl(ctlPath, $"switch --device-key {key} --inf \"{infPath}\"", "Switch driver");
    }

    private void OnRestoreDriverClick(object sender, RoutedEventArgs e)
    {
        var key = _vm.SelectedDeviceKey;
        if (_demoBackend is not null || _vm.CurrentSnapshot?.IsSimulated != false || string.IsNullOrWhiteSpace(key))
        {
            ShowSimulatedDriverInfo("Restore Windows driver");
            return;
        }

        string ctlPath = DriverCtlPath;
        if (!File.Exists(ctlPath) || !IsSafeDeviceKey(key))
        {
            ShowRecoveryToolMissing();
            return;
        }

        var confirm = MessageBox.Show(
            this,
            $"Restore '{_vm.HeaderDeviceName}' back to the Microsoft Windows default Bluetooth A2DP driver (BthA2dp)?\n\n" +
            "• Audio on this headset will briefly pause.\n" +
            "• Administrator elevation (UAC) is required.",
            "Restore Windows driver (elevation required)",
            MessageBoxButton.YesNo,
            MessageBoxImage.Question);
        if (confirm != MessageBoxResult.Yes || _vm.SelectedDeviceKey != key || _vm.CurrentSnapshot?.IsSimulated != false) return;

        RunElevatedDriverCtl(ctlPath, $"restore --device-key {key}", "Restore Windows driver");
    }

    // Recovery path that needs neither the service nor a selected device (PRODUCT.md).
    private void OnRestoreAllClick(object sender, RoutedEventArgs e)
    {
        if (_demoBackend is not null)
        {
            ShowSimulatedDriverInfo("Restore Windows driver");
            return;
        }
        if (!File.Exists(DriverCtlPath))
        {
            ShowRecoveryToolMissing();
            return;
        }
        var confirm = MessageBox.Show(
            this,
            "Restore the Microsoft Bluetooth audio driver on every headset that uses Windows Hi-res BT?\n\n" +
            "• Audio on these headsets will briefly pause.\n" +
            "• Other headsets do not change.\n" +
            "• Administrator elevation (UAC) is required.",
            "Restore Windows driver (elevation required)",
            MessageBoxButton.YesNo,
            MessageBoxImage.Question);
        if (confirm == MessageBoxResult.Yes) RunElevatedDriverCtl(DriverCtlPath, "restore-all", "Restore Windows driver");
    }

    private static string DriverCtlPath => Path.Combine(AppContext.BaseDirectory, "whbt_driver_ctl.exe");

    private void ShowSimulatedDriverInfo(string title) =>
        MessageBox.Show(
            this,
            "This headset is simulated, so its driver cannot change. Driver changes are available for real headsets in Live hardware mode.",
            title,
            MessageBoxButton.OK,
            MessageBoxImage.Information);

    private void ShowRecoveryToolMissing() =>
        MessageBox.Show(
            this,
            "Standalone driver control tool (whbt_driver_ctl.exe) was not found next to this application.",
            "Recovery tool unavailable",
            MessageBoxButton.OK,
            MessageBoxImage.Warning);

    private static bool IsSafeDeviceKey(string key) =>
        key.Length is >= 8 and <= 64 &&
        key.All(c => char.IsAsciiLetterOrDigit(c) || c == '_' || c == '-');

    private async void RunElevatedDriverCtl(string ctlPath, string arguments, string title)
    {
        try
        {
            var psi = new ProcessStartInfo(ctlPath, arguments)
            {
                UseShellExecute = true,
                Verb = "runas",
                WorkingDirectory = Path.GetDirectoryName(ctlPath) ?? AppContext.BaseDirectory,
            };
            using var proc = Process.Start(psi);
            if (proc is null)
            {
                MessageBox.Show(this, "Could not launch elevated driver control tool.", title, MessageBoxButton.OK, MessageBoxImage.Error);
                return;
            }
            await proc.WaitForExitAsync();
            if (!IsLoaded) return;
            _vm.Refresh();

            string msg = proc.ExitCode switch
            {
                0 when arguments == "restore-all" => "Windows verified that every headset uses the Microsoft driver.",
                0 => "Windows verified the device binding. The audio service checks for changes every two seconds.",
                2 => "Target Bluetooth A2DP sink could not be uniquely resolved or is already in the requested state.",
                3 => "Blocked by Windows safety guard: UEFI Secure Boot is enabled or Test Signing is disabled, and WhbtBth.sys is not Microsoft WHQL-signed yet. Your Bluetooth driver was not modified.",
                4 => "Switch verification failed. The target is back on the Microsoft driver. Check other devices before retrying.",
                5 => "Administrator elevation was required and not granted.",
                6 => "Restart Windows and verify the binding before using the device.",
                _ => $"Driver operation did not complete (exit code {proc.ExitCode}). Run whbt_driver_ctl status for details.",
            };
            MessageBoxImage icon = proc.ExitCode == 0 ? MessageBoxImage.Information : MessageBoxImage.Warning;
            MessageBox.Show(this, msg, title, MessageBoxButton.OK, icon);
        }
        catch (Win32Exception ex) when (ex.NativeErrorCode == 1223)
        {
            // User cancelled UAC prompt.
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, $"Unable to run driver tool: {ex.Message}", title, MessageBoxButton.OK, MessageBoxImage.Error);
        }
    }

    private void OnCopyDiagnosticsClick(object sender, RoutedEventArgs e)
    {
        // Always show redacted preview dialog before copying to clipboard (DESIGN.md).
        string redacted = _vm.GetRedactedDiagnosticsPreview();
        var dialog = new DiagnosticsPreviewWindow(redacted) { Owner = this };
        dialog.ShowDialog();
    }

    private void OnOpenSoundSettings(object sender, RoutedEventArgs e) => App.LaunchSettingsUri("ms-settings:sound");
    private void OnOpenBluetoothSettings(object sender, RoutedEventArgs e) => App.LaunchSettingsUri("ms-settings:bluetooth");
}
