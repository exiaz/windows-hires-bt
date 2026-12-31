using System.Diagnostics;
using System.IO;
using System.Windows;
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
    private MainViewModel? _vm;
    private DemoServiceBackend? _demoBackend;
    private TrayFlyoutWindow? _flyout;
    private SettingsWindow? _settings;
    private DispatcherTimer? _pollTimer;
    private IntPtr _priorForeground = IntPtr.Zero;
    private EventWaitHandle? _openSettingsSignal;
    private long _flyoutToggledAt;

    protected override void OnStartup(StartupEventArgs e)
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
                _openSettingsSignal, (_, _) => Dispatcher.BeginInvoke(ShowSettings), null, Timeout.Infinite, executeOnlyOnce: false);
        }

        IServiceBackend backend;
        if (demoMode)
        {
            _demoBackend = new DemoServiceBackend();
            backend = _demoBackend;
        }
        else
        {
            backend = new NamedPipeServiceBackend(pipeName);
        }

        _vm = new MainViewModel(backend);
        _vm.ToastRequested += OnToastRequested;
        _vm.PropertyChanged += (_, _) => SyncPictures();
        _vm.Refresh();

        _tray = new TrayIconHost();
        _tray.LeftClick += OnTrayLeftClick;
        _tray.RightClick += OnTrayRightClick;
        SyncTrayIcon();

        SystemEvents.UserPreferenceChanged += OnUserPreferenceChanged;

        _pollTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2) };
        _pollTimer.Tick += async (_, _) =>
        {
            if (_vm is null) return;
            // Demo mutations already refresh synchronously in their handlers.
            if (_demoBackend is null) await _vm.RefreshAsync();
            SyncPictures();
            SyncTrayIcon();
        };
        _pollTimer.Start();

        if (openSettings)
        {
            ShowSettings();
        }
        else if (openFlyout)
        {
            ShowFlyout();
        }
    }

    protected override void OnExit(ExitEventArgs e)
    {
        SystemEvents.UserPreferenceChanged -= OnUserPreferenceChanged;
        _pollTimer?.Stop();
        Pictures.Stop();
        _tray?.Dispose();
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

    private void SyncPictures()
    {
        if (_vm is null) return;
        bool visible = _settings is { IsVisible: true, WindowState: not WindowState.Minimized } ||
                       _flyout is { IsVisible: true };
        Pictures.Observe(_vm, visible);
        if (_pollTimer is null) return;
        var interval = TimeSpan.FromMilliseconds(visible ? 500 : 2000);
        if (_pollTimer.Interval != interval) _pollTimer.Interval = interval;
    }

    private void SyncTrayIcon()
    {
        if (_tray is null || _vm is null) return;
        _tray.UpdateStatus(_vm.TrayTooltip, _vm.HasLiveMetrics);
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
            var openSettings = new MenuItem { Header = "Open settings" };
            openSettings.Click += (_, _) => ShowSettings();
            menu.Items.Add(openSettings);

            if (_demoBackend is not null)
            {
                var demoMenu = new MenuItem { Header = "Demo scenarios" };
                foreach (DemoScenario sc in Enum.GetValues<DemoScenario>())
                {
                    var item = new MenuItem { Header = sc.ToString() };
                    item.Click += (_, _) =>
                    {
                        _demoBackend.ApplyScenario(sc);
                        _vm?.Refresh();
                        SyncTrayIcon();
                    };
                    demoMenu.Items.Add(item);
                }
                menu.Items.Add(demoMenu);
            }

            menu.Items.Add(new Separator());
            var exitItem = new MenuItem { Header = "Exit tray" };
            exitItem.Click += (_, _) => Shutdown();
            menu.Items.Add(exitItem);
            menu.IsOpen = true;
            // Without a foreground window of this app, the menu stays open after a click outside it.
            if (PresentationSource.FromVisual(menu) is HwndSource source) FluentWindowHelper.RestoreForegroundWindow(source.Handle);
            menu.Focus(); // Arrow keys work at once.
        });
    }

    public void ShowFlyout()
    {
        if (_vm is null || _tray is null) return;
        PrepareWindow();
        _priorForeground = FluentWindowHelper.CaptureForegroundWindow();

        if (_flyout is null)
        {
            _flyout = new TrayFlyoutWindow(_vm, ShowSettings, () => DismissFlyout(restoreFocus: true));
            _flyout.IsVisibleChanged += (_, _) => { _flyoutToggledAt = Environment.TickCount64; SyncPictures(); };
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

    public void OpenDetails(bool picture)
    {
        ShowSettings();
        if (picture) _settings?.OpenPicture();
        else _settings?.Navigate("Codec");
    }

    public void ShowSettings()
    {
        if (_vm is null) return;
        DismissFlyout(restoreFocus: false);

        if (_settings is null)
        {
            PrepareWindow();
            _settings = new SettingsWindow(_vm, _demoBackend);
            _settings.Closed += (_, _) => { _settings = null; SyncPictures(); };
            _settings.StateChanged += (_, _) => SyncPictures();
            _settings.IsVisibleChanged += (_, _) => SyncPictures();
            _settings.Show();
            FluentWindowHelper.ApplyWindows11Chrome(_settings, transientAcrylic: false);
        }
        else
        {
            if (_settings.WindowState == WindowState.Minimized) _settings.WindowState = WindowState.Normal;
            _settings.Show();
        }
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
