using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Threading;
using WindowsHiResBt.App.Win32;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

public partial class SettingsWindow : Window
{
    private static readonly string[] Pages = ["Home", "Presets", "Apps", "Equalizer", "Codec", "Diagnostics", "Settings"];
    private static readonly string Version = typeof(App).Assembly.GetName().Version?.ToString(3) ?? "";
    private readonly AudioViewModel _audio;
    private readonly MainViewModel _vm; // The codec add-on.
    private readonly DemoServiceBackend? _demoBackend;
    private readonly DispatcherTimer _meter = new() { Interval = TimeSpan.FromMilliseconds(100) };
    private bool _syncingControls, _readingLevel;
    private string _page = "Home";
    private static DevicePictures Pictures => ((App)Application.Current).Pictures;

    public SettingsWindow(AudioViewModel audio, DemoServiceBackend? demoBackend)
    {
        InitializeComponent();
        _audio = audio;
        _vm = audio.Codec;
        _demoBackend = demoBackend;
        DataContext = audio;
        Width = Math.Min(Width, SystemParameters.WorkArea.Width);
        Height = Math.Min(Height, SystemParameters.WorkArea.Height); // 1920x1080 at 150% has 672 DIP.
        AutoPictures.IsChecked = Pictures.Enabled;
        OpenAtSignIn.IsChecked = SignIn.Enabled;
        VersionText.Content = Version;
        Tiles.ItemsSource = new CompositeCollection { new CollectionContainer { Collection = audio.Presets }, "New" };
        ShowPresetName();
        _vm.PropertyChanged += OnCodecChanged;
        _audio.PropertyChanged += OnAudioChanged;
        _meter.Tick += OnMeter;
        IsVisibleChanged += (_, _) => UpdateMeter();
        StateChanged += (_, _) => UpdateMeter();

        if (_demoBackend is not null)
        {
            DemoScenarioCombo.Visibility = Visibility.Visible;
            DemoScenarioCombo.ItemsSource = Enum.GetValues<DemoScenario>();
            _syncingControls = true;
            DemoScenarioCombo.SelectedIndex = 0;
            _syncingControls = false;
        }

        SyncCodecControls();
        UpdateResponsiveLayout();
    }

    protected override void OnClosed(EventArgs e)
    {
        _meter.Stop();
        _vm.PropertyChanged -= OnCodecChanged;
        _audio.PropertyChanged -= OnAudioChanged;
        base.OnClosed(e);
    }

