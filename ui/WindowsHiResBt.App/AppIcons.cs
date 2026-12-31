using System.Windows.Media;
using System.Windows.Media.Imaging;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

/// <summary>Shows the original icons of apps on the Apps page and on presets with the name of an app.</summary>
public sealed class AppIcons
{
    private const int Size = 64; // Also sharp at 200% scaling.
    private readonly Dictionary<string, Task<ImageSource?>> _icons = [];
    private Task<IReadOnlyList<(string Name, string Id)>>? _installed;

    public void Observe(AudioViewModel audio)
    {
        foreach (var app in audio.Apps)
            if (app is { IsSystem: false, Icon: null }) _ = Show("app " + app.App.Key, () => AppIdentity.Icon(app.App, Size), app.Name, icon => app.Icon = icon);
        foreach (var preset in audio.Presets)
        {
            string name = preset.Name;
            // These two are not apps. "Game" would find Game Bar.
            if (name is "Game" or "Music") preset.Logo = null;
            else _ = Show("name " + name, () => null, name, icon => { if (preset.Name == name) preset.Logo = icon; });
        }
    }

    private async Task Show(string key, Func<AppIcon?> read, string name, Action<ImageSource?> show)
    {
        if (!_icons.TryGetValue(key, out var icon)) _icons[key] = icon = Find(read, name);
        show(await icon);
    }

    private async Task<ImageSource?> Find(Func<AppIcon?> read, string name)
    {
        try
        {
            if (await Task.Run(read) is { } own) return Image(own);
            // An app that hides its path, or a preset: use the Start menu entry with the same name, for example Zoom and "Zoom Workplace".
            var installed = await (_installed ??= Task.Run(AppIdentity.Installed));
            var match = installed.FirstOrDefault(a => a.Name.Equals(name, StringComparison.OrdinalIgnoreCase));
            if (match.Id is null) match = installed.FirstOrDefault(a => a.Name.StartsWith(name + " ", StringComparison.OrdinalIgnoreCase));
            return match.Id is null ? null : await Task.Run(() => AppIdentity.Icon(new AudioApp(0, match.Name, "", match.Id, false), Size)) is { } found ? Image(found) : null;
        }
        catch (Exception) { return null; } // Without an icon, the row shows a general symbol.
    }

    private static BitmapSource Image(AppIcon icon)
    {
        var image = BitmapSource.Create(icon.Width, icon.Height, 96, 96, PixelFormats.Pbgra32, null, icon.Pixels, icon.Width * 4);
        image.Freeze();
        return image;
    }
}
