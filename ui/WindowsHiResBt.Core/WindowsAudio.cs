using System.Runtime.InteropServices;
using static WindowsHiResBt.Core.CoreAudio;

namespace WindowsHiResBt.Core;

public sealed class WindowsAudio : IAudioControl, CoreAudio.IMMNotificationClient
{
    private readonly object _gate = new();
    private readonly IMMDeviceEnumerator _enumerator = (IMMDeviceEnumerator)new MMDeviceEnumerator();
    private readonly Dictionary<uint, AudioApp?> _apps = [];
    private volatile IReadOnlyList<AudioDevice>? _devices;
    private readonly CodecReader _codecs;
    private Guid _source = Guid.NewGuid();

    public event Action? Changed;

    public WindowsAudio()
    {
        _enumerator.RegisterEndpointNotificationCallback(this);
        _codecs = new CodecReader(() => Changed?.Invoke());
    }

    public void Dispose()
    {
        _codecs.Dispose();
        _enumerator.UnregisterEndpointNotificationCallback(this);
    }

    // Windows calls these on its own thread. Do not call Core Audio here.
    void IMMNotificationClient.OnDeviceStateChanged(string id, int state) => DevicesChanged();
    void IMMNotificationClient.OnDeviceAdded(string id) => DevicesChanged();
    void IMMNotificationClient.OnDeviceRemoved(string id) => DevicesChanged();
    void IMMNotificationClient.OnDefaultDeviceChanged(int flow, int role, string? id) => Changed?.Invoke();
    void IMMNotificationClient.OnPropertyValueChanged(string id, PropertyKey key)
    {
        if (key.Group == AudioDevices.DeviceGroup && key.Id == 14) DevicesChanged();
    }

    private void DevicesChanged()
    {
        _devices = null;
        Changed?.Invoke();
    }

    public AudioState Read()
    {
        lock (_gate)
        {
            var devices = _devices;
            if (devices is null) _devices = devices = AudioDevices.List(includeInactive: true);
            string output = Default(Render, 1), input = Default(Capture, 1);
            var volume = Open<IAudioEndpointVolume>(output);
            var inputVolume = Open<IAudioEndpointVolume>(input);
            float level = 0, inputLevel = 0;
            bool muted = false, inputMuted = false;
            volume?.GetMasterVolumeLevelScalar(out level);
            volume?.GetMute(out muted);
            inputVolume?.GetMasterVolumeLevelScalar(out inputLevel);
            inputVolume?.GetMute(out inputMuted);

            var sessions = Sessions().Select(s =>
            {
                float appLevel = 0;
                bool appMuted = false;
                s.Volume?.GetMasterVolume(out appLevel);
                s.Volume?.GetMute(out appMuted);
                return new AudioSession(s.App, s.Device, appLevel * 100, appMuted, s.State == 1,
                    s.App.IsSystemSounds ? null : UnofficialAudio.GetAppOutput(s.App.ProcessId));
            }).ToList();
            var recording = devices.Where(d => d is { IsInput: true, Active: true } && OpenSessions(d.Id).Any(s => s.State == 1))
                .Select(d => d.Id).ToHashSet();
            var codecs = new Dictionary<string, string>();
            foreach (var device in devices.Where(d => d is { IsInput: false, Active: true, Address: not 0 }))
                if (_codecs.CodecOf(device.Address) is { } codec) codecs[device.Id] = codec;
            return new AudioState(devices, output, input, Default(Render, 2), Default(Capture, 2),
                level * 100, muted, inputLevel * 100, inputMuted, sessions, recording, codecs);
        }
    }

    // Windows gives a level only while an app records. This app does not open the microphone itself.
    public double ReadLevel(string input)
    {
        lock (_gate) return Open<IAudioMeterInformation>(input) is { } meter && meter.GetPeakValue(out float peak) == 0 ? peak : 0;
    }

    public bool SetDefault(string device, bool calls) => SetDefault(device, calls, out _);

    public bool SetDefault(string device, bool calls, out string error)
    {
        lock (_gate)
        {
            error = "Device is not active";
            if (AudioDevices.List().FirstOrDefault(d => d.Id == device) is not { } target) return false;
            int flow = target.IsInput ? Capture : Render;
            int[] roles = calls ? [2] : [0, 1];
            foreach (int role in roles)
            {
                if (Default(flow, role) == device) continue;
                int hr = UnofficialAudio.SetDefaultDevice(device, role);
                if (hr == 0) continue;
                error = $"SetDefaultEndpoint role {role} HRESULT 0x{hr:X8}";
                return false;
            }
            bool ok = Eventually(() => roles.All(role => Default(flow, role) == device));
            error = ok ? "" : "Default endpoint read-back mismatch";
            return ok;
        }
    }

