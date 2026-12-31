using System.Collections.ObjectModel;

namespace WindowsHiResBt.Core;

public sealed class BandItem(int number, EqBand band, Action changed) : Observable
{
    private EqBand _band = band;
    public static readonly string[] Types = ["Peak", "Low shelf", "High shelf"];
    public int Number => number;
    public EqBand Band => _band;
    public string TypeName { get => Types[(int)_band.Type]; set => Change(_band with { Type = (EqType)Math.Max(0, Array.IndexOf(Types, value)) }); }
    public double Frequency { get => _band.Frequency; set => Change(_band with { Frequency = Math.Round(Math.Clamp(value, 20, 20000)) }); }
    public double Gain { get => _band.Gain; set => Change(_band with { Gain = Math.Round(Math.Clamp(value, -12, 12), 1) }); }
    public double Q { get => _band.Q; set => Change(_band with { Q = Math.Round(Math.Clamp(value, .2, 10), 2) }); }

    internal void Load(EqBand band)
    {
        _band = band;
        Notify(null);
    }

    private void Change(EqBand band)
    {
        if (band != _band && band.IsValid)
        {
            _band = band;
            changed();
        }
        Notify(null); // A value out of range goes back to the last valid value.
    }
}

/// <summary>Equalizer profiles, and the profile of each output.</summary>
public sealed class EqualizerViewModel : Observable
{
    private readonly JsonFile<EqFile> _store;
    private readonly Func<EqualizerApo> _find;
    private EqualizerApo _apo;
    private EqFile _file;
    private DeviceItem? _output;
    private int _selected;
    private bool _attached, _included, _savePending;

    public EqualizerViewModel(string folder, Func<EqualizerApo> find)
    {
        _store = EqFile.In(folder);
        _file = _store.Load() ?? EqFile.Default;
        _find = find;
        _apo = find();
        Check();
    }

    public event Action? CurveChanged;
    public bool Installed => _apo.Installed;
    public bool NeedsConsent => Installed && !_included;
    public bool SettingsDamaged => _store.Damaged;
    // Without the line in config.txt, Equalizer APO does not read the settings of this app.
    public bool On => Installed && _included && _file.On;
    public bool ShowNotActive => Installed && _included && _output is not null && !_attached;
    public string State => !Installed ? "Not installed" : !_included ? "Not set up" : _file.On ? "On" : "Bypass";
    public IReadOnlyList<string> Profiles => [.. _file.Profiles.Select(p => p.Name)];
    public ObservableCollection<BandItem> Bands { get; } = [];
    public BandItem? Band => _selected < Bands.Count ? Bands[_selected] : null;
    public int Selected { get => _selected; set { if (value >= 0 && value < Bands.Count && Set(ref _selected, value)) Notify(nameof(Band)); } }
    public string PreampText => $"Preamp {EqResponse.Preamp([.. Bands.Select(b => b.Band)]):0.0} dB · Auto".Replace("-", "−");
    public string Profile => ProfileOf(_output?.Id ?? "");

    public DeviceItem? Output
    {
        get => _output;
        set
        {
            if (value is null || !Set(ref _output, value)) return;
            Show();
        }
    }

    public string ProfileOf(string output) => _file.Outputs.GetValueOrDefault(output, _file.Profiles[0].Name);
    public IReadOnlyList<EqBand> BandsOf(string output) => _file.Profiles.First(p => p.Name == ProfileOf(output)).Bands;

    public void Check()
    {
        _apo = _find();
        _included = _apo.Installed && _apo.IsIncluded();
        Show();
    }

    // The user must agree before this app adds its line to config.txt.
    public bool SetUp()
    {
        bool ok = _apo.Write(Active()) && _apo.Include();
        Check();
        return ok;
    }

    public bool TurnOn(bool on)
    {
        _file = _file with { On = on };
        bool ok = Save();
        Notify(nameof(On));
        Notify(nameof(State));
        return ok;
    }

    public bool Choose(string output, string profile)
    {
        if (output.Length == 0 || _file.Profiles.All(p => p.Name != profile)) return false;
        _file = _file with { Outputs = new(_file.Outputs) { [output] = profile } };
        bool ok = Save();
        Show();
        return ok;
    }

    private void Show()
    {
        _attached = _output is not null && _apo.IsAttached(_output.Id);
        // The items stay in the list: a list that becomes empty loses its selected band in the window.
        var bands = BandsOf(_output?.Id ?? "");
        Selected = Math.Min(_selected, bands.Count - 1);
        while (Bands.Count > bands.Count) Bands.RemoveAt(Bands.Count - 1);
        for (int i = 0; i < bands.Count; i++)
        {
            if (i < Bands.Count) Bands[i].Load(bands[i]);
            else Bands.Add(new BandItem(i + 1, bands[i], BandChanged));
        }
        Notify(null);
        CurveChanged?.Invoke();
    }

    private void BandChanged()
    {
        string name = Profile;
        _file = _file with { Profiles = [.. _file.Profiles.Select(p => p.Name == name ? p with { Bands = [.. Bands.Select(b => b.Band)] } : p)] };
        Notify(nameof(PreampText));
        CurveChanged?.Invoke();
        _ = SaveSoon();
    }

    // A drag changes a band many times each second.
    private async Task SaveSoon()
    {
        if (_savePending) return;
        _savePending = true;
        await Task.Delay(250);
        Flush();
    }

    public void Flush()
    {
        if (!_savePending) return;
        _savePending = false;
        Save();
    }

    private bool Save() => _store.Save(_file) & (!_included || _apo.Write(Active()));

    private IEnumerable<(string, IReadOnlyList<EqBand>)> Active() =>
        _file.On ? _file.Outputs.Keys.Select(id => (id, BandsOf(id))) : [];
}
