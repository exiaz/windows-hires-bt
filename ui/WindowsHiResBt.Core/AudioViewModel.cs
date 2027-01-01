using System.Collections.ObjectModel;
using System.Runtime.InteropServices;

namespace WindowsHiResBt.Core;

/// <summary>
/// The state of Windows audio for the tray flyout and the Settings window. Use it on one thread.
/// Windows is the source of the state: each change is read back, and changes from other apps are only shown.
/// </summary>
public sealed class AudioViewModel : Observable
{
    private const string SameId = "";
    private readonly IAudioControl _audio;
    private readonly JsonFile<PresetFile> _store;
    private sealed record CallPins(string? Output = null, string? Input = null);
    private readonly JsonFile<CallPins> _callStore;
    private CallPins _pins;
    private readonly SemaphoreSlim _turn = new(1);
    private readonly Dictionary<string, DeviceItem> _items = [], _callItems = [];
    private readonly Dictionary<string, (string Rule, DateTime Since)> _wrongOutput = [];
    private readonly DeviceItem _none = new("", false) { Title = "No audio output found", Symbol = "\uE7F5", Connected = false };
    private readonly DeviceItem _noInput = new("", true) { Title = "No microphone found", Symbol = "\uE720", Connected = false };
    private AudioState _state = AudioState.Empty;
    private bool _loaded, _busy;
    private double _volume;
    private (string Device, double Value)? _volumeTarget;
    private DateTime _volumeHold;
    private readonly Dictionary<string, double> _appVolumes = [];
    private bool _pushing;
    private string _message = "";
    private DeviceItem? _switching;
    private readonly Dictionary<string, DateTime> _arrived = []; // Devices that connected in the last seconds.

    public AudioViewModel(IAudioControl audio, MainViewModel codec, string folder, Func<EqualizerApo> apo)
    {
        _audio = audio;
        Codec = codec;
        Equalizer = new(folder, apo);
        _store = PresetFile.In(folder);
        _callStore = new(Path.Combine(folder, "call-devices.json"),
            p => p.Output is null or { Length: > 0 and <= 512 } && p.Input is null or { Length: > 0 and <= 512 });
        _pins = _callStore.Load() ?? new();
        var saved = _store.Load()?.Presets ?? [.. PresetFile.Names.Select(n => new Preset(n))];
        foreach (var preset in saved) Presets.Add(new PresetItem(preset));
        Sync(FirstPresets, [.. Presets.Take(5)]);
        Output = _none;
        Input = _noInput;
        Calls = new DeviceItem(SameId, false) { Title = DeviceRef.Same.Name, Symbol = "\uE717", IsCurrent = true };
        _callItems[SameId] = Calls;
        Rows =
        [
            Row("Output", p => p.Output?.Name, () => Refs(Outputs), (p, v) => p with { Output = (DeviceRef?)v }, p => p.Output),
            Row("Volume", p => p.Volume is { } v ? $"{v}%" : null, Percents, (p, v) => p with { Volume = (int?)v }, p => p.Volume),
            Row("Input", p => p.Input?.Name, () => Refs(Inputs), (p, v) => p with { Input = (DeviceRef?)v }, p => p.Input),
            Row("Mic volume", p => p.MicVolume is { } v ? $"{v}%" : null, Percents, (p, v) => p with { MicVolume = (int?)v }, p => p.MicVolume),
            Row("Microphone", p => p.MicMuted is { } m ? m ? "Muted" : "On" : null, () => [new("On", false), new("Muted", true)],
                (p, v) => p with { MicMuted = (bool?)v }, p => p.MicMuted),
            Row("Equalizer", p => p.Equalizer, () => Equalizer.Profiles.Select(n => new Choice(n, n)), (p, v) => p with { Equalizer = (string?)v }, p => p.Equalizer),
            Row("Calls", p => p.Calls?.Name, () => [new(DeviceRef.Same.Name, DeviceRef.Same), .. Refs(Outputs)],
                (p, v) => p with { Calls = (DeviceRef?)v }, p => p.Calls),
            Row("Call mic", p => CallMicOf(p)?.Name, () => [new(DeviceRef.SameInput.Name, DeviceRef.SameInput), .. Refs(Inputs)],
                (p, v) => p with { CallMic = (DeviceRef?)v }, CallMicOf, p => p.Calls?.Id != DeviceRef.Same.Id),
        ];
        Edit(Presets.FirstOrDefault());
        Equalizer.CurveChanged += () => { Notify(nameof(OutputProfile)); Notify(nameof(OutputBands)); };
        Codec.PropertyChanged += (_, _) => ShowStatus();
    }