    public double? GetVolume(string device)
    {
        lock (_gate) return Open<IAudioEndpointVolume>(device) is { } v && v.GetMasterVolumeLevelScalar(out float level) == 0 ? level * 100 : null;
    }

    public bool SetVolume(string device, double volume)
    {
        lock (_gate)
            return Open<IAudioEndpointVolume>(device) is { } v &&
                v.SetMasterVolumeLevelScalar((float)Math.Clamp(volume / 100, 0, 1), ref _source) == 0 &&
                // Windows can still report the old level for a moment after the change.
                Eventually(() => v.GetMasterVolumeLevelScalar(out float level) == 0 && Math.Abs(level * 100 - volume) < 2);
    }

    public bool? GetMuted(string device)
    {
        lock (_gate) return Open<IAudioEndpointVolume>(device) is { } v && v.GetMute(out bool muted) == 0 ? muted : null;
    }

    public bool SetMuted(string device, bool muted)
    {
        lock (_gate)
            return Open<IAudioEndpointVolume>(device) is { } v && v.SetMute(muted, ref _source) >= 0 &&
                Eventually(() => v.GetMute(out bool now) == 0 && now == muted);
    }

    public bool SetAppVolume(string app, double volume) =>
        ForApp(app, v => v.SetMasterVolume((float)Math.Clamp(volume / 100, 0, 1), ref _source) == 0);

    public bool SetAppMuted(string app, bool muted) => ForApp(app, v => v.SetMute(muted, ref _source) >= 0);

    public bool SetAppOutput(string app, string device)
    {
        lock (_gate)
        {
            var ids = Sessions().Where(s => s.App.Key == app && !s.App.IsSystemSounds).Select(s => s.App.ProcessId).Distinct().ToList();
            return ids.Count > 0 && ids.All(pid => UnofficialAudio.SetAppOutput(pid, device)) &&
                ids.All(pid => UnofficialAudio.GetAppOutput(pid)?.Equals(device, StringComparison.OrdinalIgnoreCase) == true);
        }
    }

    private bool ForApp(string app, Func<ISimpleAudioVolume, bool> change)
    {
        lock (_gate)
        {
            var targets = Sessions().Where(s => s.App.Key == app).ToList();
            return targets.Count > 0 && targets.Count(s => s.Volume is not null && change(s.Volume)) == targets.Count;
        }
    }

    public bool ConsoleMatches(AudioState state)
    {
        lock (_gate) return Default(Render, 0) == state.Output && Default(Capture, 0) == state.Input;
    }

    private string Default(int flow, int role) =>
        _enumerator.GetDefaultAudioEndpoint(flow, role, out var device) == 0 && device.GetId(out string id) == 0 ? id : "";

    private T? Open<T>(string device) where T : class
    {
        if (device.Length == 0 || _enumerator.GetDevice(device, out var found) != 0) return null;
        Guid id = typeof(T).GUID;
        return found.Activate(ref id, 23, IntPtr.Zero, out object result) == 0 ? result as T : null;
    }

    private readonly record struct Session(IAudioSessionControl2 Control, int State);
    private readonly record struct AppSession(AudioApp App, string Device, int State, ISimpleAudioVolume? Volume);

    private IEnumerable<Session> OpenSessions(string device)
    {
        if (Open<IAudioSessionManager2>(device) is not { } manager || manager.GetSessionEnumerator(out var sessions) != 0 ||
            sessions.GetCount(out int count) != 0) yield break;
        for (int i = 0; i < count; i++)
            if (sessions.GetSession(i, out object session) == 0 && session is IAudioSessionControl2 control &&
                control.GetState(out int state) == 0 && state != 2) yield return new Session(control, state); // 2: expired
    }

    private List<AppSession> Sessions()
    {
        var found = new List<AppSession>();
        var seen = new HashSet<uint>();
        foreach (var device in AudioDevices.Endpoints(_enumerator, Render, Active))
        {
            if (device.GetId(out string id) != 0) continue;
            foreach (var (control, state) in OpenSessions(id))
            {
                bool system = control.IsSystemSoundsSession() == 0;
                if (control.GetProcessId(out uint pid) < 0 || (pid == 0 && !system)) continue;
                if (system) pid = 0;
                seen.Add(pid);
                if (!_apps.TryGetValue(pid, out var app))
                    _apps[pid] = app = system ? new AudioApp(0, "System sounds", "", "", true) : AppIdentity.Read(pid);
                if (app is not null) found.Add(new AppSession(app, id, state, control as ISimpleAudioVolume));
            }
        }
        // Windows can give the ID of a closed process to another app.
        foreach (uint pid in _apps.Keys.Where(p => !seen.Contains(p)).ToList()) _apps.Remove(pid);
        return found;
    }

    private static bool Eventually(Func<bool> check)
    {
        for (int i = 0; i < 20; i++)
        {
            if (check()) return true;
            Thread.Sleep(50);
        }
        return check();
    }
}
