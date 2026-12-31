using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Windows.Media.Imaging;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

/// <summary>Finds and keeps one picture for each device. Only the model name goes to the picture sites.</summary>
public sealed class DevicePictures
{
    private sealed record Entry(string? Model, BitmapSource? Image, string? Source, bool Custom);

    private readonly string _folder;
    private readonly Dictionary<string, Entry> _entries = [];
    private readonly HashSet<string> _pending = [];
    private readonly Dictionary<string, DateTime> _retry = [];
    private readonly SemaphoreSlim _downloads = new(1);
    private CancellationTokenSource _stop = new();
    private List<DeviceItem> _items = [];

    public event Action? Changed;
    public bool Enabled { get; private set; }

    public DevicePictures(string folder)
    {
        _folder = folder;
        Enabled = !File.Exists(Path.Combine(folder, "offline"));
    }

    public void SetEnabled(bool enabled)
    {
        Directory.CreateDirectory(_folder);
        string flag = Path.Combine(_folder, "offline");
        if (enabled) File.Delete(flag);
        else
        {
            File.WriteAllText(flag, "");
            _stop.Cancel();
            _stop.Dispose();
            _stop = new();
        }
        Enabled = enabled;
    }

    // The output and the microphone of one headset are the same product. Built-in devices all share the container of the PC.
    private static string Key(DeviceItem item) => item.Device is { Kind: "Bluetooth" or "USB", Container.Length: > 0 } device &&
        !device.Container.TrimEnd('}').EndsWith("ffffffffffff", StringComparison.OrdinalIgnoreCase) ? device.Container : item.Id;

    private static string? Bundled(string? model) => model switch { "WH950NB" => "Ivory", "Galaxy Buds3 FE" => "Buds", _ => null };