    public MainViewModel Codec { get; }
    public EqualizerViewModel Equalizer { get; }
    public ObservableCollection<DeviceItem> Outputs { get; } = [];
    public ObservableCollection<DeviceItem> Inputs { get; } = [];
    public ObservableCollection<DeviceItem> CallOutputs { get; } = [];
    public ObservableCollection<AppItem> Apps { get; } = [];
    public ObservableCollection<PresetItem> Presets { get; } = [];
    public ObservableCollection<PresetItem> FirstPresets { get; } = [];
    public IEnumerable<DeviceItem> AllItems => _items.Values.Concat(_callItems.Values);
    public AudioState State => _state;
    public DeviceItem Output { get; private set; }
    public DeviceItem Input { get; private set; }
    public DeviceItem Calls { get; private set; }
    public bool HasOutput => Output != _none;
    public bool HasInput => Input != _noInput;
    public bool NoOutput => _loaded && !HasOutput;
    public string CallMic => _state.CallInput.Length == 0 ? "" : $"Mic: {Title(_state.CallInput)}";
    private bool CallsFollowOutput => _pins.Output is null && _state.CallOutput == _state.Output;
    private bool CallsFollowInput => _pins.Input is null && _state.CallInput == _state.Input;
    public string OutputProfile => Equalizer.ProfileOf(_state.Output);
    public IReadOnlyList<EqBand> OutputBands => Equalizer.BandsOf(_state.Output);
    public bool HasApps => Apps.Count > 0;
    // The codec page and the driver settings exist only with the codec add-on.
    public bool HasAddon { get; init; }
    public bool ShowServiceBanner => HasAddon && !Codec.ServiceAvailable;

    // Status of the output, and the codec of a Bluetooth output. The codec is never guessed from the product.
    public string Status { get; private set; } = "Ready";
    public bool IsPlaying { get; private set; }
    public bool IsCallQuality { get; private set; }
    public bool StripLdac { get; private set; }
    public bool StripHiRes { get; private set; }
    public string StripWord { get; private set; } = "";
    public string StripText { get; private set; } = "";
    public string StripRate { get; private set; } = "";
    public string CodecText => !(Output.Device?.IsBluetooth ?? false) ? "Not used"
        : StripLdac ? "LDAC · Codec add-on" : StripWord.Length == 0 ? "Unknown" : _addon ? $"{StripWord} · Codec add-on" : StripWord;
    private bool _addon;

    public string TrayTooltip => !HasOutput ? "Windows Audio Control — No audio output found" : string.Join(" · ", new[]
    {
        Output.Title, StripLdac ? "LDAC" : StripWord, Muted ? "Muted" : $"{Volume}%",
    }.Where(t => t.Length > 0));

    public bool IsBusy { get => _busy; private set { if (Set(ref _busy, value)) ShowStatus(); } }
    public string Message { get => _message; private set => Set(ref _message, value); }
    public IReadOnlyList<MessageAction> MessageActions { get; private set; } = [];
    public string LastAction { get; private set; } = "None";
    private const string OutputLost = "The output disconnected";
    private string _lastResult = "None"; // Without device names, for the copied diagnostics.
    public event Action<string>? OpenRequested; // "sound" or "presets": the user interface opens it.

    public double Volume
    {
        get => _volume;
        set
        {
            if (!Set(ref _volume, Math.Round(Math.Clamp(value, 0, 100)))) return;
            _volumeTarget = (_state.Output, _volume);
            Notify(nameof(TrayTooltip));
            _ = PushVolumes();
        }
    }
    public bool Muted => _state.Muted;
    public bool InputMuted => _state.InputMuted;

    // ---- State ----

    public async Task RefreshAsync()
    {
        if (!_turn.Wait(0)) return;
        try
        {
            if (await Task.Run(TryRead) is { } state) Show(state, own: false);
        }
        finally { _turn.Release(); }
    }

    public Task<double> ReadLevelAsync()
    {
        string input = _state.Input;
        return Task.Run(() => { try { return _audio.ReadLevel(input); } catch (Exception ex) when (IsAudioError(ex)) { return 0; } });
    }

    private static bool IsAudioError(Exception ex) => ex is COMException or InvalidCastException or InvalidComObjectException;

    private AudioState? TryRead()
    {
        try { return _audio.Read(); }
        catch (Exception ex) when (IsAudioError(ex)) { return null; }
    }

    // Runs a change on another thread and shows the state that Windows reports after it.
    private async Task<T?> Change<T>(Func<T> work, bool quiet = false, Func<T?, CallPins?>? calls = null)
    {
        if (!quiet) IsBusy = true;
        await _turn.WaitAsync();
        try
        {
            var (result, state) = await Task.Run(() =>
            {
                T? value = default;
                try { value = work(); }
                catch (Exception ex) when (IsAudioError(ex)) { }
                return (value, TryRead());
            });
            if (state is not null) Show(state, own: true, calls?.Invoke(result));
            return result;
        }
        finally
        {
            _turn.Release();
            if (!quiet) IsBusy = false;
        }
    }

