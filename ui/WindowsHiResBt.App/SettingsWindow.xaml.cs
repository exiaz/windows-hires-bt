using System.ComponentModel;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

public partial class SettingsWindow : Window
{
    private const double NarrowBreakpoint = 680.0;
    private readonly MainViewModel _vm;
    private readonly DemoServiceBackend? _demoBackend;
    private bool _syncingControls;
    private bool _showingNarrowDetail = true;

    public SettingsWindow(MainViewModel vm, DemoServiceBackend? demoBackend)
    {
        InitializeComponent();
        _vm = vm;
        _demoBackend = demoBackend;
        DataContext = _vm;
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

    private void OnRetryClick(object sender, RoutedEventArgs e) => _vm.Refresh();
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
        _vm.ApplyCodecPreferences(renegotiateNow: false);
    }

    private void OnReconnectNowClick(object sender, RoutedEventArgs e)
    {
        var result = MessageBox.Show(
            this,
            "Reconnecting renegotiates the Bluetooth A2DP stream and will briefly pause audio on this headset. Continue?",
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
        MessageBox.Show(
            this,
            $"Switching '{_vm.HeaderDeviceName}' to Windows Hi-res BT requires administrator elevation, applies only to this single Bluetooth audio sink instance, and briefly interrupts playback.\n\nBefore switching on hardware, save a PnP baseline with pnp_probe --save-baseline and verify target isolation.",
            "Switch driver (elevation required)",
            MessageBoxButton.OK,
            MessageBoxImage.Information);
    }

    private void OnRestoreDriverClick(object sender, RoutedEventArgs e)
    {
        MessageBox.Show(
            this,
            $"Restoring '{_vm.HeaderDeviceName}' to the Microsoft inbox BthA2dp driver requires administrator elevation and briefly interrupts playback.\n\nStandalone recovery remains available even if this app or service is stopped via pnp_probe --verify-baseline and Windows Device Manager rollback.",
            "Restore Windows driver (elevation required)",
            MessageBoxButton.OK,
            MessageBoxImage.Information);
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
