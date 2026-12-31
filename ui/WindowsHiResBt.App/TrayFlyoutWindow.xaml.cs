using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

public partial class TrayFlyoutWindow : Window
{
    private readonly MainViewModel _vm;
    private readonly Action _openSettings;
    private readonly Action _dismiss;

    public TrayFlyoutWindow(MainViewModel vm, Action openSettings, Action dismiss)
    {
        InitializeComponent();
        _vm = vm;
        _openSettings = openSettings;
        _dismiss = dismiss;
        DataContext = _vm;
    }

    private void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
        {
            e.Handled = true;
            _dismiss();
        }
    }

    private void OnDeactivated(object sender, EventArgs e)
    {
        DeviceListPanel.Visibility = Visibility.Collapsed;
        Hide();
    }

    private void OnToggleDevicePicker(object sender, RoutedEventArgs e)
    {
        if (!_vm.HasDevices) return;
        DeviceListPanel.Visibility = DeviceListPanel.Visibility == Visibility.Visible
            ? Visibility.Collapsed
            : Visibility.Visible;
        if (DeviceListPanel.Visibility == Visibility.Visible)
        {
            FlyoutDeviceList.SelectedItem = _vm.Devices.FirstOrDefault(d => d.DeviceKey == _vm.SelectedDeviceKey);
            FlyoutDeviceList.Focus();
        }
    }

    private void OnDeviceSelected(object sender, SelectionChangedEventArgs e)
    {
        if (FlyoutDeviceList.SelectedItem is DeviceEntry dev && dev.DeviceKey != _vm.SelectedDeviceKey)
        {
            _vm.SelectDevice(dev.DeviceKey);
            DeviceListPanel.Visibility = Visibility.Collapsed;
        }
    }

    private void OnSelectHighQuality(object sender, RoutedEventArgs e)
    {
        if (_vm.IsLowLatencySelected) _vm.SetProfileImmediate(ListeningProfile.HighQuality);
    }

    private void OnSelectLowLatency(object sender, RoutedEventArgs e)
    {
        if (_vm.IsHighQualitySelected) _vm.SetProfileImmediate(ListeningProfile.LowLatency);
    }

    private void OnRetryService(object sender, RoutedEventArgs e)
    {
        _ = _vm.RefreshAsync();
    }

    private void OnOpenBluetoothSettings(object sender, RoutedEventArgs e)
    {
        App.LaunchSettingsUri("ms-settings:bluetooth");
    }

    private void OnOpenSoundSettings(object sender, RoutedEventArgs e)
    {
        App.LaunchSettingsUri("ms-settings:sound");
    }

    private void OnPicture(object sender, RoutedEventArgs e) => ((App)Application.Current).OpenDetails(true);
    private void OnCodecSettings(object sender, RoutedEventArgs e) => ((App)Application.Current).OpenDetails(false);

    private void OnOpenDeviceSettings(object sender, RoutedEventArgs e)
    {
        DeviceListPanel.Visibility = Visibility.Collapsed;
        _openSettings();
    }
}