    private string Title(string id) => _items.TryGetValue(id, out var item) ? item.Title : "";

    private void Show(AudioState state, bool own, CallPins? choice = null)
    {
        var old = _state;
        _state = state;
        ShowDevices();
        Output = _items.GetValueOrDefault(state.Output, _none);
        Input = _items.GetValueOrDefault(state.Input, _noInput);
        // Windows can report a device as the default before it reports it as active.
        string[] defaults = [state.Output, state.Input, state.CallOutput, state.CallInput];
        foreach (var device in state.Devices.Where(d => _loaded && old.Device(d.Id)?.Active != true && (d.Active || defaults.Contains(d.Id))))
            _arrived[device.Id] = DateTime.UtcNow;
        bool Arrived(string id) => _arrived.TryGetValue(id, out var at) && DateTime.UtcNow - at < TimeSpan.FromSeconds(3);
        // Windows reports endpoints, not whether two matching roles should stay linked.
        string? Pin(string main, string call, string? previous, bool changed)
        {
            if (!changed || call.Length == 0 || main.Length == 0) return previous;
            // Windows moves the roles one by one to a headset that connects. That does not link or separate them.
            if (Arrived(main) || Arrived(call)) return previous is null ? null : call;
            return call != main || call == previous ? call : null;
        }
        var prior = choice ?? _pins;
        var pins = new CallPins(
            Pin(state.Output, state.CallOutput, prior.Output, (state.Output, state.CallOutput) != (old.Output, old.CallOutput)),
            Pin(state.Input, state.CallInput, prior.Input, (state.Input, state.CallInput) != (old.Input, old.CallInput)));
        if (pins != _pins)
        {
            _pins = pins;
            if (!_callStore.Save(pins)) Say("The call device choices could not be saved.");
        }
        bool same = state.CallOutput.Length == 0 || (_pins.Output is null && state.CallOutput == state.Output);
        Calls = _callItems.GetValueOrDefault(same ? SameId : state.CallOutput, _callItems[SameId]);
        foreach (var item in Outputs) item.IsCurrent = item == Output;
        foreach (var item in Inputs) item.IsCurrent = item == Input;
        foreach (var item in CallOutputs) item.IsCurrent = item == Calls;

        if (_volumeTarget is null && DateTime.UtcNow > _volumeHold) Set(ref _volume, Math.Round(state.Volume), nameof(Volume));
        ShowApps();
        if (_loaded && !own && (old.Output != state.Output || old.Input != state.Input || old.CallOutput != state.CallOutput || old.CallInput != state.CallInput))
        {
            // Another app or Windows changed a device. Undo would now change more than the last preset.
            // Windows moves the call mic after the output, so a message about a lost output stays.
            if (old.Output != state.Output || _lastResult != OutputLost) Say("");
            MarkApplied(null);
            if (old.Output != state.Output && old.Device(old.Output) is { } lost && state.Device(lost.Id)?.Active != true && HasOutput)
                Say($"{lost.Title} disconnected. Now using {Output.Title}.", result: OutputLost);
        }
        if (Equalizer.Output is null || (old.Output != state.Output && Equalizer.Output.Id == old.Output)) Equalizer.Output = HasOutput ? Output : null;
        _loaded = true;
        Notify(null);
        ShowStatus();
    }

    private void ShowDevices()
    {
        foreach (var gone in _items.Keys.Where(id => _state.Device(id) is null).ToList()) _items.Remove(gone);
        var shown = _state.Devices.Where(d => d.Active || (d is { Unplugged: true, IsBluetooth: true } && (d.IsInput || !IsHandsFree(d)))).ToList();
        // Two devices with the same title need the full Windows name.
        var twice = shown.GroupBy(d => (d.IsInput, d.Title)).Where(g => g.Count() > 1).SelectMany(g => g).Select(d => d.Id).ToHashSet();
        foreach (var device in _state.Devices)
        {
            if (!_items.TryGetValue(device.Id, out var item)) _items[device.Id] = item = new DeviceItem(device.Id, device.IsInput);
            Fill(item, device, twice.Contains(device.Id) ? device.Name : device.Title);
        }
        var ordered = shown.OrderByDescending(d => d.Active).Select(d => _items[d.Id]).ToList();
        Sync(Outputs, [.. ordered.Where(i => !i.IsInput)]);
        Sync(Inputs, [.. ordered.Where(i => i.IsInput)]);

        // The list for calls has its own rows, because its current row is different.
        foreach (var output in Outputs)
        {
            if (!_callItems.TryGetValue(output.Id, out var item)) _callItems[output.Id] = item = new DeviceItem(output.Id, false);
            Fill(item, output.Device!, output.Title);
        }
        foreach (var gone in _callItems.Keys.Where(id => id != SameId && Outputs.All(o => o.Id != id)).ToList()) _callItems.Remove(gone);
        Sync(CallOutputs, [_callItems[SameId], .. Outputs.Select(o => _callItems[o.Id])]);
    }

