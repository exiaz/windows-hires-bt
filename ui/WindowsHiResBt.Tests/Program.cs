using System.Diagnostics;
using System.IO.Pipes;
using WindowsHiResBt.Core;

int checks = 0;
int failures = 0;

void Check(bool ok, string expr, [System.Runtime.CompilerServices.CallerLineNumber] int line = 0)
{
    checks++;
    if (!ok)
    {
        failures++;
        Console.Error.WriteLine($"FAIL line {line}: {expr}");
    }
}

// 1. Verify all 9 DESIGN.md states, exact microcopy, notification dedup, and fast device switching.
void TestDesignStatesAndNotifications()
{
    var demo = new DemoServiceBackend();
    var vm = new MainViewModel(demo);
    var toasts = new List<UiToastEvent>();
    vm.ToastRequested += t => toasts.Add(t);

    // Streaming LDAC (initial connect -> 0 notifications).
    demo.ApplyScenario(DemoScenario.StreamingLdac);
    Check(vm.Refresh(), "initial refresh");
    Check(vm.HasLiveMetrics && vm.LiveLdac && !vm.LiveHiRes, "LDAC at 48 kHz does not claim Hi-Res");
    Check(vm.Bitrate == "660" && vm.SampleRate == "48" && vm.Buffer == "40", "device and tray metric cards");
    Check(vm.PrimaryStatusLine == "Streaming · LDAC", "streaming LDAC label");
    Check(vm.SecondaryMetricsLine == "48 kHz · 660 kbps target · Auto", "streaming LDAC metrics");
    Check(vm.CanControlProfile && vm.CanEditCodecPrefs && vm.IsCustomDriverBound, "custom driver controls enabled");
    Check(toasts.Count == 0, "0 notifications on initial connect");

    // ABR bitrate drop -> updates metrics, emits 0 notifications!
    demo.ApplyScenario(DemoScenario.AbrBitrateDrop);
    Check(vm.Refresh(), "ABR refresh");
    Check(vm.SecondaryMetricsLine == "48 kHz · 330 kbps target · Auto", "ABR drop metrics");
    Check(toasts.Count == 0, "0 notifications on ABR bitrate swing");

    // Confirmed LDAC -> SBC fallback -> emits EXACTLY 1 notification!
    demo.ApplyScenario(DemoScenario.FallbackLdacToSbc);
    Check(vm.Refresh(), "fallback refresh");
    Check(vm.PrimaryStatusLine == "Streaming · SBC", "fallback active codec");
    Check(!vm.LiveLdac && !vm.LiveHiRes && vm.CodecLabel.StartsWith("SBC"), "SBC removes both LDAC badges");
    Check(vm.ShowFallbackBanner && vm.FallbackReasonText.Contains("LDAC"), "fallback reason shown");
    Check(toasts.Count == 1, "exactly 1 notification on confirmed codec switch");
    Check(toasts[0].Title == "EDIFIER WH950NB switched from LDAC to SBC", "exact notification title");

    // Subsequent refreshes must not duplicate notification.
    Check(vm.Refresh(), "post-fallback refresh");
    Check(toasts.Count == 1, "no duplicate notification");

    // Connected Idle.
    demo.ApplyScenario(DemoScenario.ConnectedIdle);
    Check(vm.Refresh(), "idle refresh");
    Check(vm.PrimaryStatusLine == "Connected · Idle", "connected idle label");

    // Stream open before the first audio packet is not "Disconnected".
    demo.ApplyScenario(DemoScenario.StreamingNoAudio);
    Check(vm.Refresh(), "open stream refresh");
    Check(vm.PrimaryStatusLine == "Connected · Idle", "open stream without audio label");
    Check(vm.SecondaryMetricsLine == "Ready for audio playback", "open stream without audio metrics");

    // Pending renegotiation keeps active codec visible.
    demo.ApplyScenario(DemoScenario.PendingRenegotiation);
    Check(vm.Refresh(), "pending refresh");
    Check(vm.PrimaryStatusLine.StartsWith("LDAC requested · Reconnect required", StringComparison.Ordinal), "pending label");
    Check(vm.PrimaryStatusLine.Contains("SBC"), "old active codec still visible");

    // Windows default driver -> never infers AAC, disables custom profile/codec controls.
    demo.ApplyScenario(DemoScenario.WindowsDefaultUnknown);
    Check(vm.Refresh(), "windows default refresh");
    Check(vm.PrimaryStatusLine == "Windows default · Active codec unknown", "unknown codec label");
    Check(!vm.CanControlProfile && !vm.CanEditCodecPrefs && vm.IsWindowsDefaultBound, "controls disabled on MS driver");
    Check(toasts.Count == 1, "0 notifications on device switch");

    // HFP call active -> explicit Hands-free explanation.
    demo.ApplyScenario(DemoScenario.HfpCallActive);
    Check(vm.Refresh(), "HFP refresh");
    Check(vm.PrimaryStatusLine == "Hands-free audio active", "HFP label");
    Check(!vm.HasLiveMetrics && vm.Buffer == "—", "no stereo buffer during a call");
    Check(vm.ShowHfpBanner && vm.SecondaryMetricsLine.Contains("call ends"), "HFP explanation");

    // Empty state -> clears previous session metrics.
    demo.ApplyScenario(DemoScenario.NoBluetoothDevice);
    Check(vm.Refresh(), "empty refresh");
    Check(vm.ShowEmptyState && vm.PrimaryStatusLine == "No Bluetooth audio device connected", "empty state label");

    // Service unavailable -> stops stale live metrics, clears snapshot.
    demo.ApplyScenario(DemoScenario.StreamingLdac);
    Check(vm.Refresh(), "back to streaming");
    demo.ApplyScenario(DemoScenario.ServiceUnavailable);
    Check(!vm.Refresh(), "service offline returns false");
    Check(!vm.ServiceAvailable && vm.CurrentSnapshot is null, "stale snapshot cleared on offline");
    Check(vm.PrimaryStatusLine == "Audio service unavailable", "service unavailable label");
    Check(vm.Bitrate == "—" && vm.SampleRate == "—" && !vm.LiveLdac, "offline clears metrics and logos");
    Check(!vm.ShowPrimaryStatus && !vm.ShowSimulationBanner, "offline text is not repeated");

    // Fast device switching cancels dirty edits and preserves per-device preferences!
    demo.ApplyScenario(DemoScenario.StreamingLdac);
    Check(vm.Refresh(), "restore streaming");
    Check(vm.SetProfileImmediate(ListeningProfile.LowLatency), "immediate profile switch");
    Check(vm.Buffer == "20", "low latency buffer");
    Check(vm.IsLowLatencySelected, "WH950NB is LowLatency");
    vm.DraftCodec = CodecChoice.SbcDualChannel;
    Check(vm.HasUnsavedChanges, "draft marked dirty");

    // Switch to Galaxy Buds -> dirty draft cancels, WH950NB profile stays preserved when switching back.
    Check(vm.SelectDevice("dev_sim_buds"), "switch to buds");
    Check(!vm.HasUnsavedChanges, "dirty edits cancelled on device switch");
    Check(vm.IsHighQualitySelected, "buds kept own HighQuality profile");
    Check(vm.SelectDevice("dev_sim_wh950nb"), "switch back to WH950NB");
    Check(vm.IsLowLatencySelected && vm.DraftCodec == CodecChoice.Ldac, "WH950NB prefs preserved and unapplied draft discarded");

    // Diagnostics preview contains redacted header.
    string diag = vm.GetRedactedDiagnosticsPreview();
    Check(diag.Contains("Redacted", StringComparison.OrdinalIgnoreCase), "redacted diagnostics preview");
}

