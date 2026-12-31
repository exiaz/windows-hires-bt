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
    private string _page = "Home";
    private static DevicePictures Pictures => ((App)Application.Current).Pictures;
    private string _announcedFeedback = string.Empty;

    public SettingsWindow(MainViewModel vm, DemoServiceBackend? demoBackend)
    {
        InitializeComponent();
        _vm = vm;
        _demoBackend = demoBackend;
        DataContext = _vm;
        Width = Math.Min(Width, SystemParameters.WorkArea.Width);
        AutoPictures.IsChecked = Pictures.Enabled;
        Height = Math.Min(Height, SystemParameters.WorkArea.Height); // 1920x1080 at 150% has 672 DIP.
        VersionText.Text = $"Windows Audio Control {typeof(App).Assembly.GetName().Version?.ToString(3)}";
        _vm.PropertyChanged += OnViewModelChanged;

        if (_demoBackend is not null)
        {
            DemoScenarioCombo.Visibility = Visibility.Visible;
            DemoScenarioCombo.ItemsSource = Enum.GetValues<DemoScenario>();
            _syncingControls = true;
            DemoScenarioCombo.SelectedIndex = 0;
            _syncingControls = false;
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
        if (e.Key == Key.Escape && _page != "Home")
        {
            Navigate("Home");
            DevicePickerButton.Focus();
            e.Handled = true;
        }
    }

    private void OnMinimize(object sender, RoutedEventArgs e) => SystemCommands.MinimizeWindow(this);
    private void OnMaximize(object sender, RoutedEventArgs e)
    {
        if (WindowState == WindowState.Maximized) SystemCommands.RestoreWindow(this);
        else SystemCommands.MaximizeWindow(this);
    }
    private void OnClose(object sender, RoutedEventArgs e) => Close();
    private void OnWindowSizeChanged(object sender, SizeChangedEventArgs e) => UpdateResponsiveLayout();

    private void UpdateResponsiveLayout()
    {
        bool narrow = ActualWidth > 0 && ActualWidth < NarrowBreakpoint;
        AppTitle.Visibility = narrow && _demoBackend != null ? Visibility.Collapsed : Visibility.Visible;
        foreach (var graph in new[] { Graph1, Graph2, Graph3 })
            graph.Opacity = ActualWidth < 800 ? 0 : .85;
        Rail.Width = new GridLength(narrow ? 57 : 82);
        CodecCards.Columns = narrow ? 2 : 4;
        RateOptions.Columns = QualityOptions.Columns = narrow ? 2 : 4;
        ProductName.FontSize = narrow ? 22 : 32;
        foreach (Border metric in Metrics.Children)
            metric.Padding = narrow ? new Thickness(6, 10, 6, 10) : new Thickness(18, 15, 18, 15);
        Grid.SetColumn(ProfileButtons, narrow ? 0 : 1);
        Grid.SetColumnSpan(ProfileButtons, narrow ? 2 : 1);
        ProfileTitle.Visibility = narrow ? Visibility.Collapsed : Visibility.Visible;
    }

    private void OnNavigate(object sender, RoutedEventArgs e)
    {
        string page = (string)((RadioButton)sender).Tag;
        if (IsLoaded && page != _page) Navigate(page);
    }
    private void OnDevices(object sender, RoutedEventArgs e)
    {
        Navigate("Devices");
        DevicesListBox.Focus();
    }

    public void Navigate(string page)
    {
        _page = page;
        HomeNav.IsChecked = page == "Home";
        SettingsNav.IsChecked = page == "Settings";
        DiagnosticsNav.IsChecked = page == "Diagnostics";
        CodecNav.IsChecked = page == "Codec";
        if (page == "Codec" && AptLogo.Source is null)
            AptLogo.Source = (System.Windows.Media.ImageSource)Application.LoadComponent(new Uri("/WindowsHiResBt;component/Assets/AptX.xaml", UriKind.Relative));
        UpdatePages();
        Body.ScrollToTop();
    }

    private void UpdatePages()
    {
        HomePage.Visibility = _page == "Home" && _vm.HasDevices ? Visibility.Visible : Visibility.Collapsed;
        DevicesPage.Visibility = _page == "Devices" ? Visibility.Visible : Visibility.Collapsed;
        CodecPage.Visibility = _page == "Codec" && _vm.HasDevices ? Visibility.Visible : Visibility.Collapsed;
        DiagnosticsPage.Visibility = _page == "Diagnostics" ? Visibility.Visible : Visibility.Collapsed;
        SettingsPage.Visibility = _page == "Settings" ? Visibility.Visible : Visibility.Collapsed;
    }

    private void OnAutoPictures(object sender, RoutedEventArgs e)
    {
        try
        {
            Pictures.SetEnabled(AutoPictures.IsChecked == true);
            Pictures.Observe(_vm, true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            AutoPictures.IsChecked = Pictures.Enabled;
            MessageBox.Show(this, "Cannot save the picture preference.", "Device picture");
        }
    }

    private void OnPicture(object sender, RoutedEventArgs e) => OpenPicture();
    public void OpenPicture()
    {
        if (_vm.HasDevices) new PictureWindow(_vm, Pictures) { Owner = this }.ShowDialog();
    }

    private void OnViewModelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (string.IsNullOrEmpty(e.PropertyName) || e.PropertyName is nameof(MainViewModel.DraftCodec)
            or nameof(MainViewModel.DraftAbrEnabled) or nameof(MainViewModel.DraftSampleRate) or nameof(MainViewModel.DraftLdacQuality))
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

            UpdatePages();
            LdacOption.IsChecked = _vm.DraftCodec == CodecChoice.Ldac;
            SbcOption.IsChecked = _vm.DraftCodec == CodecChoice.Sbc;
            SbcDualChannelOption.IsChecked = _vm.DraftCodec == CodecChoice.SbcDualChannel;
            foreach (RadioButton rate in RateOptions.Children)
                rate.IsChecked = (string)rate.Tag == _vm.DraftSampleRate.ToString();
            bool family441 = _vm.DraftSampleRate is 44100 or 88200;
            foreach (RadioButton quality in QualityOptions.Children)
            {
                string tag = (string)quality.Tag;
                quality.IsChecked = tag == (_vm.DraftAbrEnabled ? "Auto" : _vm.DraftLdacQuality.ToString());
                quality.Content = tag switch
                {
                    "Mq" => family441 ? "303 kbps" : "330 kbps",
                    "Sq" => family441 ? "606 kbps" : "660 kbps",
                    "Hq" => family441 ? "909 kbps" : "990 kbps",
                    _ => "Auto"
                };
            }
        }
        finally
        {
            _syncingControls = false;
        }
    }

    private void OnDeviceSelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_syncingControls) return;
        if (DevicesListBox.SelectedItem is DeviceEntry dev)
        {
            _vm.SelectDevice(dev.DeviceKey);
            if (Mouse.LeftButton == MouseButtonState.Pressed) Navigate("Home");
        }
    }

    private void OnDeviceDoubleClick(object sender, MouseButtonEventArgs e) => Navigate("Home");
    private void OnDeviceKey(object sender, KeyEventArgs e)
    {
        if (e.Key != Key.Enter) return;
        Navigate("Home");
        DevicePickerButton.Focus();
        e.Handled = true;
    }

    private void OnDemoScenarioChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!_syncingControls && _demoBackend is not null && DemoScenarioCombo.SelectedItem is DemoScenario sc)
        {
            _demoBackend.ApplyScenario(sc);
            _vm.Refresh();
        }
    }

    private void OnRetryClick(object sender, RoutedEventArgs e) => _ = _vm.RefreshAsync();
    private void OnProfileHighQualityClick(object sender, RoutedEventArgs e)
    {
        if (_vm.IsLowLatencySelected) _vm.SetProfileImmediate(ListeningProfile.HighQuality);
    }

    private void OnProfileLowLatencyClick(object sender, RoutedEventArgs e)
    {
        if (_vm.IsHighQualitySelected) _vm.SetProfileImmediate(ListeningProfile.LowLatency);
    }

    private void OnCodecSelected(object sender, RoutedEventArgs e)
    {
        if (_syncingControls) return;
        if (sender is RadioButton item && Enum.TryParse<CodecChoice>(item.Tag?.ToString(), out var choice))
            _vm.DraftCodec = choice;
    }

    private void OnRate(object sender, RoutedEventArgs e)
    {
        if (_syncingControls) return;
        if (uint.TryParse((string)((RadioButton)sender).Tag, out uint rate)) _vm.DraftSampleRate = rate;
    }

    private void OnQuality(object sender, RoutedEventArgs e)
    {
        if (_syncingControls) return;
        string tag = (string)((RadioButton)sender).Tag;
        _vm.DraftAbrEnabled = tag == "Auto";
        if (Enum.TryParse<LdacQualityMode>(tag, out var quality)) _vm.DraftLdacQuality = quality;
    }

    private void OnApplyCodecClick(object sender, RoutedEventArgs e)
    {
        // Apply is now disabled. Without a new focus, the next Tab starts again at the top of the page.
        if (_vm.ApplyCodecPreferences(renegotiateNow: false)) ReconnectButton.Focus();
    }

    private void OnReconnectNowClick(object sender, RoutedEventArgs e)
    {
        string key = _vm.SelectedDeviceKey;
        var result = MessageBox.Show(
            this,
            "This connects the headset again, or renegotiates the stream if it is connected. Audio on this headset will briefly pause. Continue?",
            "Reconnect headset",
            MessageBoxButton.YesNo,
            MessageBoxImage.Information);
        if (result == MessageBoxResult.Yes && key == _vm.SelectedDeviceKey)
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
            $"Switch ONLY '{_vm.HeaderDeviceName}' to the Windows Audio Control driver?\n\n" +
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

    // Recovery path that needs neither the service nor a selected device (DESIGN.md).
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
            "Restore the Microsoft Bluetooth audio driver on every headset that uses the Windows Audio Control driver?\n\n" +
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