    private static bool IsHandsFree(AudioDevice device) => device.Bus.Equals("BTHHFENUM", StringComparison.OrdinalIgnoreCase);

    private static void Fill(DeviceItem item, AudioDevice device, string title)
    {
        item.Device = device;
        item.Title = title;
        item.Detail = device.Active ? device.Kind : $"{device.Kind} · Not connected";
        item.Connected = device.Active;
        item.Symbol = device.IsInput ? "\uE720" : device.Form is 3 or 5 ? "\uE7F6" : device.Form == 9 ? "\uE7F4" : device.Kind == "Virtual" ? "\uE88E" : "\uE7F5";
    }

    private void ShowApps()
    {
        var items = new List<AppItem>();
        foreach (var app in _state.Sessions.GroupBy(s => s.App.Key).OrderBy(g => g.First().App.IsSystemSounds)
            .ThenBy(g => g.First().App.Name, StringComparer.CurrentCultureIgnoreCase))
        {
            var first = app.First();
            var item = Apps.FirstOrDefault(a => a.App.Key == app.Key) ?? new AppItem(first.App, AppVolumeChanged);
            if (!_appVolumes.ContainsKey(app.Key) && DateTime.UtcNow > _volumeHold) item.ShowVolume(first.Volume);
            item.Muted = app.All(s => s.Muted);
            item.Rule = first.Rule;
            item.OutputTitle = string.IsNullOrEmpty(first.Rule) ? "Default output" : Title(first.Rule) is { Length: > 0 } title ? title : "Not connected";
            item.Note = NeedsRestart(app.Key, first.Rule, app) ? $"Restart {first.App.Name} to use this device." : "";
            items.Add(item);
        }
        Sync(Apps, items);
    }

    // Some apps keep the output that they opened first. Windows needs a moment before a session moves.
    private bool NeedsRestart(string key, string? rule, IEnumerable<AudioSession> sessions)
    {
        bool wrong = !string.IsNullOrEmpty(rule) && _state.Device(rule)?.Active == true && sessions.Any(s => s.Playing) &&
            sessions.Where(s => s.Playing).All(s => !s.Device.Equals(rule, StringComparison.OrdinalIgnoreCase));
        if (!wrong)
        {
            _wrongOutput.Remove(key);
            return false;
        }
        if (!_wrongOutput.TryGetValue(key, out var seen) || seen.Rule != rule) _wrongOutput[key] = seen = (rule!, DateTime.UtcNow);
        return DateTime.UtcNow - seen.Since > TimeSpan.FromSeconds(2);
    }

    private void ShowStatus()
    {
        var device = Output.Device;
        bool bluetooth = device?.IsBluetooth == true;
        // While an app uses the microphone of the headset, Windows plays all sound in call quality.
        IsCallQuality = bluetooth && _state.Recording.Any(id => _state.Device(id) is { } mic && IsHandsFree(mic) && SameHeadset(mic, device!));
        IsPlaying = !IsBusy && !IsCallQuality && _state.Sessions.Any(s => s.Playing && s.Device == Output.Id);
        Status = IsBusy ? "Switching…" : IsCallQuality ? "Call quality" : IsPlaying ? "Playing" : "Ready";

        _addon = bluetooth && Codec is { HasDevices: true, IsCustomDriverBound: true } && Codec.HeaderDeviceName.Contains(device!.Title, StringComparison.OrdinalIgnoreCase);
        StripLdac = StripHiRes = false;
        StripWord = StripRate = "";
        if (!bluetooth) StripText = device?.Kind ?? "Connect a device, or open Windows sound settings.";
        else if (IsCallQuality) (StripWord, StripText) = ("Hands-free", "Headset mic in use");
        else if (_addon && Codec.LiveLdac)
        {
            StripLdac = true;
            StripHiRes = Codec.LiveHiRes;
            StripText = Codec.CurrentSnapshot!.IsAbrEnabled ? "Auto bitrate" : $"{Codec.Bitrate} kbps";
            StripRate = $" · {Codec.SampleRate} kHz";
        }
        else if (_addon && Codec.HasLiveMetrics)
            (StripWord, StripText) = (Codec.CurrentSnapshot!.ActiveSbcChannelMode == A2dpMasks.SbcCmDual ? "SBC XQ" : "SBC", "Bluetooth stereo");
        else if (_state.Codecs.TryGetValue(Output.Id, out string? codec)) (StripWord, StripText) = (codec, "Bluetooth stereo");
        else StripText = _addon ? "Codec appears when audio plays" : "Codec unknown";

        foreach (var item in Outputs)
        {
            item.Codec = item == Output ? StripLdac ? "LDAC" : StripWord : "";
            item.Detail = item.Device!.Kind + (item == _switching ? " · Switching…" : item.Connected ? "" : " · Not connected");
        }
        foreach (string name in new[] { nameof(Status), nameof(IsPlaying), nameof(IsCallQuality), nameof(StripLdac), nameof(StripHiRes), nameof(StripWord),
            nameof(StripText), nameof(StripRate), nameof(CodecText), nameof(TrayTooltip), nameof(ShowServiceBanner) }) Notify(name);
    }