// 2. Background polling: it must not block the caller, lose a toast, or undo a newer user action.
async Task TestBackgroundRefresh()
{
    var demo = new DemoServiceBackend();
    var gated = new GatedBackend(demo);
    var vm = new MainViewModel(gated);
    var toasts = new List<UiToastEvent>();
    vm.ToastRequested += t => toasts.Add(t);
    demo.ApplyScenario(DemoScenario.StreamingLdac);
    vm.Refresh();
    Check(vm.ShowSimulationBanner && vm.ShowPrimaryStatus, "simulated session is labelled");
    int repaints = 0;
    vm.PropertyChanged += (_, _) => repaints++;
    await vm.RefreshAsync();
    Check(repaints == 0, "an unchanged poll does not refresh all WPF bindings");
    gated.HighResolution = true;
    await vm.RefreshAsync();
    Check(vm.LiveHiRes && vm.SampleRate == "96" && vm.Bitrate == "990", "Hi-Res badge for matching source and encoder");
    gated.HighResolution = false;
    await vm.RefreshAsync();
    Check(!vm.LiveHiRes, "remove Hi-Res when the rate falls");

    demo.ApplyScenario(DemoScenario.FallbackLdacToSbc);
    gated.HoldNextPoll();
    var clock = Stopwatch.StartNew();
    var pending = vm.RefreshAsync();
    Check(clock.ElapsedMilliseconds < 200 && !pending.IsCompleted, "a slow service does not block the caller");
    Check(gated.PollRead.Wait(5000), "background poll read the old state");
    Check(vm.SetProfileImmediate(ListeningProfile.LowLatency), "user action during a slow poll");
    gated.Release.Set();
    await pending;
    Check(vm.IsLowLatencySelected, "older poll result does not undo the user action");
    Check(toasts.Count == 1, "toast from the discarded poll is kept");

    // A restarted service counts session and sequence numbers from the start again.
    demo.ApplyScenario(DemoScenario.ConnectedIdle);
    gated.RestartedService = true;
    await vm.RefreshAsync();
    Check(vm.PrimaryStatusLine == "Connected · Idle", "status after a service restart is not ignored");
}