    private void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape && _page != "Home" && !Picker.AnyOpen)
        {
            Navigate("Home");
            OutputPicker.Focus();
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
        double width = ActualWidth > 0 ? ActualWidth : Width;
        bool medium = width < 782, narrow = width < 622;
        Rail.Width = new GridLength(width < 680 ? 57 : 82);
        AppTitle.Visibility = width < 680 && _demoBackend is not null ? Visibility.Collapsed : Visibility.Visible;

        Hero.Margin = narrow ? new(18, 16, 14, 16) : new(28, 14, 20, 14);
        Hero.MinHeight = narrow ? 0 : 215;
        ArtColumn.Width = narrow ? new(96) : new(.59, GridUnitType.Star);
        Art.Height = narrow ? 120 : 215;
        OutputPicker.FontSize = narrow ? 19 : 32;
        // In a narrow window the volume uses the full width, below the picture.
        var volumeParent = narrow ? (Panel)Hero : HeroText;
        if (VolumeRow.Parent != volumeParent)
        {
            ((Panel)VolumeRow.Parent).Children.Remove(VolumeRow);
            volumeParent.Children.Add(VolumeRow);
        }
        Cards.Columns = narrow ? 1 : 3;
        foreach (Border card in Cards.Children) card.MinHeight = narrow ? 0 : 130;

        DockPanel.SetDock(PresetsTitle, medium ? Dock.Top : Dock.Left);
        PresetsTitle.Margin = medium ? new(0, 2, 0, 10) : new(0, 0, 16, 0);
        PresetBar.HorizontalAlignment = medium ? HorizontalAlignment.Stretch : HorizontalAlignment.Right;
        PresetButtons.Tag = narrow ? "Narrow" : "";
        AppRows.Tag = medium ? "Narrow" : "";
        Tiles.Tag = Math.Max(2, (int)((width - (width < 680 ? 57 : 82) - 28) / 121));
        PresetRows.Tag = medium ? 1 : 2;

        DockPanel.SetDock(BandFields, medium ? Dock.Bottom : Dock.Right);
        DockPanel.SetDock(Preamp, narrow ? Dock.Bottom : Dock.Right);
        Preamp.Margin = narrow ? new(2, 8, 0, 0) : new(12, 0, 0, 0);
        BandFields.Margin = medium ? new(0, 12, 0, 0) : new();
        BandFields.Orientation = narrow ? Orientation.Vertical : Orientation.Horizontal;
        BandNumbers.Margin = narrow ? new(-14, 12, 0, 0) : new();
        PresetName.Width = narrow ? double.NaN : 260;
        PresetName.HorizontalAlignment = narrow ? HorizontalAlignment.Stretch : HorizontalAlignment.Left;

        HeadsetPicker.MaxWidth = narrow ? Math.Max(110, width - 290) : 230;
        Grid.SetRow(CodecStatus, medium ? 1 : 0);
        Grid.SetColumn(CodecStatus, medium ? 0 : 1);
        Grid.SetColumnSpan(CodecStatus, medium ? 3 : 1);
        CodecStatus.TextAlignment = medium ? TextAlignment.Left : TextAlignment.Right;
        CodecStatus.Margin = medium ? new(0, 6, 0, 0) : new();
        CodecCards.Columns = medium ? 2 : 4;
        foreach (var options in new[] { RateOptions, QualityOptions })
        {
            DockPanel.SetDock((UIElement)((DockPanel)options.Parent).Children[0], narrow ? Dock.Top : Dock.Left);
            options.HorizontalAlignment = narrow ? HorizontalAlignment.Stretch : HorizontalAlignment.Right;
            foreach (RadioButton option in options.Children)
            {
                option.FontSize = narrow ? 12.5 : 14;
                option.Padding = narrow ? new(4, 8, 4, 8) : new(14, 8, 14, 8);
            }
        }
        DockPanel.SetDock(ProfileBar, medium ? Dock.Bottom : Dock.Right);
        ProfileBar.Margin = medium ? new(0, 12, 0, 0) : new();
    }

    // ---- Pages ----

    private void OnNavigate(object sender, RoutedEventArgs e)
    {
        string page = (string)((RadioButton)sender).Tag;
        if (IsLoaded && page != _page) Navigate(page);
    }

    public void Navigate(string page)
    {
        if (page == "Codec" && !_audio.HasAddon) page = "Home";
        _page = page;
        if (page == "Codec" && AptLogo.Source is null)
            AptLogo.Source = (System.Windows.Media.ImageSource)Application.LoadComponent(new Uri("/WindowsHiResBt;component/Assets/AptX.xaml", UriKind.Relative));
        foreach (string name in Pages)
        {
            ((FrameworkElement)FindName(name + "Page")).Visibility = name == page ? Visibility.Visible : Visibility.Collapsed;
            ((RadioButton)FindName(name + "Nav")).IsChecked = name == page;
        }
        CodecNote.Visibility = page is "Codec" or "Settings" ? Visibility.Visible : Visibility.Collapsed;
        AudioNote.Visibility = page is "Codec" or "Settings" or "Diagnostics" ? Visibility.Collapsed : Visibility.Visible;
        Body.ScrollToTop();
        UpdateMeter();
    }

    private void OnAudioChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(AudioViewModel.Edited)) ShowPresetName();
    }

    private void OnCodecChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (string.IsNullOrEmpty(e.PropertyName) || e.PropertyName is nameof(MainViewModel.DraftCodec)
            or nameof(MainViewModel.DraftAbrEnabled) or nameof(MainViewModel.DraftSampleRate) or nameof(MainViewModel.DraftLdacQuality))
            SyncCodecControls();
    }

    private void SyncCodecControls()
    {
        _syncingControls = true;
        try
        {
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

    private void OnDemoScenarioChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!_syncingControls && DemoScenarioCombo.SelectedItem is DemoScenario scenario) ((App)Application.Current).ApplyDemo(scenario);
    }

    // ---- Home ----

    private void OnDevicePicked(Picker sender, object item) => _ = _audio.Select((DeviceItem)item);
    private void OnCallsPicked(Picker sender, object item) => _ = _audio.SelectCalls((DeviceItem)item);
    private void OnMute(object sender, RoutedEventArgs e) => _ = _audio.ToggleMute();
    private void OnMuteInput(object sender, RoutedEventArgs e) => _ = _audio.ToggleInputMute();
    private void OnApplyPreset(object sender, RoutedEventArgs e) => _ = _audio.Apply((PresetItem)((FrameworkElement)sender).DataContext);

    // The level is only visible on Home, so nothing reads it on the other pages or in a hidden window.
    private void UpdateMeter() => _meter.IsEnabled = IsVisible && WindowState != WindowState.Minimized && _page == "Home";

    private async void OnMeter(object? sender, EventArgs e)
    {
        if (_readingLevel) return;
        _readingLevel = true;
        try { Meter.Push(_audio.InputMuted ? 0 : await _audio.ReadLevelAsync()); }
        finally { _readingLevel = false; }
    }

    // ---- Presets ----

    // Not a binding: the regular refresh would replace a name while the user types it.
    private void ShowPresetName() => PresetName.Text = _audio.Edited?.Name ?? "";
    private void OnEditPreset(object sender, RoutedEventArgs e) => _audio.Edit((PresetItem)((FrameworkElement)sender).DataContext);
    private void OnNewPreset(object sender, RoutedEventArgs e)
    {
        _audio.AddPreset();
        PresetName.Focus();
        PresetName.SelectAll();
    }

    private void OnRename(object sender, KeyboardFocusChangedEventArgs e) => _audio.Rename(PresetName.Text);
    private void OnRenameKey(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) _audio.Rename(PresetName.Text);
    }

    private void OnUseCurrentSetup(object sender, RoutedEventArgs e) => _audio.UseCurrentSetup();
    private void OnPresetPart(Picker sender, object item) => ((PresetRow)sender.DataContext).Choose((Choice)item);
    private void OnApplyEdited(object sender, RoutedEventArgs e)
    {
        if (_audio.Edited is { } preset) _ = _audio.Apply(preset);
    }
    private void OnDeletePreset(object sender, RoutedEventArgs e) => _audio.DeleteEdited();

    // ---- Apps ----

    private void OnMuteApp(object sender, RoutedEventArgs e) => _ = _audio.ToggleAppMute((AppItem)((FrameworkElement)sender).DataContext);
    private void OnAppOutput(Picker sender, object item) => _ = _audio.SelectAppOutput((AppItem)sender.DataContext, (string)((Choice)item).Value!);
    private void OnResetApps(object sender, RoutedEventArgs e) => _ = _audio.ResetApps();

    // ---- Equalizer ----

    private void OnEqualizer(object sender, RoutedEventArgs e) => TurnEqualizer(!_audio.Equalizer.On);
    private void OnEqualizerOn(object sender, RoutedEventArgs e) => TurnEqualizer(true);
    private void OnEqualizerOff(object sender, RoutedEventArgs e) => TurnEqualizer(false);
    private void TurnEqualizer(bool on)
    {
        // config.txt belongs to the user, and other programs can also use it.
        if (on && _audio.Equalizer.NeedsConsent && MessageBox.Show(
            this,
            "Windows Audio Control adds one line to the file config.txt of Equalizer APO. The line loads the profiles of this app.\n\n" +
            "The app first saves a copy of config.txt in the same folder. Continue?",
            "Set up the equalizer",
            MessageBoxButton.YesNo,
            MessageBoxImage.Question) != MessageBoxResult.Yes) return;
        _audio.TurnEqualizer(on);
    }

    private void OnSetUpEqualizer(object sender, RoutedEventArgs e) => Navigate("Equalizer");
    private void OnDownloadEqualizer(object sender, RoutedEventArgs e) => App.LaunchSettingsUri("https://sourceforge.net/projects/equalizerapo/");
    private void OnCheckEqualizer(object sender, RoutedEventArgs e)
    {
        CheckResult.Text = "";
        _audio.Equalizer.Check();
        if (!_audio.Equalizer.Installed) CheckResult.Text = "Equalizer APO was not found on this PC.";
    }

    private void OnHomeProfilePicked(Picker sender, object item)
    {
        if (_audio.HasOutput) _audio.ChooseProfile(_audio.Output, (string)item);
    }
    private void OnEqualizerOutput(Picker sender, object item) => _audio.Equalizer.Output = (DeviceItem)item;
    private void OnProfilePicked(Picker sender, object item)
    {
        if (_audio.Equalizer.Output is { } output) _audio.ChooseProfile(output, (string)item);
    }
    private void OnBandType(Picker sender, object item)
    {
        if (_audio.Equalizer.Band is { } band) band.TypeName = (string)item;
    }

    // ---- Settings ----

    private void OnOpenAtSignIn(object sender, RoutedEventArgs e)
    {
        try { SignIn.Enabled = !SignIn.Enabled; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.Security.SecurityException)
        {
            MessageBox.Show(this, "Windows did not change this setting.", "Open at sign-in");
        }
        OpenAtSignIn.IsChecked = SignIn.Enabled;
    }

    private void OnAutoPictures(object sender, RoutedEventArgs e)
    {
        try { Pictures.SetEnabled(!Pictures.Enabled); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            MessageBox.Show(this, "Cannot save the picture preference.", "Device picture");
        }
        AutoPictures.IsChecked = Pictures.Enabled;
    }

    private void OnOutputPicture(object sender, RoutedEventArgs e) => OpenPicture(_audio.Output);
    private void OnInputPicture(object sender, RoutedEventArgs e) => OpenPicture(_audio.Input);
    public void OpenPicture(DeviceItem item)
    {
        if (item.Device is not null) new PictureWindow(item, Pictures) { Owner = this }.ShowDialog();
    }

    // ---- Codec add-on ----

    private void OnHeadsetPicked(Picker sender, object item) => _vm.SelectDevice(((DeviceEntry)item).DeviceKey);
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
        string redacted = _audio.GetDiagnostics(Version);
        var dialog = new DiagnosticsPreviewWindow(redacted) { Owner = this };
        dialog.ShowDialog();
    }

    private void OnOpenSoundSettings(object sender, RoutedEventArgs e) => App.LaunchSettingsUri("ms-settings:sound");
    private void OnOpenBluetoothSettings(object sender, RoutedEventArgs e) => App.LaunchSettingsUri("ms-settings:bluetooth");
}