    private static bool SameHeadset(AudioDevice a, AudioDevice b) => a.Container.Length > 0 && a.Container == b.Container;

    private void Say(string text, MessageAction[]? actions = null, string result = "")
    {
        MessageActions = actions ?? [];
        Notify(nameof(MessageActions));
        Message = text;
        if (text.Length == 0) return;
        LastAction = text;
        _lastResult = result;
        Notify(nameof(LastAction));
    }

    // ---- Devices and volume ----

    public async Task<bool> Select(DeviceItem item)
    {
        string kind = item.IsInput ? "input" : "output";
        var before = item.IsInput ? Input : Output;
        if (item.Id == before.Id) return true;
        if (IsBusy) return false;
        if (!item.Connected)
        {
            Say($"{item.Title} is not connected.", result: $"The {kind} is not connected");
            return false;
        }
        bool follow = item.IsInput ? CallsFollowInput : CallsFollowOutput;
        _switching = item;
        var (main, calls) = await Change(() =>
        {
            bool ok = _audio.SetDefault(item.Id, false);
            return (ok, ok && (!follow || _audio.SetDefault(item.Id, true)));
        });
        _switching = null;
        ShowStatus();
        MarkApplied(null);
        if (!main)
        {
            Say($"Windows did not switch the {kind}. Still using {(item.IsInput ? Input : Output).Title}.",
                [new("Try again", () => _ = Select(item)), new("Open Windows sound settings", () => OpenRequested?.Invoke("sound"))], $"The {kind} did not switch");
        }
        else if (!calls) Say($"{(item.IsInput ? "Input" : "Output")}: {item.Title}. Calls still use another device.", result: $"The {kind} switched, calls did not");
        else if (item.IsInput && MicLowersQuality(item))
            Say("Using this headset's mic lowers music quality until the mic is closed.", result: "Input switched to the headset microphone");
        else Say($"{(item.IsInput ? "Input" : "Output")}: {item.Title}", result: $"The {kind} switched");
        return main && calls;
    }

    public bool MicLowersQuality(DeviceItem input) =>
        input.Device is { } mic && Output.Device is { IsBluetooth: true } output && IsHandsFree(mic) && SameHeadset(mic, output);

    public string MicWarning => Inputs.Any(i => i.Connected && MicLowersQuality(i))
        ? $"Using the {Output.Title} mic lowers music quality until the mic is closed." : "";

    // "Same as output" also puts the call microphone back to the input.
    public async Task SelectCalls(DeviceItem item)
    {
        if (item == Calls && (item.Id != SameId || CallsFollowInput) || IsBusy) return;
        if (!item.Connected)
        {
            Say($"{item.Title} is not connected.", result: "The device for calls is not connected");
            return;
        }
        string output = _state.Output, input = _state.Input;
        var choice = item.Id == SameId ? new CallPins() : _pins with { Output = item.Id };
        bool ok = await Change(() => item.Id == SameId
            ? _audio.SetDefault(output, true) & (input.Length == 0 || _audio.SetDefault(input, true))
            : _audio.SetDefault(item.Id, true), calls: success => success ? choice : null);
        MarkApplied(null);
        Say(ok ? $"Calls: {item.Title}" : $"Windows did not switch the device for calls. Still using {(Calls.Id == SameId ? Output : Calls).Title}.",
            ok ? null : [new("Try again", () => _ = SelectCalls(item)), new("Open Windows sound settings", () => OpenRequested?.Invoke("sound"))],
            ok ? "The device for calls switched" : "The device for calls did not switch");
    }

    public async Task ToggleMute()
    {
        var (id, muted) = (_state.Output, !_state.Muted);
        if (!await Change(() => _audio.SetMuted(id, muted), quiet: true)) Say("Windows did not change the mute setting.", result: "Mute did not change");
    }

    public async Task ToggleInputMute()
    {
        var (id, muted) = (_state.Input, !_state.InputMuted);
        if (!await Change(() => _audio.SetMuted(id, muted), quiet: true)) Say("Windows did not change the microphone mute.", result: "Microphone mute did not change");
    }

