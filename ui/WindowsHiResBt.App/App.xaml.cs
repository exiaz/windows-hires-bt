using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Threading;
using Microsoft.Win32;
using WindowsHiResBt.App.Win32;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

public partial class App : Application
{
    public DevicePictures Pictures { get; } = new(Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "WindowsHiResBt", "Pictures"));
    private bool _loadedGlass;
    private TrayIconHost? _tray;
    private readonly AppIcons _icons = new();
    private MainViewModel? _vm; // The codec add-on.
    private AudioViewModel? _audio;
    private IAudioControl? _control;
    private DemoServiceBackend? _demoBackend;
    private DemoAudio? _demoAudio;
    private string? _demoFolder;
    private int _refreshQueued;
    private TrayFlyoutWindow? _flyout;
    private SettingsWindow? _settings;
    private DispatcherTimer? _pollTimer;
    private IntPtr _priorForeground = IntPtr.Zero;
    private EventWaitHandle? _openSettingsSignal;
    private long _flyoutToggledAt;

    protected override async void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        bool demoMode = false;
        bool openSettings = false;
        bool openFlyout = false;
        string pipeName = NamedPipeServiceBackend.DefaultPipeShortName;

        for (int i = 0; i < e.Args.Length; i++)
        {
            string arg = e.Args[i];
            if (arg.Equals("--demo", StringComparison.OrdinalIgnoreCase))
            {
                demoMode = true;
            }
            else if (arg.Equals("--open-settings", StringComparison.OrdinalIgnoreCase))
            {
                openSettings = true;
            }
            else if (arg.Equals("--open-flyout", StringComparison.OrdinalIgnoreCase))
            {
                openFlyout = true;
            }
            else if (arg.Equals("--pipe", StringComparison.OrdinalIgnoreCase) && i + 1 < e.Args.Length)
            {
                pipeName = e.Args[++i];
            }
        }

        // One tray icon per session. A second normal start only asks the first one to open Settings.
        if (!demoMode && pipeName == NamedPipeServiceBackend.DefaultPipeShortName)
        {
            _openSettingsSignal = new EventWaitHandle(false, EventResetMode.AutoReset, @"Local\WindowsHiResBt.OpenSettings", out bool firstInstance);
            if (!firstInstance)
            {
                if (openSettings)
                {
                    FluentWindowHelper.AllowOtherProcessToTakeForeground();
                    _openSettingsSignal.Set();
                }
                Shutdown();
                return;
            }
            ThreadPool.RegisterWaitForSingleObject(
                _openSettingsSignal, (_, _) => Dispatcher.BeginInvoke(() => ShowSettings()), null, Timeout.Infinite, executeOnlyOnce: false);
        }

        IServiceBackend backend = demoMode ? _demoBackend = new DemoServiceBackend() : new NamedPipeServiceBackend(pipeName);
        _vm = new MainViewModel(backend);
        _vm.ToastRequested += OnToastRequested;
        _vm.Refresh();
        string folder = demoMode ? StartDemo() : Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "WindowsHiResBt");
        _control = _demoAudio ?? (IAudioControl)new WindowsAudio();
        _audio = new AudioViewModel(_control, _vm, folder,
            demoMode ? () => new EqualizerApo(Path.Combine(folder, "EqualizerAPO"), _ => true) : EqualizerApo.Find)
        {
            HasAddon = demoMode || _vm.ServiceAvailable || File.Exists(Path.Combine(AppContext.BaseDirectory, "whbt_driver_ctl.exe")),
        };
        _audio.OpenRequested += target =>
        {
            if (target == "presets") ShowSettings("Presets");
            else LaunchSettingsUri("ms-settings:sound");
        };
        _control.Changed += OnAudioChanged;

        _tray = new TrayIconHost();
        _tray.LeftClick += OnTrayLeftClick;
        _tray.RightClick += OnTrayRightClick;
        SyncTrayIcon();

        SystemEvents.UserPreferenceChanged += OnUserPreferenceChanged;

        _pollTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2) };
        _pollTimer.Tick += (_, _) => _ = RefreshAsync();
        _pollTimer.Start();
        await RefreshAsync(); // The first window already shows the devices.

        if (openSettings)
        {
            ShowSettings();
        }
        else if (openFlyout)
        {
            ShowFlyout();
        }
    }

    // The demo has its own settings in a temporary folder, and a folder that stands for Equalizer APO.
    private string StartDemo()
    {
        _demoFolder = Path.Combine(Path.GetTempPath(), $"WindowsAudioControl-demo-{Environment.ProcessId}");
        string apo = Path.Combine(_demoFolder, "EqualizerAPO");
        Directory.CreateDirectory(apo);
        File.WriteAllText(Path.Combine(apo, "config.txt"), "Include: WindowsAudioControl.txt\r\n");
        PresetFile.In(_demoFolder).Save(DemoAudio.Presets);
        _demoAudio = new DemoAudio();
        return _demoFolder;
    }

    public void ApplyDemo(DemoScenario scenario)
    {
        _demoBackend?.ApplyScenario(scenario);
        _demoAudio?.Apply(scenario);
        _vm?.Refresh();
        _ = RefreshAsync();
    }

    // Windows calls this on its own thread, often many times for one change.
    private void OnAudioChanged()
    {
        if (Interlocked.Exchange(ref _refreshQueued, 1) == 0) Dispatcher.BeginInvoke(DispatcherPriority.Background, () =>
        {
            Interlocked.Exchange(ref _refreshQueued, 0);
            _ = RefreshAsync();
        });
    }

    private async Task RefreshAsync()
    {
        if (_vm is null || _audio is null) return;
        // The demo refreshes the codec state when it changes it.
        if (_demoBackend is null && _audio.HasAddon) await _vm.RefreshAsync();
        await _audio.RefreshAsync();
        SyncVisible();
        SyncTrayIcon();
    }

    protected override void OnExit(ExitEventArgs e)
    {
        SystemEvents.UserPreferenceChanged -= OnUserPreferenceChanged;
        _pollTimer?.Stop();
        Pictures.Stop();
        _tray?.Dispose();
        _audio?.Equalizer.Flush();
        if (_control is not null) _control.Changed -= OnAudioChanged;
        _control?.Dispose();
        try { if (_demoFolder is not null) Directory.Delete(_demoFolder, recursive: true); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
        // Exiting tray intentionally leaves WindowsHiResBtSvc running (DESIGN.md).
        base.OnExit(e);
    }

    private void OnUserPreferenceChanged(object? sender, UserPreferenceChangedEventArgs e)
    {
        Dispatcher.Invoke(() =>
        {
            SyncTrayIcon();
            if (_loadedGlass) FluentWindowHelper.UpdatePalette(Resources);
            if (_flyout is { IsVisible: true }) FluentWindowHelper.ApplyWindows11Chrome(_flyout, transientAcrylic: true);
            if (_settings is { IsVisible: true }) FluentWindowHelper.ApplyWindows11Chrome(_settings, transientAcrylic: false);
        });
    }

    private void PrepareWindow()
    {
        if (!_loadedGlass)
        {
            #pragma warning disable WPF0001 // Load Fluent resources only when the user opens UI.
            ThemeMode = ThemeMode.System;
            #pragma warning restore WPF0001
            FluentWindowHelper.UpdatePalette(Resources);
            Resources.MergedDictionaries.Add(new ResourceDictionary { Source = new Uri("/WindowsHiResBt;component/Glass.xaml", UriKind.Relative) });
            _loadedGlass = true;
        }
    }

    // Without a visible window, the app does not look for pictures and reads the state less often.
    private void SyncVisible()
    {
        if (_audio is null || _pollTimer is null) return;
        bool visible = _settings is { IsVisible: true, WindowState: not WindowState.Minimized } ||
                       _flyout is { IsVisible: true };
        if (visible)
        {
            Pictures.Observe(_audio.AllItems);
            _icons.Observe(_audio);
        }
        var interval = TimeSpan.FromMilliseconds(visible ? 500 : 2000);
        if (_pollTimer.Interval != interval) _pollTimer.Interval = interval;
    }

    private void SyncTrayIcon()
    {
        if (_audio is not null) _tray?.UpdateStatus(_audio.TrayTooltip, _audio.IsPlaying);
    }

    private void OnToastRequested(UiToastEvent toast)
    {
        Dispatcher.Invoke(() => _tray?.ShowNotification(toast.Title, toast.Body));
    }

    private void OnTrayLeftClick()
    {
        Dispatcher.Invoke(() =>
        {
            // The click takes focus first, which already hides an open flyout. Enter can arrive twice.
            if (Environment.TickCount64 - _flyoutToggledAt < 300) return;
            if (_flyout is { IsVisible: true })
            {
                DismissFlyout(restoreFocus: true);
            }
            else
            {
                ShowFlyout();
            }
        });
    }

    private void OnTrayRightClick()
    {
        Dispatcher.Invoke(() =>
        {
            PrepareWindow();
            var menu = new ContextMenu();
            if (_audio is not null)
            {
                _icons.Observe(_audio);
                foreach (var output in _audio.Outputs.Where(o => o.Connected)) menu.Items.Add(OutputEntry(_audio, output));
                if (menu.Items.Count > 0) menu.Items.Add(new Separator());
                foreach (var preset in _audio.Presets) menu.Items.Add(PresetEntry(_audio, preset));
                if (_audio.Presets.Count > 0) menu.Items.Add(new Separator());
            }
            var openSettings = new MenuItem { Header = "Open settings" };
            openSettings.Click += (_, _) => ShowSettings();
            menu.Items.Add(openSettings);

            if (_demoBackend is not null)
            {
                var demoMenu = new MenuItem { Header = "Demo scenarios" };
                foreach (DemoScenario sc in Enum.GetValues<DemoScenario>())
                {
                    var item = new MenuItem { Header = sc.ToString() };
                    item.Click += (_, _) => ApplyDemo(sc);
                    demoMenu.Items.Add(item);
                }
                menu.Items.Add(demoMenu);
            }

            var exitItem = new MenuItem { Header = "Exit tray" };
            exitItem.Click += (_, _) => Shutdown();
            menu.Items.Add(exitItem);
            menu.IsOpen = true;
            // Without a foreground window of this app, the menu stays open after a click outside it.
            if (PresentationSource.FromVisual(menu) is HwndSource source) FluentWindowHelper.RestoreForegroundWindow(source.Handle);
            menu.Focus(); // Arrow keys work at once.
        });
    }

    private MenuItem OutputEntry(AudioViewModel audio, DeviceItem output) =>
        Entry(audio, output, output.Title, output.Spoken, output.IsCurrent, "Thumb", () => audio.Select(output));

    private MenuItem PresetEntry(AudioViewModel audio, PresetItem preset) =>
        Entry(audio, preset, preset.Name, preset.Spoken, preset.IsApplied, "PresetIcon", () => audio.Apply(preset));

    private MenuItem Entry(AudioViewModel audio, object item, string name, string spoken, bool isChecked, string icon, Func<Task<bool>> run)
    {
        var entry = new MenuItem
        {
            Header = new TextBlock { Text = name }, // A plain text would use "_" as an access key.
            InputGestureText = isChecked ? "✓" : "", // The Fluent menu does not draw IsChecked next to an icon.
            Icon = new ContentControl { Content = item, ContentTemplate = (DataTemplate)Resources[icon], Width = 16, Height = 16, Focusable = false },
        };
        AutomationProperties.SetName(entry, spoken);
        entry.Click += async (_, _) =>
        {
            // No window shows the result here, so a failure needs a notification.
            if (!await run()) _tray?.ShowNotification(name, audio.Message);
        };
        return entry;
    }

    public void ShowFlyout()
    {
        if (_audio is null || _tray is null) return;
        PrepareWindow();
        _priorForeground = FluentWindowHelper.CaptureForegroundWindow();

        if (_flyout is null)
        {
            _flyout = new TrayFlyoutWindow(_audio, () => DismissFlyout(restoreFocus: true));
            _flyout.IsVisibleChanged += (_, _) => { _flyoutToggledAt = Environment.TickCount64; SyncVisible(); };
            _flyout.SizeChanged += (_, _) =>
            {
                if (_flyout.IsVisible) _tray.PositionFlyoutWindow(_flyout, _flyout.ActualWidth, _flyout.ActualHeight);
            };
        }

        _flyout.UpdateLayout();
        double width = _flyout.Width > 0 ? _flyout.Width : 344;
        double height = _flyout.ActualHeight > 0 ? _flyout.ActualHeight : 260;
        _tray.PositionFlyoutWindow(_flyout, width, height);
        _flyout.Show();
        FluentWindowHelper.ApplyWindows11Chrome(_flyout, transientAcrylic: true);
        _flyout.UpdateLayout();
        _tray.PositionFlyoutWindow(_flyout, _flyout.ActualWidth > 0 ? _flyout.ActualWidth : width,
                                   _flyout.ActualHeight > 0 ? _flyout.ActualHeight : height);
        _flyout.Activate();
    }

    public void DismissFlyout(bool restoreFocus)
    {
        if (_flyout is { IsVisible: true })
        {
            _flyout.Hide();
            if (restoreFocus && _priorForeground != IntPtr.Zero)
            {
                FluentWindowHelper.RestoreForegroundWindow(_priorForeground);
                _priorForeground = IntPtr.Zero;
            }
        }
    }

    public void OpenPicture(DeviceItem item)
    {
        ShowSettings("Home");
        _settings?.OpenPicture(item);
    }

    public void ShowSettings(string? page = null)
    {
        if (_audio is null) return;
        DismissFlyout(restoreFocus: false);

        if (_settings is null)
        {
            PrepareWindow();
            _settings = new SettingsWindow(_audio, _demoBackend);
            _settings.Closed += (_, _) => { _settings = null; SyncVisible(); };
            _settings.StateChanged += (_, _) => SyncVisible();
            _settings.IsVisibleChanged += (_, _) => SyncVisible();
            _settings.Show();
            FluentWindowHelper.ApplyWindows11Chrome(_settings, transientAcrylic: false);
        }
        else
        {
            if (_settings.WindowState == WindowState.Minimized) _settings.WindowState = WindowState.Normal;
            _settings.Show();
        }
        if (page is not null) _settings.Navigate(page);
        _settings.Activate();
    }

    public static void LaunchSettingsUri(string uri)
    {
        try
        {
            Process.Start(new ProcessStartInfo(uri) { UseShellExecute = true });
        }
        catch
        {
            // Ignore shell launch errors on restricted environments.
        }
    }
}
