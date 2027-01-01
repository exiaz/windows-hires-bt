namespace WindowsHiResBt.Core;

/// <summary>Audio devices and apps in memory, for --demo and for the tests. It does not touch Windows audio.</summary>
public sealed class DemoAudio : IAudioControl
{
    public const string Headset = "{0.0.0.00000000}.{11111111-0000-0000-0000-000000000001}", Speakers = "{0.0.0.00000000}.{11111111-0000-0000-0000-000000000002}",
        Monitor = "{0.0.0.00000000}.{11111111-0000-0000-0000-000000000003}", Cable = "{0.0.0.00000000}.{11111111-0000-0000-0000-000000000004}",
        Buds = "{0.0.0.00000000}.{11111111-0000-0000-0000-000000000005}", HeadsetMic = "{0.0.1.00000000}.{11111111-0000-0000-0000-000000000006}",
        Microphone = "{0.0.1.00000000}.{11111111-0000-0000-0000-000000000007}", UsbMic = "{0.0.1.00000000}.{11111111-0000-0000-0000-000000000008}";

    private readonly object _gate = new();
    private readonly Dictionary<string, (double Volume, bool Muted)> _levels = new()
    {
        [Headset] = (64, false), [Speakers] = (40, false), [Monitor] = (50, false), [Cable] = (100, false), [Buds] = (60, false),
        [HeadsetMic] = (80, false), [Microphone] = (80, false), [UsbMic] = (80, false),
    };
    private readonly AudioState _first;
    private AudioState _state;
    private double _phase;

    public DemoAudio()
    {
        AudioSession App(string name, string path, double volume, bool playing, bool muted = false, string? rule = "") =>
            new(new AudioApp(1, name, path, "", path.Length == 0), rule is { Length: > 0 } ? rule : Headset, volume, muted, playing, rule);
        _state = _first = new AudioState(
        [
            new(Headset, "Headphones (EDIFIER WH950NB)", "EDIFIER WH950NB", "BTHENUM", false, true, "headset", 3),
            new(Speakers, "Speakers (High Definition Audio Device)", "High Definition Audio Device", "HDAUDIO", false, true, "pc", 1),
            new(Monitor, "Monitor (High Definition Audio Device)", "High Definition Audio Device", "HDAUDIO", false, true, "pc", 9),
            new(Cable, "CABLE Input (VB-Audio Virtual Cable)", "VB-Audio Virtual Cable", "ROOT", false, true, "pc", 1),
            new(Buds, "Headphones (Galaxy Buds3 FE)", "Galaxy Buds3 FE", "BTHENUM", false, false, "buds", 3, true),
            new(UsbMic, "Microphone (HyperX QuadCast S)", "HyperX QuadCast S", "USB", true, true, "usb", 4),
            new(Microphone, "Microphone Array (High Definition Audio Device)", "High Definition Audio Device", "HDAUDIO", true, true, "pc", 4),
            new(HeadsetMic, "Headset (EDIFIER WH950NB)", "EDIFIER WH950NB", "BTHHFENUM", true, true, "headset", 5),
        ], Headset, UsbMic, Headset, UsbMic, 64, false, 80, false,
        [
            App("Spotify", @"C:\Demo\Spotify.exe", 80, true), App("Discord", @"C:\Demo\Discord.exe", 65, false, rule: Speakers),
            App("Google Chrome", @"C:\Demo\chrome.exe", 100, false), App("OBS Studio", @"C:\Demo\obs64.exe", 100, false, true),
            App("System sounds", "", 45, false, rule: null),
        ], new HashSet<string>(), new Dictionary<string, string> { [Buds] = "AAC" });
    }

    public event Action? Changed;
    public string? FailOn { get; set; } // A device that Windows refuses, for the tests.
    public void Dispose() { }

    public AudioState Read()
    {
        lock (_gate)
        {
            var (output, input) = (_levels[_state.Output], _levels[_state.Input]);
            return _state with { Volume = output.Volume, Muted = output.Muted, InputVolume = input.Volume, InputMuted = input.Muted };
        }
    }

    public double ReadLevel(string input) => 0.35 + 0.3 * Math.Sin(_phase += 0.7) * Math.Sin(_phase * 0.37);