    private void AppVolumeChanged(AppItem app)
    {
        _appVolumes[app.App.Key] = app.Volume;
        _ = PushVolumes();
    }

    // A slider moves faster than Windows can answer, so only the newest value goes out.
    private async Task PushVolumes()
    {
        if (_pushing) return;
        _pushing = true;
        try
        {
            while (_volumeTarget is not null || _appVolumes.Count > 0)
            {
                var target = _volumeTarget;
                var apps = _appVolumes.ToList();
                await Task.Run(() =>
                {
                    try
                    {
                        if (target is { } t) _audio.SetVolume(t.Device, t.Value);
                        foreach (var (app, value) in apps) _audio.SetAppVolume(app, value);
                    }
                    catch (Exception ex) when (IsAudioError(ex)) { }
                });
                if (_volumeTarget == target) _volumeTarget = null;
                foreach (var (app, value) in apps)
                    if (_appVolumes.GetValueOrDefault(app) == value) _appVolumes.Remove(app);
                _volumeHold = DateTime.UtcNow.AddMilliseconds(400); // A read that started before the change can be old.
            }
        }
        finally { _pushing = false; }
    }

    // ---- Apps ----

    public async Task ToggleAppMute(AppItem app)
    {
        var (key, muted) = (app.App.Key, !app.Muted);
        if (!await Change(() => _audio.SetAppMuted(key, muted), quiet: true)) Say($"Windows did not change the mute setting of {app.Name}.", result: "App mute did not change");
    }

    public IReadOnlyList<Choice> AppOutputs => [new("Default output", ""), .. Outputs.Where(o => o.Connected).Select(o => new Choice(o.Title, o.Id))];

    public async Task SelectAppOutput(AppItem app, string device)
    {
        if (device == app.Rule) return;
        string key = app.App.Key;
        bool ok = await Change(() => _audio.SetAppOutput(key, device));
        Say(ok ? $"{app.Name}: {app.OutputTitle}" : $"Windows did not change the output of {app.Name}.", result: ok ? "App output changed" : "App output did not change");
    }

    public async Task ResetApps()
    {
        // Only the apps in this list. Rules of other apps can be important to the user.
        var changed = Apps.Select(a => (a.App.Key, Rule: !string.IsNullOrEmpty(a.Rule))).ToList();
        bool ok = await Change(() => changed.Select(a =>
            _audio.SetAppVolume(a.Key, 100) & _audio.SetAppMuted(a.Key, false) & (!a.Rule || _audio.SetAppOutput(a.Key, ""))).ToList().All(r => r));
        Say(ok ? "All apps use 100% volume and the default output." : "Windows did not reset all apps.", result: ok ? "Apps reset" : "Apps did not reset");
    }

    // ---- Equalizer ----

    // Ask the user before this call when Equalizer.NeedsConsent is true.
    public void TurnEqualizer(bool on)
    {
        if (!(Equalizer.TurnOn(on) && (!on || !Equalizer.NeedsConsent || Equalizer.SetUp())))
            Say("The equalizer settings were not saved.", result: "Equalizer not saved");
    }

    public void ChooseProfile(DeviceItem output, string profile)
    {
        if (profile == Equalizer.ProfileOf(output.Id)) return;
        if (!Equalizer.Choose(output.Id, profile)) Say("The equalizer settings were not saved.", result: "Equalizer not saved");
        if (output == Output) MarkApplied(null);
    }

    // ---- Presets ----

    public PresetItem? Edited { get; private set; }
    public IReadOnlyList<PresetRow> Rows { get; }
    public bool PresetsDamaged => _store.Damaged;

    private PresetRow Row(string label, Func<Preset, string?> text, Func<IEnumerable<Choice>> choices, Func<Preset, object?, Preset> change, Func<Preset, object?> value,
        Func<Preset, bool>? optional = null) => new(label,
        () => Edited is { } e && optional?.Invoke(e.Preset) == false ? [.. choices()] : [new("Don't change", null), .. choices()],
        () => Edited is { } e && text(e.Preset) is { } title ? new(title, value(e.Preset)) : new("Don't change", null),
        v => { if (Edited is { } e) Update(e, change(e.Preset, v)); });

    private static IEnumerable<Choice> Percents() => Enumerable.Range(0, 21).Select(i => new Choice($"{i * 5}%", i * 5));

    // "Same as output" also moves the call microphone, unless the preset has another one.
    private static DeviceRef? CallMicOf(Preset p) => p.CallMic ?? (p.Calls?.Id == DeviceRef.Same.Id ? DeviceRef.SameInput : null);

    private static IEnumerable<Choice> Refs(IEnumerable<DeviceItem> items) => items.Select(i => new Choice(i.Title, new DeviceRef(i.Id, i.Title)));