// 3. A missing or stuck service must fail fast.
void TestUnreachableService()
{
    string name = $"WhbtUiStuck_{Environment.ProcessId}";
    var clock = Stopwatch.StartNew();
    Check(!new NamedPipeServiceBackend(name).TryGetStatus(out _, out var status) && status == IpcStatus.NotReady, "missing service is not ready");
    Check(clock.ElapsedMilliseconds < 500, "missing service is reported at once");

    using var stuck = new NamedPipeServerStream(name, PipeDirection.InOut, 1, PipeTransmissionMode.Message, PipeOptions.Asynchronous);
    _ = stuck.WaitForConnectionAsync();
    clock.Restart();
    var call = Task.Run(() => new NamedPipeServiceBackend(name, timeoutMs: 300).TryGetStatus(out _, out _));
    Check(call.Wait(5000) && !call.Result, "stuck service ends in a timeout");
    Check(clock.ElapsedMilliseconds >= 250, "stuck service got its full timeout");
}

// 4. Live cross-language C# NamedPipeServiceBackend <-> C++ whbt_svc.exe interop test!
void TestLiveCppIpcInterop(string svcExePath)
{
    string pipeShort = $"WhbtUiInterop_{Environment.ProcessId}";
    string pipeFull = $@"\\.\pipe\{pipeShort}";

    using var proc = Process.Start(new ProcessStartInfo
    {
        FileName = svcExePath,
        Arguments = $"--console --sim --no-persist --pipe {pipeFull}",
        UseShellExecute = false,
        CreateNoWindow = true,
        RedirectStandardOutput = true,
        RedirectStandardError = true,
    });
    Check(proc is not null, "started whbt_svc.exe");
    if (proc is null) return;

    try
    {
        var backend = new NamedPipeServiceBackend(pipeShort, timeoutMs: 2000);
        var vm = new MainViewModel(backend);
        var toasts = new List<UiToastEvent>();
        vm.ToastRequested += t => toasts.Add(t);

        bool connectedStreaming = false;
        for (int i = 0; i < 60; i++)
        {
            if (vm.Refresh() &&
                vm.CurrentSnapshot is { State: ConnectionState.Streaming, ActiveCodec: A2dpCodec.Ldac, HasLastGood: true })
            {
                connectedStreaming = true;
                break;
            }
            Thread.Sleep(50);
        }
        Check(connectedStreaming, "C# client received live Streaming LDAC snapshot from C++ whbt_svc");
        Check(vm.Devices.Count == 2, "C# parsed 2 DeviceEntry records from C++ ListDevices");
        Check(vm.Devices[0].ToString() == "WH950NB (Simulated), Windows Audio Control driver", "Screen readers get the device name and driver, not raw record data");
        Check(vm.CurrentSnapshot?.PeerSupportsAac == true && vm.CurrentSnapshot?.PeerDelay100Us == 1500, "C# parsed PeerCapabilities and 150ms delay report");
        Check(toasts.Count == 0, "0 notifications on live connect");

        // Immediate profile switch over Named Pipe IPC.
        Check(vm.SetProfileImmediate(ListeningProfile.LowLatency), "C# SetProfile LowLatency -> C++");
        Check(vm.IsLowLatencySelected, "C++ confirmed LowLatency profile");

        // Switch LDAC -> SBC Dual Channel (XQ 492 kbps) via C# SetPreferences + Reconnect.
        vm.DraftCodec = CodecChoice.SbcDualChannel;
        Check(vm.ApplyCodecPreferences(renegotiateNow: true), "C# SetPreferences SBC-XQ -> C++");

        bool sbcActive = false;
        for (int i = 0; i < 60; i++)
        {
            if (vm.Refresh() &&
                vm.CurrentSnapshot is { State: ConnectionState.Streaming, ActiveCodec: A2dpCodec.Sbc })
            {
                sbcActive = true;
                break;
            }
            Thread.Sleep(50);
        }
        Check(sbcActive, "C++ renegotiated to SBC-XQ and reported back to C#");
        Check(vm.CurrentSnapshot?.TargetBitrateKbps == 492, "C# read 492 kbps SBC-XQ target bitrate");
        Check(toasts.Count == 1 && toasts[0].Title.Contains("LDAC to SBC"), "C# received exactly 1 deduplicated LDAC->SBC toast");

        // Rollback to last working LDAC config over IPC.
        Check(vm.RollbackLastGood(), "C# RollbackLastGood -> C++");
        bool ldacBack = false;
        for (int i = 0; i < 60; i++)
        {
            if (vm.Refresh() &&
                vm.CurrentSnapshot is { State: ConnectionState.Streaming, ActiveCodec: A2dpCodec.Ldac })
            {
                ldacBack = true;
                break;
            }
            Thread.Sleep(50);
        }
        Check(ldacBack, "C++ rolled back to LDAC cleanly");
        vm.DraftCodec = CodecChoice.SbcDualChannel;
        Check(vm.ApplyCodecPreferences(renegotiateNow: true), "repeat LDAC to SBC in the same session");
        for (int i = 0; i < 60 && toasts.Count < 3; i++)
        {
            Thread.Sleep(50);
            vm.Refresh();
        }
        Check(toasts.Count == 3 && toasts[2].Title.Contains("LDAC to SBC"), "one toast for each real transition");

        // Redacted diagnostics text over IPC.
        string diag = vm.GetRedactedDiagnosticsPreview();
        Check(diag.Contains("Sink #1") && !diag.Contains("SIM_WH950NB_01"), "C# received redacted diagnostics from C++");
    }
    finally
    {
        if (!proc.HasExited)
        {
            proc.Kill(entireProcessTree: true);
            proc.WaitForExit(3000);
        }
    }
}