    private string PathFor(string key, string suffix) =>
        Path.Combine(_folder, Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(key))) + suffix);

    public string? Source(DeviceItem item) => _entries.GetValueOrDefault(Key(item))?.Source;
    public bool HasCustom(DeviceItem item) => _entries.GetValueOrDefault(Key(item))?.Custom == true;
    public bool Searching(DeviceItem item) => _pending.Contains(Key(item));

    /// <summary>Call this while a window is visible. It does not search for pictures in the background.</summary>
    public void Observe(IEnumerable<DeviceItem> items)
    {
        _items = [.. items.Where(i => i.Device is not null)];
        foreach (var device in _items.GroupBy(Key).ToList())
        {
            if (!_entries.TryGetValue(device.Key, out var entry))
            {
                _entries[device.Key] = entry = new(device.Select(i => i.Device!.PictureModel).FirstOrDefault(m => m is not null), null, null, false);
                _ = Load(device.Key);
            }
            else if (Enabled && entry is { Image: null, Model: { } model } && Bundled(model) is null && device.Any(i => i.Connected) &&
                _retry.GetValueOrDefault(device.Key) < DateTime.UtcNow) _ = Fetch(device.Key, model);
            foreach (var item in device) Show(item, entry);
        }
    }

    private static void Show(DeviceItem item, Entry entry)
    {
        item.Picture = entry.Image;
        item.Tilt = entry is { Model: "WH950NB", Custom: false };
    }

    private async Task Load(string key)
    {
        string custom = PathFor(key, ".custom.png"), found = PathFor(key, ".png");
        var entry = _entries[key] with { Image = null, Source = null, Custom = File.Exists(custom) };
        string? asset = Bundled(entry.Model), path = entry.Custom ? custom : File.Exists(found) ? found : null;
        try
        {
            entry = entry with { Image = await Task.Run(() => path is not null ? Read(path) : asset is null ? null : Asset(asset)) };
            string source = PathFor(key, entry.Custom ? ".custom.source" : ".source");
            if (path is not null && File.Exists(source) && new FileInfo(source).Length < 2048 && File.ReadAllText(source) is var link && PictureSearch.IsSource(link))
                entry = entry with { Source = link };
        }
        catch (Exception) { } // A damaged picture must not stop the audio controls.
        _entries[key] = entry;
        foreach (var item in _items.Where(i => Key(i) == key)) Show(item, entry);
        Changed?.Invoke();
    }

    private async Task Fetch(string key, string model)
    {
        if (!_pending.Add(key)) return;
        var token = _stop.Token;
        Changed?.Invoke();
        try
        {
            string miss = PathFor(key, ".miss");
            if (File.GetLastWriteTimeUtc(miss).AddDays(1) is var retry && retry > DateTime.UtcNow)
            {
                _retry[key] = retry;
                return;
            }
            await _downloads.WaitAsync(token);
            try
            {
                using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
                timeout.CancelAfter(TimeSpan.FromSeconds(20));
                if (await PictureSearch.FindAsync(model, timeout.Token) is not { } found)
                {
                    _retry[key] = DateTime.UtcNow.AddDays(1);
                    Directory.CreateDirectory(_folder);
                    File.WriteAllText(miss, "");
                    return;
                }
                await Task.Run(() => Save(PathFor(key, ".png"), Decode(found.Bytes)), token);
                File.WriteAllText(PathFor(key, ".source"), found.Source);
            }
            finally { _downloads.Release(); }
            await Load(key);
        }
        catch (Exception)
        {
            if (!token.IsCancellationRequested) _retry[key] = DateTime.UtcNow.AddMinutes(30);
        }
        finally
        {
            _pending.Remove(key);
            Changed?.Invoke();
        }
    }

    public static BitmapSource Decode(byte[] bytes)
    {
        if (bytes.Length is < 8 or > 6 * 1024 * 1024 ||
            !(bytes.AsSpan().StartsWith(new byte[] { 137, 80, 78, 71, 13, 10, 26, 10 }) ||
              bytes.AsSpan().StartsWith(new byte[] { 255, 216, 255 })))
            throw new InvalidDataException("Choose a PNG or JPEG up to 6 MB.");
        using var stream = new MemoryStream(bytes);
        var frame = BitmapDecoder.Create(stream, BitmapCreateOptions.DelayCreation, BitmapCacheOption.None).Frames[0];
        if ((long)frame.PixelWidth * frame.PixelHeight > 16_000_000 || frame.PixelHeight < 1 || frame.PixelWidth < 1)
            throw new InvalidDataException("Choose an image up to 16 megapixels.");
        stream.Position = 0;
        var result = new BitmapImage();
        result.BeginInit();
        result.CacheOption = BitmapCacheOption.OnLoad;
        result.StreamSource = stream;
        if (frame.PixelWidth >= frame.PixelHeight) result.DecodePixelWidth = Math.Min(448, frame.PixelWidth);
        else result.DecodePixelHeight = Math.Min(448, frame.PixelHeight);
        result.EndInit();
        result.Freeze();
        return result;
    }

    public static BitmapSource Asset(string name)
    {
        var image = new BitmapImage();
        image.BeginInit();
        image.UriSource = new Uri($"pack://application:,,,/WindowsHiResBt;component/Assets/{name}.png");
        image.CacheOption = BitmapCacheOption.OnLoad;
        image.DecodePixelWidth = 448;
        image.EndInit();
        image.Freeze();
        return image;
    }

    private static BitmapSource Read(string path)
    {
        if (new FileInfo(path).Length > 6 * 1024 * 1024) throw new InvalidDataException();
        return Decode(File.ReadAllBytes(path));
    }

    private void Save(string path, BitmapSource bitmap)
    {
        Directory.CreateDirectory(_folder);
        string temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            var encoder = new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using (var file = File.Create(temp)) encoder.Save(file);
            File.Move(temp, path, true);
        }
        finally { File.Delete(temp); }
    }

    // Without a bitmap, the device gets its automatic picture again.
    public void SetCustom(DeviceItem item, BitmapSource? bitmap, string? source)
    {
        string key = Key(item);
        Directory.CreateDirectory(_folder);
        if (bitmap is null)
        {
            foreach (string suffix in new[] { ".custom.png", ".png", ".miss", ".source" }) File.Delete(PathFor(key, suffix));
            _retry.Remove(key);
        }
        else Save(PathFor(key, ".custom.png"), bitmap);
        if (source is not null && bitmap is not null) File.WriteAllText(PathFor(key, ".custom.source"), source);
        else File.Delete(PathFor(key, ".custom.source"));
        _entries.TryAdd(key, new(item.Device?.PictureModel, null, null, false));
        _ = Load(key);
    }

    public void Stop() => _stop.Cancel();
}
