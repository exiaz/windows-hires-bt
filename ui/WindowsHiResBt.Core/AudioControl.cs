namespace WindowsHiResBt.Core;

// Device is the output that plays the session now. Rule is the output that the user chose for the app:
// empty means the default output, and null means that this app cannot have its own output.
public sealed record AudioSession(AudioApp App, string Device, double Volume, bool Muted, bool Playing, string? Rule);

public sealed record AudioState(
    IReadOnlyList<AudioDevice> Devices, string Output, string Input, string CallOutput, string CallInput,
    double Volume, bool Muted, double InputVolume, bool InputMuted, IReadOnlyList<AudioSession> Sessions,
    IReadOnlySet<string> Recording, // Inputs that an app uses now.
    IReadOnlyDictionary<string, string> Codecs) // Codec by device ID. A missing entry means that the codec is unknown.
{
    public static readonly AudioState Empty = new([], "", "", "", "", 0, false, 0, false, [], new HashSet<string>(), new Dictionary<string, string>());
    public AudioDevice? Device(string id) => Devices.FirstOrDefault(d => d.Id == id);
}

/// <summary>
/// Reads and changes Windows audio. Each method can block, so do not call it on the UI thread.
/// A change returns true only after the new state was read back.
/// </summary>
public interface IAudioControl : IDisposable
{
    event Action? Changed; // Raised on another thread.
    AudioState Read();
    double ReadLevel(string input);
    // The device ID decides between output and input. Calls is the Windows communications role.
    bool SetDefault(string device, bool calls);
    double? GetVolume(string device);
    bool SetVolume(string device, double volume);
    bool? GetMuted(string device);
    bool SetMuted(string device, bool muted);
    bool SetAppVolume(string app, double volume);
    bool SetAppMuted(string app, bool muted);
    bool SetAppOutput(string app, string device);
}