void TestPictureQueries()
{
    Check(PictureSearch.Model("Headphones (EDIFIER WH950NB)") == "WH950NB", "bundled headset");
    Check(PictureSearch.Model("Galaxy Buds3 FE (A11B)") == "Galaxy Buds3 FE", "bundled earbuds");
    Check(PictureSearch.Model("Eli's AirPods Pro") == "AirPods Pro", "omit owner");
    Check(PictureSearch.Model("WH-1000XM5 01:02:03:04:05:06") == "Sony WH-1000XM5", "omit address");
    Check(PictureSearch.Model("Home office speakers") is null, "do not send arbitrary display names");
    Check(PictureSearch.Model("USB\\VID_1234&PID_5555") is null, "do not send hardware IDs");
    Check(PictureSearch.Model("Galaxy Buds3 FE2") is null, "do not match a different generation");
    Check(PictureSearch.Model("JBL Tune 510BT") == "JBL Tune 510BT", "model number");
    Check(PictureSearch.Model("Headphones (Eli's Buds3 FE)") == "Galaxy Buds3 FE", "earbuds without the brand, omit owner");
    Check(PictureSearch.Model("Eli's Buds") is null, "earbuds without a model");

    // Outputs and inputs on USB: the name comes from the device.
    foreach (var (name, query) in new (string, string?)[]
    {
        ("3- MSI GV60 Streaming Mic", "MSI GV60"), ("GameDAC Hi-Res", "GameDAC"), ("Yeti Stereo Microphone", "Blue Yeti"),
        ("HD Pro Webcam C920", "Logitech C920"), ("Scarlett 2i2 USB", "Scarlett 2i2"), ("Elgato Wave:3", "Elgato Wave:3"),
        ("USB Audio Device", null), ("High Definition Audio Device", null), ("Realtek(R) Audio", null), ("Senary Audio", null),
        ("USB PnP Sound Device", null), ("Mic 0123456789AB", null), (@"USB\VID_1234&PID_5555", null), ("", null),
    })
        Check(PictureSearch.Product(name) == query, $"product query for '{name}' is '{PictureSearch.Product(name)}'");
    Check(new AudioDevice("", "Eli's desk (HyperX QuadCast S)", "HyperX QuadCast S", "USB", true, true).PictureModel == "HyperX QuadCast S",
        "omit the text that the owner typed");
    Check(new AudioDevice("", "Eli's speaker", "Eli's speaker", "BTHENUM", false, true).PictureModel is null, "Bluetooth names can be personal");
    Check(new AudioDevice("", "CABLE Input", "VB-Audio Virtual Cable", "ROOT", false, true).PictureModel is null, "virtual device");

    foreach (var (title, model, expected) in new (string, string, bool)[]
    {
        ("Sony WH-1000XM5", "Sony WH-1000XM5", true), ("Sony WH-1000XM4", "Sony WH-1000XM5", false),
        ("Focusrite Scarlett 2i2 (2nd Gen)", "Scarlett 2i2", true), ("Samsung Galaxy Buds 2 Pro", "Galaxy Buds2 Pro", true),
        ("Samsung Galaxy Buds2 Pro", "Galaxy Buds2", false), ("Logitech G Pro X Superlight", "Logitech G PRO X", false),
        ("Logitech C920-C", "Logitech C920", false), ("File:Shure MV7 microphone.jpg", "Shure MV7", true),
        ("File:Elgato Wave-3.jpg", "Elgato Wave:3", true), ("File:Shure MV7 and SM7B.jpg", "Shure MV7", false),
        ("RØDE NT-USB", "RODE NT-USB", true), ("Rode NT-USB Mini", "RODE NT-USB", false), ("anything", "", false),
    })
        Check(PictureSearch.Matches(title, model) == expected, $"title '{title}' for '{model}'");
    Check(PictureSearch.IsSource("https://www.ifixit.com/Device/Blue_Yeti") &&
        !PictureSearch.IsSource("https://www.ifixit.com.example.org/Device/Blue_Yeti"), "source link host");
}

