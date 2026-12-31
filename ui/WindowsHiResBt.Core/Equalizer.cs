using System.Globalization;
using System.Text;
using Microsoft.Win32;

namespace WindowsHiResBt.Core;

public enum EqType { Peak, LowShelf, HighShelf }

public sealed record EqBand(EqType Type, double Frequency, double Gain, double Q)
{
    // NaN fails each comparison, so it is not valid.
    public bool IsValid => Enum.IsDefined(Type) && Frequency is >= 20 and <= 20000 && Gain is >= -12 and <= 12 && Q is >= 0.2 and <= 10;
}

public sealed record EqProfile(string Name, List<EqBand> Bands)
{
    public const int MaxBands = 10;
    public bool IsValid => Name is { Length: > 0 and <= Preset.MaxName } && !Name.Any(char.IsControl) &&
        Bands is { Count: > 0 and <= MaxBands } && Bands.All(b => b?.IsValid == true);
}

public sealed record EqFile(int Version, bool On, List<EqProfile> Profiles, Dictionary<string, string> Outputs)
{
    public static JsonFile<EqFile> In(string folder) => new(Path.Combine(folder, "equalizer.json"),
        f => f is { Version: 1, Profiles: { Count: > 0 and <= 50 } list, Outputs: { Count: <= 500 } } && list.All(p => p?.IsValid == true) &&
            f.Outputs.Values.All(name => list.Any(p => p.Name == name)));

    public static EqFile Default => new(1, true,
    [
        new("Flat", [P(60, 0, 1), P(250, 0, 1), P(1000, 0, 1), P(4000, 0, 1), P(10000, 0, 1)]),
        new("Warm", [Low(90, 4), P(250, 1.5, .9), P(1200, -1.5, 1), P(3600, -2, 1.4), High(9000, -1)]),
        new("Footsteps", [Low(100, -5), P(300, -2, 1), P(2200, 3, 1.1), P(4200, 5, 1.6), High(10000, 1)]),
        new("Voice", [Low(120, -4), P(400, -2, 1), P(1800, 2.5, 1), P(3200, 3, 1.2), High(9000, -1)]),
    ], []);

    private static EqBand P(double f, double gain, double q) => new(EqType.Peak, f, gain, q);
    private static EqBand Low(double f, double gain) => new(EqType.LowShelf, f, gain, .7);
    private static EqBand High(double f, double gain) => new(EqType.HighShelf, f, gain, .7);
}

public static class EqResponse
{
    public static readonly double[] Frequencies = [.. Enumerable.Range(0, 121).Select(i => 20 * Math.Pow(1000, i / 120.0))];

    // Audio EQ Cookbook filters at 48 kHz, the same types that Equalizer APO uses.
    public static double Gain(IEnumerable<EqBand> bands, double frequency) => bands.Sum(band =>
    {
        double w = 2 * Math.PI * band.Frequency / 48000, a = Math.Pow(10, band.Gain / 40), c = Math.Cos(w);
        double alpha = Math.Sin(w) / (2 * band.Q), r = 2 * Math.Sqrt(a) * alpha, s = band.Type == EqType.HighShelf ? -1 : 1;
        double[] k = band.Type == EqType.Peak
            ? [1 + alpha * a, -2 * c, 1 - alpha * a, 1 + alpha / a, -2 * c, 1 - alpha / a]
            : [a * (a + 1 - s * (a - 1) * c + r), 2 * s * a * (a - 1 - s * (a + 1) * c), a * (a + 1 - s * (a - 1) * c - r),
               a + 1 + s * (a - 1) * c + r, -2 * s * (a - 1 + s * (a + 1) * c), a + 1 + s * (a - 1) * c - r];
        double z = 2 * Math.PI * frequency / 48000;
        double Power(double x, double y, double v) =>
            Math.Pow(x + y * Math.Cos(z) + v * Math.Cos(2 * z), 2) + Math.Pow(y * Math.Sin(z) + v * Math.Sin(2 * z), 2);
        return 10 * Math.Log10(Power(k[0], k[1], k[2]) / Power(k[3], k[4], k[5]));
    });

