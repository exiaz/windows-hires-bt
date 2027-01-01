namespace WindowsHiResBt.Core;

// The ID selects the device. The name is only for display.
public sealed record DeviceRef(string Id, string Name)
{
    public static readonly DeviceRef Same = new("same", "Same as output"), SameInput = new("same", "Same as input");
}

// A part without a value stays as it is in Windows.
public sealed record Preset(string Name)
{
    public DeviceRef? Output { get; init; }
    public DeviceRef? Input { get; init; }
    public DeviceRef? Calls { get; init; }
    public DeviceRef? CallMic { get; init; }
    public int? Volume { get; init; }
    public int? MicVolume { get; init; } // Of the input, as MicMuted.
    public bool? MicMuted { get; init; }
    public string? Equalizer { get; init; }

    public const int MaxName = 40;
    public bool IsEmpty => this == new Preset(Name);

    public bool IsValid()
    {
        return Name is { Length: > 0 and <= MaxName } && !Name.Any(char.IsControl) && Ok(Output) && Ok(Input) && Ok(Calls) && Ok(CallMic) &&
            (Volume is null or (>= 0 and <= 100)) && (MicVolume is null or (>= 0 and <= 100)) && (Equalizer is null or { Length: > 0 and <= MaxName });
        static bool Ok(DeviceRef? d) => d is null || (d.Id is { Length: > 0 and <= 512 } && d.Name is { Length: <= 512 });
    }
}

public sealed record PresetFile(int Version, List<Preset> Presets)
{
    public static readonly string[] Names = ["Game", "Discord", "Zoom", "OBS", "Music"];

    public static JsonFile<PresetFile> In(string folder) => new(Path.Combine(folder, "presets.json"),
        f => f is { Version: 1, Presets: { Count: <= 50 } list } && list.All(p => p?.IsValid() == true));
}