void TestAudioDevicesAndApps()
{
    // Read-only. A PC without audio devices returns an empty list.
    Check(AudioDevices.List().All(d => d.Active && d.Id.Length > 0 && d.Name.Length > 0), "active audio devices");
    using (var audio = new WindowsAudio())
    {
        var state = audio.Read();
        Check(state.Sessions.All(s => s.App.Name.Length > 0 && s.Volume is >= 0 and <= 100), "apps with audio");
        Check(state.Output.Length == 0 || state.Device(state.Output) is { Active: true, IsInput: false }, "current output");
        Check(state.Input.Length == 0 || state.Device(state.Input) is { Active: true, IsInput: true }, "current input");
    }
    Check(AppIdentity.Installed().Count(a => a.Name.Length > 0 && a.Id.Length > 0) > 5, "apps in the Start menu");

    var self = AppIdentity.Read((uint)Environment.ProcessId);
    Check(self is not null && self.Path == Environment.ProcessPath, "path of a running app");
    var icon = AppIdentity.Icon(new AudioApp(1, "", Path.Combine(Environment.SystemDirectory, "notepad.exe"), "", false), 48);
    Check(icon is not null && icon.Pixels.Length == icon.Width * icon.Height * 4, "original icon of an app");
    Check(AppIdentity.Icon(new AudioApp(1, "", @"C:\missing\app.exe", "", false), 48) is null, "no icon for a missing file");
    Check(AppIdentity.Icon(new AudioApp(0, "System sounds", "", "", true), 48) is null, "no app icon for system sounds");
}