    // Lowers the level so that no frequency becomes louder than the original. This prevents clipping.
    public static double Preamp(IReadOnlyList<EqBand> bands) => Math.Floor(-10 * Math.Max(0, Frequencies.Max(f => Gain(bands, f)))) / 10 + 0.0;
}

/// <summary>Writes the settings of this app for Equalizer APO. It does not install or attach Equalizer APO.</summary>
public sealed class EqualizerApo(string? folder, Func<string, bool> attached)
{
    private const string OwnFile = "WindowsAudioControl.txt", IncludeLine = "Include: " + OwnFile;
    // Equalizer APO before and after the Windows mixer.
    private static readonly string[] Filters = ["{EACD2258-FCAC-4FF4-B36D-419E924A6D79}", "{EC1CC9CE-FAED-4822-828A-82A81A6F018F}"];

    public bool Installed => folder is not null;
    public bool IsAttached(string output) => Installed && attached(output);
    private string Config => Path.Combine(folder!, "config.txt");
    public string OwnPath => Path.Combine(folder!, OwnFile);

    public static EqualizerApo Find()
    {
        using var key = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64).OpenSubKey(@"SOFTWARE\EqualizerAPO");
        return new(key?.GetValue("ConfigPath") is string path && Directory.Exists(path) ? path : null, HasFilter);
    }

    private static bool HasFilter(string output)
    {
        string guid = output[(output.LastIndexOf('.') + 1)..];
        using var key = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64)
            .OpenSubKey($@"SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render\{guid}\FxProperties");
        return key is not null && key.GetValueNames().SelectMany(n => key.GetValue(n) switch
        {
            string text => [text],
            string[] list => list,
            _ => [],
        }).Any(v => Filters.Contains(v, StringComparer.OrdinalIgnoreCase));
    }

    public bool IsIncluded()
    {
        try { return File.Exists(Config) && File.ReadLines(Config).Any(l => l.Trim().Equals(IncludeLine, StringComparison.OrdinalIgnoreCase)); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return false; }
    }

    // The caller must ask the user first, because config.txt belongs to the user.
    public bool Include()
    {
        try
        {
            if (IsIncluded()) return true;
            bool exists = File.Exists(Config);
            if (exists) File.Copy(Config, $"{Config}.{DateTime.Now:yyyyMMddHHmmss}.bak");
            string text = exists ? File.ReadAllText(Config) : "";
            File.AppendAllText(Config, (text.Length == 0 || text.EndsWith('\n') ? "" : "\r\n") + IncludeLine + "\r\n");
            return IsIncluded();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return false; }
    }

    public bool Write(IEnumerable<(string Output, IReadOnlyList<EqBand> Bands)> outputs)
    {
        if (!Installed) return true;
        string temp = OwnPath + ".tmp";
        try
        {
            File.WriteAllText(temp, Text(outputs));
            File.Move(temp, OwnPath, true);
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return false; }
    }

    public static string Text(IEnumerable<(string Output, IReadOnlyList<EqBand> Bands)> outputs)
    {
        var text = new StringBuilder("# Windows Audio Control writes this file. Changes here are lost.\r\n");
        foreach (var (output, bands) in outputs)
        {
            // Only the device GUID. The name of a device can contain the name of its owner.
            if (!Guid.TryParse(output[(output.LastIndexOf('.') + 1)..], out Guid id) || !bands.All(b => b.IsValid)) continue;
            Line($"Device: {id:B}");
            Line($"Preamp: {EqResponse.Preamp(bands):0.0} dB");
            for (int i = 0; i < bands.Count; i++)
            {
                var b = bands[i];
                string type = b.Type switch { EqType.LowShelf => "LSC", EqType.HighShelf => "HSC", _ => "PK" };
                Line($"Filter {i + 1}: ON {type} Fc {b.Frequency:0.#} Hz Gain {b.Gain:0.0#} dB Q {b.Q:0.00##}");
            }
        }
        Line($"Device: all"); // Lines that follow the Include line must keep their effect.
        return text.ToString();
        void Line(FormattableString line) => text.Append(line.ToString(CultureInfo.InvariantCulture)).Append("\r\n");
    }
}
