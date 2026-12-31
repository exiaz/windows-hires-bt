using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Runtime.CompilerServices;

namespace WindowsHiResBt.Core;

public abstract class Observable : INotifyPropertyChanged
{
    public event PropertyChangedEventHandler? PropertyChanged;
    protected void Notify([CallerMemberName] string? name = null) => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));

    protected bool Set<T>(ref T field, T value, [CallerMemberName] string? name = null)
    {
        if (EqualityComparer<T>.Default.Equals(field, value)) return false;
        field = value;
        Notify(name);
        return true;
    }

    // Keeps the rows that did not change, so that keyboard focus stays on them.
    protected static void Sync<T>(ObservableCollection<T> target, IReadOnlyList<T> items)
    {
        if (target.SequenceEqual(items)) return;
        for (int i = target.Count - 1; i >= 0; i--)
            if (!items.Contains(target[i])) target.RemoveAt(i);
        for (int i = 0; i < items.Count; i++)
        {
            int old = target.IndexOf(items[i]);
            if (old < 0) target.Insert(i, items[i]);
            else if (old != i) target.Move(old, i);
        }
    }
}

/// <summary>One device in a list. An empty ID is the "Same as output" or "Default output" row.</summary>
public sealed class DeviceItem(string id, bool isInput) : Observable
{
    private string _title = "", _detail = "", _codec = "", _symbol = "";
    private bool _connected = true, _current, _tilt;
    private object? _picture;

    public string Id { get; } = id;
    public bool IsInput { get; } = isInput;
    public AudioDevice? Device { get; internal set; }
    public string Title { get => _title; internal set { if (Set(ref _title, value)) Notify(nameof(Spoken)); } }
    public string Detail { get => _detail; internal set { if (Set(ref _detail, value)) Notify(nameof(Spoken)); } }
    public string Codec { get => _codec; internal set => Set(ref _codec, value); }
    public string Symbol { get => _symbol; internal set => Set(ref _symbol, value); }
    public bool Connected { get => _connected; internal set => Set(ref _connected, value); }
    public bool IsCurrent { get => _current; internal set { if (Set(ref _current, value)) Notify(nameof(Spoken)); } }
    // The user interface sets the picture. This library does not use image types.
    public object? Picture { get => _picture; set => Set(ref _picture, value); }
    public bool Tilt { get => _tilt; set => Set(ref _tilt, value); }
    public string Spoken => string.Join(", ", new[] { Title, IsInput ? "input" : "output", IsCurrent ? "active" : Detail }.Where(t => t.Length > 0));
    public override string ToString() => Spoken;
}

public sealed class AppItem(AudioApp app, Action<AppItem> volumeChanged) : Observable
{
    private double _volume;
    private bool _muted;
    private string _note = "", _outputTitle = "";
    private string? _rule;
    private object? _icon;

    public AudioApp App { get; } = app;
    // The user interface sets the original icon of the app.
    public object? Icon { get => _icon; set => Set(ref _icon, value); }
    public string Name => App.Name;
    public bool IsSystem => App.IsSystemSounds;
    public bool CanChooseOutput => _rule is not null;
    public string? Rule { get => _rule; internal set { if (Set(ref _rule, value)) Notify(nameof(CanChooseOutput)); } }
    public string OutputTitle { get => _outputTitle; internal set => Set(ref _outputTitle, value); }
    public string Note { get => _note; internal set => Set(ref _note, value); }
    public bool Muted { get => _muted; internal set => Set(ref _muted, value); }
    public double Volume
    {
        get => _volume;
        set { if (Set(ref _volume, Math.Round(Math.Clamp(value, 0, 100)))) volumeChanged(this); }
    }
    internal void ShowVolume(double value) => Set(ref _volume, Math.Round(value), nameof(Volume));
    public override string ToString() => Name;
}

public sealed record Choice(string Title, object? Value)
{
    public bool IsUnset => Value is null;
    public override string ToString() => Title;
}

/// <summary>One part of a preset in the editor.</summary>
public sealed class PresetRow(string label, Func<IReadOnlyList<Choice>> choices, Func<Choice> current, Action<object?> choose) : Observable
{
    public string Label => label;
    public IReadOnlyList<Choice> Choices => choices();
    public Choice Current => current();
    public string Spoken => $"{label}, {Current.Title}";
    public void Choose(Choice choice) => choose(choice.Value);
    internal void Refresh() => Notify(null);
}

public sealed class PresetItem(Preset preset) : Observable
{
    private bool _applied, _edited;
    private object? _logo;
    private Preset _preset = preset;

    public Preset Preset
    {
        get => _preset;
        internal set { if (Set(ref _preset, value)) Notify(null); }
    }
    public string Name => Preset.Name;
    public bool IsApplied { get => _applied; internal set { if (Set(ref _applied, value)) Notify(nameof(Spoken)); } }
    public string Spoken => IsApplied ? $"{Name}, applied" : Name;
    public bool IsEdited { get => _edited; internal set => Set(ref _edited, value); }
    // The user interface sets the original icon of the app with the same name.
    public object? Logo { get => _logo; set => Set(ref _logo, value); }
    public string Symbol => Name switch { "Game" => "\uE7FC", "Music" => "\uE8D6", "Discord" => "\uE8BD", "Zoom" => "\uE714", "OBS" => "\uE7C8", _ => "\uE734" };
    public string Tip => Name switch
    {
        "Discord" => "In Discord, set Input and Output Device to \"Default\".",
        "Zoom" => "In Zoom, set Speaker and Microphone to \"Same as System\".",
        "OBS" => "In OBS, set Desktop Audio and Mic to \"Default\".",
        _ => "",
    };
    public override string ToString() => Name;
}

public sealed record MessageAction(string Label, Action Run);