// Uses the internet, so it runs only on request: --live-pictures
async Task TestLivePictures()
{
    foreach (string model in new[] { "Sony WH-1000XM5", "HyperX QuadCast S", "Shure MV7" })
    {
        var found = await PictureSearch.FindAsync(model, CancellationToken.None);
        Check(found is { Bytes.Length: > 1000 } && PictureSearch.IsSource(found.Value.Source), $"live picture for {model}");
        Console.WriteLine($"{model}: {found?.Source ?? "no picture"}");
        await Task.Delay(500);
    }
}

if (args.Contains("--live-playback"))
{
    if (args is not ["--live-playback", var exe] || !exe.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) ||
        Path.GetFileName(exe) != exe)
    {
        Console.Error.WriteLine("Usage: --live-playback <app.exe> (changes the real default output)");
        return 2;
    }
    AudioTests.LivePlayback(exe, (ok, name) => Check(ok, name));
    Console.WriteLine($"Playback: {checks} checks, {failures} failures");
    return failures == 0 ? 0 : 1;
}

TestPictureQueries();
TestAudioDevicesAndApps();
await AudioTests.Run((ok, name) => Check(ok, name));
if (args.Contains("--live-audio")) AudioTests.LiveSwitch((ok, name) => Check(ok, name));
if (args.Contains("--live-pictures")) await TestLivePictures();
TestDesignStatesAndNotifications();
await TestBackgroundRefresh();
TestUnreachableService();

if (args.Length >= 1 && File.Exists(args[0]))
{
    TestLiveCppIpcInterop(args[0]);
}

Console.WriteLine($"WindowsHiResBt.Tests: {checks} checks, {failures} failures");
return failures != 0 ? 1 : 0;

// Demo backend with one slow status read and optional restarted-service counters.
sealed class GatedBackend(DemoServiceBackend inner) : IServiceBackend
{
    private int _hold;
    public ManualResetEventSlim PollRead { get; } = new();
    public ManualResetEventSlim Release { get; } = new();
    public bool HighResolution { get; set; }
    public bool RestartedService { get; set; }
    public void HoldNextPoll() => _hold = 1;

    public bool TryGetStatus(out ServiceStatusSnapshot? status, out IpcStatus ipcStatus)
    {
        bool ok = inner.TryGetStatus(out status, out ipcStatus);
        if (Interlocked.Exchange(ref _hold, 0) == 1)
        {
            PollRead.Set();
            Release.Wait(5000);
        }
        if (HighResolution && status is not null)
            status = status with { SampleRate = 96000, SourceSampleRate = 96000, TargetBitrateKbps = 990 };
        if (RestartedService && status is not null) status = status with { SnapshotSeq = 0, UptimeMs = 0 };
        return ok;
    }

    public bool TryListDevices(out IReadOnlyList<DeviceEntry> devices, out int activeIndex, out IpcStatus ipcStatus) => inner.TryListDevices(out devices, out activeIndex, out ipcStatus);
    public bool SelectDevice(string deviceKey, out IpcStatus ipcStatus) => inner.SelectDevice(deviceKey, out ipcStatus);
    public bool SetProfile(string deviceKey, ListeningProfile profile, out IpcStatus ipcStatus) => inner.SetProfile(deviceKey, profile, out ipcStatus);
    public bool SetPreferences(PreferencesUpdateRequest request, out IpcStatus ipcStatus) => inner.SetPreferences(request, out ipcStatus);
    public bool SetLdacQuality(string deviceKey, LdacQualityMode quality, out IpcStatus ipcStatus) => inner.SetLdacQuality(deviceKey, quality, out ipcStatus);
    public bool Reconnect(string deviceKey, out IpcStatus ipcStatus) => inner.Reconnect(deviceKey, out ipcStatus);
    public bool RollbackLastGood(string deviceKey, out IpcStatus ipcStatus) => inner.RollbackLastGood(deviceKey, out ipcStatus);
    public bool TryPollNotification(out CodecSwitchNotification? notification, out IpcStatus ipcStatus) => inner.TryPollNotification(out notification, out ipcStatus);
    public bool TryGetDiagnostics(out string diagnosticsText, out IpcStatus ipcStatus) => inner.TryGetDiagnostics(out diagnosticsText, out ipcStatus);
}