    public void Edit(PresetItem? item)
    {
        Edited = item;
        foreach (var preset in Presets) preset.IsEdited = preset == item;
        Notify(nameof(Edited));
        foreach (var row in Rows ?? []) row.Refresh();
    }

    private void Update(PresetItem item, Preset preset)
    {
        if (!preset.IsValid()) return;
        item.Preset = preset;
        item.IsApplied = false;
        SavePresets();
        foreach (var row in Rows) row.Refresh();
    }

    private void SavePresets()
    {
        if (!_store.Save(new PresetFile(1, [.. Presets.Select(p => p.Preset)]))) Say("The presets were not saved.", result: "Presets not saved");
        Sync(FirstPresets, [.. Presets.Take(5)]);
    }

    public void AddPreset()
    {
        if (Presets.Count >= 50) return;
        var item = new PresetItem(new Preset("New preset"));
        Presets.Add(item);
        SavePresets();
        Edit(item);
    }

    public void Rename(string name)
    {
        name = name.Trim();
        if (Edited is { } item && name != item.Name) Update(item, item.Preset with { Name = name });
        Notify(nameof(Edited)); // An invalid name goes back to the old name.
    }

    public void DeleteEdited()
    {
        if (Edited is not { } item) return;
        int index = Presets.IndexOf(item);
        Presets.Remove(item);
        SavePresets();
        Edit(Presets.Count == 0 ? null : Presets[Math.Min(index, Presets.Count - 1)]);
        Say($"{item.Name} deleted", [new("Undo", () =>
        {
            Presets.Insert(Math.Min(index, Presets.Count), item);
            SavePresets();
            Edit(item);
            Say("");
        })], "Preset deleted");
    }

    public void UseCurrentSetup()
    {
        if (Edited is not { } item || !HasOutput) return;
        Update(item, item.Preset with
        {
            Output = new(Output.Id, Output.Title),
            Input = HasInput ? new(Input.Id, Input.Title) : null,
            Calls = Calls.Id != SameId ? new(Calls.Id, Calls.Title) : DeviceRef.Same,
            CallMic = !HasInput || _state.CallInput.Length == 0 ? null : CallsFollowInput ? DeviceRef.SameInput : new(_state.CallInput, Title(_state.CallInput)),
            Volume = (int)Volume,
            MicVolume = HasInput ? (int)Math.Round(_state.InputVolume) : null,
            MicMuted = HasInput ? InputMuted : null,
            Equalizer = Equalizer.On ? OutputProfile : null,
        });
    }

    private void MarkApplied(PresetItem? item)
    {
        foreach (var preset in Presets) preset.IsApplied = preset == item;
    }

    private sealed record Setup(string Output, string Input, string CallOutput, string CallInput, CallPins Pins, List<(string Device, double? Volume, bool? Muted)> Levels, string EqOutput, string EqProfile);

