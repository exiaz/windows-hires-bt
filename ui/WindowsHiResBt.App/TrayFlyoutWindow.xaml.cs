using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

public partial class TrayFlyoutWindow : Window
{
    private readonly AudioViewModel _audio;
    private readonly Action _dismiss;
    private Button? _picking; // The button whose device list is open.

    public TrayFlyoutWindow(AudioViewModel audio, Action dismiss)
    {
        InitializeComponent();
        DataContext = _audio = audio;
        _dismiss = dismiss;
        ShowList(null);
    }

    private static App Main => (App)Application.Current;

    private void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key != Key.Escape) return;
        e.Handled = true;
        if (_picking is not null) CloseList();
        else _dismiss();
    }

    private void OnDeactivated(object sender, EventArgs e)
    {
        ShowList(null);
        Hide();
    }

    // ---- Device list ----

    private void OnPick(object sender, RoutedEventArgs e)
    {
        if (_picking == sender)
        {
            CloseList();
            return;
        }
        ShowList((Button)sender);
        Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => // The rows do not exist before the next layout.
        {
            var current = Choices.Items.Cast<DeviceItem>().FirstOrDefault(i => i.IsCurrent);
            if (Choices.ItemContainerGenerator.ContainerFromItem(current ?? Choices.Items[0]) is UIElement row)
                row.MoveFocus(new TraversalRequest(FocusNavigationDirection.First));
        });
    }

    private void CloseList()
    {
        var button = _picking;
        ShowList(null);
        UpdateLayout();
        button?.Focus();
    }

    // The list replaces the other controls, so the flyout needs no popup.
    private void ShowList(Button? button)
    {
        _picking = button;
        Choices.ItemsSource = button is null ? null : (button == InputButton ? _audio.Inputs : button == CallsButton ? _audio.CallOutputs : _audio.Outputs).ToList();
        Picking.Visibility = button is null ? Visibility.Collapsed : Visibility.Visible;
        Controls.Visibility = button is null ? Visibility.Visible : Visibility.Collapsed;
        MicWarning.Visibility = button == InputButton && _audio.MicWarning.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        OutputArrow.Text = button == OutputButton ? "\uE70E" : "\uE70D";
        FootIcon.Text = button is null ? "\uE713" : "\uE72B";
        FootText.Text = button is null ? "Settings  ›" : "Back";
    }

    private void OnPicked(object sender, RoutedEventArgs e)
    {
        var item = (DeviceItem)((FrameworkElement)sender).DataContext;
        _ = _picking == CallsButton ? _audio.SelectCalls(item) : _audio.Select(item);
        CloseList();
    }

    // ---- Other controls ----

    private void OnMute(object sender, RoutedEventArgs e) => _ = _audio.ToggleMute();
    private void OnMuteInput(object sender, RoutedEventArgs e) => _ = _audio.ToggleInputMute();
    private void OnApplyPreset(object sender, RoutedEventArgs e) => _ = _audio.Apply((PresetItem)((FrameworkElement)sender).DataContext);
    private void OnOpenSoundSettings(object sender, RoutedEventArgs e) => App.LaunchSettingsUri("ms-settings:sound");
    private void OnPicture(object sender, RoutedEventArgs e) => Main.OpenPicture(_audio.Output);
    private void OnEqualizer(object sender, RoutedEventArgs e) => Main.ShowSettings("Equalizer");

    private void OnFoot(object sender, RoutedEventArgs e)
    {
        if (_picking is not null) CloseList();
        else Main.ShowSettings("Home");
    }
}