    public bool SetDefault(string device, bool calls) => Change(() =>
    {
        if (device == FailOn || _state.Device(device) is not { Active: true } target) return false;
        _state = (target.IsInput, calls) switch
        {
            (false, false) => _state with { Output = device, Sessions = [.. _state.Sessions.Select(s => string.IsNullOrEmpty(s.Rule) ? s with { Device = device } : s)] },
            (false, true) => _state with { CallOutput = device },
            (true, false) => _state with { Input = device },
            _ => _state with { CallInput = device },
        };
        return true;
    });

    public double? GetVolume(string device) { lock (_gate) return _levels[device].Volume; }
    public bool? GetMuted(string device) { lock (_gate) return _levels[device].Muted; }
    public bool SetVolume(string device, double volume) => Change(() => { _levels[device] = (volume, _levels[device].Muted); return true; });
    public bool SetMuted(string device, bool muted) => Change(() => { _levels[device] = (_levels[device].Volume, muted); return true; });
    public bool SetAppVolume(string app, double volume) => ForApp(app, s => s with { Volume = volume });
    public bool SetAppMuted(string app, bool muted) => ForApp(app, s => s with { Muted = muted });
    public bool SetAppOutput(string app, string device) => ForApp(app, s => s with { Rule = device, Device = device.Length > 0 ? device : _state.Output });

    /// <summary>Connects or disconnects a device in the same way as Windows: the default moves to the speakers.</summary>
    public void Connect(string device, bool active) => Change(() =>
    {
        string Next(string current, string other) => !active && current == device ? other : current;
        _state = _state with
        {
            Devices = [.. _state.Devices.Select(d => d.Id == device ? d with { Active = active, Unplugged = !active } : d)],
            Output = Next(_state.Output, Speakers), CallOutput = Next(_state.CallOutput, Speakers),
            Input = Next(_state.Input, Microphone), CallInput = Next(_state.CallInput, Microphone),
        };
        return true;
    });

    /// <summary>Shows the same situation as the demo of the codec add-on.</summary>
    public void Apply(DemoScenario scenario)
    {
        Change(() =>
        {
            bool quiet = scenario is DemoScenario.StreamingNoAudio or DemoScenario.ConnectedIdle;
            _state = _first with { Sessions = [.. _first.Sessions.Select(s => s with { Playing = s.Playing && !quiet })] };
            return true;
        });
        if (scenario == DemoScenario.NoBluetoothDevice) Connect(Headset, false);
        if (scenario != DemoScenario.HfpCallActive) return;
        SetDefault(HeadsetMic, false);
        SetDefault(HeadsetMic, true);
        Record(HeadsetMic);
    }

    /// <summary>Presets for --demo. The real app starts with empty presets.</summary>
    public static PresetFile Presets
    {
        get
        {
            DeviceRef headset = new(Headset, "EDIFIER WH950NB"), array = new(Microphone, "Microphone Array"), usb = new(UsbMic, "HyperX QuadCast S");
            return new(1,
            [
                new("Game") { Output = headset, Input = array, Volume = 70, Equalizer = "Footsteps" },
                new("Discord") { Output = headset, Input = usb },
                new("Zoom") { Output = headset, Input = array, Calls = DeviceRef.Same, Volume = 55, MicVolume = 75, MicMuted = false, Equalizer = "Voice" },
                new("OBS") { Output = headset, Input = usb, Equalizer = "Flat" },
                new("Music") { Output = headset, Volume = 65, Equalizer = "Warm" },
            ]);
        }
    }

    public void Record(string? input) => Change(() =>
    {
        _state = _state with { Recording = input is null ? new HashSet<string>() : new HashSet<string> { input } };
        return true;
    });

    private bool ForApp(string app, Func<AudioSession, AudioSession> change) => Change(() =>
    {
        _state = _state with { Sessions = [.. _state.Sessions.Select(s => s.App.Key == app ? change(s) : s)] };
        return true;
    });

    private bool Change(Func<bool> change)
    {
        bool ok;
        lock (_gate) ok = change();
        Changed?.Invoke();
        return ok;
    }
}