    public async Task<bool> Apply(PresetItem item)
    {
        var p = item.Preset;
        if (IsBusy) return false;
        if (p.IsEmpty)
        {
            Edit(item);
            OpenRequested?.Invoke("presets");
            return false;
        }

        // Check everything before the first change.
        MessageAction[] edit = [new("Edit preset", () => { Edit(item); OpenRequested?.Invoke("presets"); })];
        foreach (var part in new[] { p.Output, p.Input, p.Calls, p.CallMic })
        {
            if (part is null || part.Id == DeviceRef.Same.Id) continue;
            var device = _state.Device(part.Id);
            if (device?.Active == true) continue;
            Say(device is null ? $"Choose {part.Name} again for this preset." : $"\"{p.Name}\" needs {part.Name}, which is not connected. Nothing was changed.",
                edit, "Preset stopped: a device is missing");
            return false;
        }
        if (p.Equalizer is not null && !Equalizer.Profiles.Contains(p.Equalizer))
        {
            Say($"Choose the equalizer profile again for \"{p.Name}\". Nothing was changed.", edit, "Preset stopped: the equalizer profile is missing");
            return false;
        }

        string output = p.Output?.Id ?? _state.Output, input = p.Input?.Id ?? _state.Input;
        bool same = p.Calls?.Id == DeviceRef.Same.Id;
        var pins = _pins;
        var callMic = CallMicOf(p);
        bool sameMic = callMic?.Id == DeviceRef.Same.Id;
        var choice = new CallPins(same ? null : p.Calls?.Id ?? pins.Output, sameMic ? null : callMic?.Id ?? pins.Input);
        string callOutput = same || (p.Calls is null && CallsFollowOutput) ? output : p.Calls?.Id ?? _state.CallOutput;
        string callInput = sameMic || (callMic is null && CallsFollowInput) ? input : callMic?.Id ?? _state.CallInput;
        var start = _state;
        string eqBefore = Equalizer.ProfileOf(output);

        var result = await Change(() =>
        {
            var levels = new[] { output, input }.Where(id => id.Length > 0).Select(id => (id, _audio.GetVolume(id), _audio.GetMuted(id))).ToList();
            var setup = new Setup(start.Output, start.Input, start.CallOutput, start.CallInput, pins, levels, output, eqBefore);
            foreach (var (name, step) in new (string, Func<bool>)[]
            {
                ("output", () => output.Length == 0 || _audio.SetDefault(output, false)),
                ("input", () => input.Length == 0 || _audio.SetDefault(input, false)),
                ("calls", () => callOutput.Length == 0 || _audio.SetDefault(callOutput, true)),
                ("call microphone", () => callInput.Length == 0 || _audio.SetDefault(callInput, true)),
                ("volume", () => p.Volume is not { } v || _audio.SetVolume(output, v)),
                ("microphone volume", () => p.MicVolume is not { } v || _audio.SetVolume(input, v)),
                ("microphone", () => p.MicMuted is not { } m || _audio.SetMuted(input, m)),
            })
                if (!Try(step)) return (Setup: setup, Failed: name, Restored: Restore(setup));
            return (Setup: setup, Failed: "", Restored: true);
        }, calls: result => result.Failed == "" ? choice : null);

        var (before, failed, restored) = result;
        if (before is null) (failed, restored) = ("audio", true);
        else if (failed.Length == 0 && p.Equalizer is not null && Equalizer.Installed && !Equalizer.Choose(output, p.Equalizer))
        {
            failed = "equalizer";
            restored = await Undo(before);
        }
        if (failed.Length > 0)
        {
            MarkApplied(null);
            Say($"\"{p.Name}\" was not applied. {(restored ? "Your previous setup is back." : "Check the output and input: some changes stayed.")}",
                [new("Open Windows sound settings", () => OpenRequested?.Invoke("sound"))], $"Preset stopped at: {failed}");
            return false;
        }
        MarkApplied(item);
        Say($"{p.Name} applied", [new("Undo", async () =>
        {
            bool ok = await Undo(before!);
            MarkApplied(null);
            Say(ok ? "Your previous setup is back." : "Windows did not restore the full setup.", result: ok ? "Preset undone" : "Undo stopped");
        })], "Preset applied");
        return true;
    }

    private async Task<bool> Undo(Setup setup)
    {
        bool ok = await Change(() => Restore(setup), calls: restored => restored ? setup.Pins : null);
        return !Equalizer.Installed || Equalizer.ProfileOf(setup.EqOutput) == setup.EqProfile || Equalizer.Choose(setup.EqOutput, setup.EqProfile) ? ok : false;
    }

    private static bool Try(Func<bool> step)
    {
        try { return step(); }
        catch (Exception ex) when (IsAudioError(ex)) { return false; }
    }

    // Each part is tried, also after one part fails.
    private bool Restore(Setup s)
    {
        bool ok = true;
        foreach (var (device, volume, muted) in s.Levels)
        {
            if (volume is { } v) ok &= Try(() => _audio.SetVolume(device, v));
            if (muted is { } m) ok &= Try(() => _audio.SetMuted(device, m));
        }
        foreach (var (device, calls) in new[] { (s.Output, false), (s.Input, false), (s.CallOutput, true), (s.CallInput, true) })
            if (device.Length > 0) ok &= Try(() => _audio.SetDefault(device, calls));
        return ok;
    }

    // ---- Diagnostics ----

    // Device names can contain the name of the owner, so the copied text has only their type.
    public string GetDiagnostics(string version)
    {
        string Kind(string id) => _state.Device(id)?.Kind ?? "None";
        var lines = new List<string>
        {
            $"Windows Audio Control {version}", $"Windows {Environment.OSVersion.Version}",
            $"Output: {Kind(_state.Output)}, {Status}, volume {Volume}%{(Muted ? ", muted" : "")}",
            $"Input: {Kind(_state.Input)}{(InputMuted ? ", muted" : "")}",
            $"Calls: {(Calls.Id == SameId ? "Same as output" : Kind(_state.CallOutput))}, microphone {(CallsFollowInput ? "same as input" : Kind(_state.CallInput))}",
            $"Bluetooth codec: {CodecText}",
            $"Devices: {_state.Devices.Count(d => d is { Active: true, IsInput: false })} outputs, {_state.Devices.Count(d => d is { Active: true, IsInput: true })} inputs",
            $"Apps: {Apps.Count}, with their own output: {Apps.Count(a => !string.IsNullOrEmpty(a.Rule))}",
            $"Equalizer: {Equalizer.State}", $"Last action: {_lastResult}",
        };
        return string.Join("\n", lines) + (Codec.ServiceAvailable ? "\n\nCodec add-on\n" + Codec.GetRedactedDiagnosticsPreview() : "\n");
    }
}
