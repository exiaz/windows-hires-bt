using System.ComponentModel;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Windows;
using System.Windows.Media.Imaging;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

public sealed class DevicePictures : INotifyPropertyChanged
{
    private readonly string _folder;
    private readonly HashSet<string> _pending = [];
    private readonly SemaphoreSlim _downloads = new(1);
    private CancellationTokenSource _stop = new();
    private readonly Dictionary<string, DateTime> _retry = [];
    private readonly HashSet<string> _ready = [];
    private string _selection = "";
    private string? _model;
    private bool _visible;
    private int _revision;

    public event PropertyChangedEventHandler? PropertyChanged;
    private void Notify() => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(string.Empty));
    public BitmapSource? Image { get; private set; }
    public string? Source { get; private set; }
    public bool Enabled { get; private set; }
    public bool Searching => _pending.Contains(_selection);
    public bool HasCustom { get; private set; }
    public bool TiltPicture => IsEdifier && !HasCustom;
    public bool IsEdifier => _model == "WH950NB";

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

    private string PathFor(string key, string suffix) =>
        Path.Combine(_folder, Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(key))) + suffix);

    public void Observe(MainViewModel vm, bool visible)
    {
        string key = vm.HasDevices ? vm.SelectedDeviceKey : "";
        if (_selection != key || _visible != visible)
        {
            _selection = key;
            _model = vm.HasDevices ? PictureSearch.Model(vm.HeaderDeviceName) : null;
            _visible = visible;
            Reload();
        }
        if (!Enabled) return;
        foreach (var entry in vm.Devices)
        {
            string id = entry.DeviceKey;
            if (!entry.Present || id.Length == 0 || _ready.Contains(id) || _pending.Contains(id) ||
                _retry.GetValueOrDefault(id) > DateTime.UtcNow) continue;
            string? model = PictureSearch.Model(entry.DisplayName);
            if (model is null or "WH950NB" or "Galaxy Buds3 FE")
            {
                _ready.Add(id);
                continue;
            }
            _ = FetchAsync(id, model);
        }
    }

    private async Task FetchAsync(string id, string model)
    {
        if (id.Length == 0 || !_pending.Add(id)) return;
        var token = _stop.Token;
        Notify();
        try
        {
            await _downloads.WaitAsync(token);
            try
            {
                string auto = PathFor(id, ".png");
                if (File.Exists(PathFor(id, ".custom.png")) || File.Exists(auto))
                {
                    _ready.Add(id);
                    return;
                }
                string miss = PathFor(id, ".miss");
                DateTime retry = File.GetLastWriteTimeUtc(miss).AddDays(1);
                if (retry > DateTime.UtcNow)
                {
                    _retry[id] = retry;
                    return;
                }
                using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
                timeout.CancelAfter(TimeSpan.FromSeconds(12));
                var found = await PictureSearch.FindAsync(model, timeout.Token);
                if (found is null)
                {
                    _retry[id] = DateTime.UtcNow.AddDays(1);
                    Directory.CreateDirectory(_folder);
                    File.WriteAllText(miss, "");
                    return;
                }

                var bitmap = await Task.Run(() => Decode(found.Value.Bytes), token);
                token.ThrowIfCancellationRequested();
                await Task.Run(() => Save(auto, bitmap), token);
                File.WriteAllText(PathFor(id, ".source"), found.Value.Source);
                _ready.Add(id);
                if (_selection == id) Reload();
            }
            finally { _downloads.Release(); }
        }
        catch (Exception)
        {
            if (!token.IsCancellationRequested) _retry[id] = DateTime.UtcNow.AddMinutes(30);
        }
        finally
        {
            _pending.Remove(id);
            Notify();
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

    private async void Reload()
    {
        int version = ++_revision;
        Image = null;
        Source = null;
        HasCustom = false;
        Notify();
        if (!_visible || _selection.Length == 0) return;
        string key = _selection;
        string custom = PathFor(key, ".custom.png");
        string cached = PathFor(key, ".png");
        string? asset = _model switch { "WH950NB" => "Ivory", "Galaxy Buds3 FE" => "Buds", _ => null };
        try
        {
            bool manual = File.Exists(custom);
            string? path = manual ? custom : File.Exists(cached) ? cached : null;
            var image = await Task.Run(() => path is not null ? Read(path) : asset is null ? null : Asset(asset));
            if (version != _revision) return;
            Image = image;
            HasCustom = manual;
            string source = PathFor(key, manual ? ".custom.source" : ".source");
            if (path != null && File.Exists(source) && new FileInfo(source).Length < 2048)
            {
                string link = File.ReadAllText(source);
                if (link.StartsWith("https://commons.wikimedia.org/wiki/File:", StringComparison.Ordinal)) Source = link;
            }
        }
        catch (Exception)
        {
            // A damaged thumbnail must not prevent the audio controls from opening.
            if (version == _revision) HasCustom = File.Exists(custom);
        }
        finally { if (version == _revision) Notify(); }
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

    public void SetCustom(string key, BitmapSource? bitmap, string? source)
    {
        if (key != _selection || key.Length == 0) return;
        string path = PathFor(key, ".custom.png");
        if (bitmap is null)
        {
            Directory.CreateDirectory(_folder);
            File.Delete(path);
            File.Delete(PathFor(key, ".png"));
            File.Delete(PathFor(key, ".miss"));
            File.Delete(PathFor(key, ".source"));
            _ready.Remove(key);
            _retry.Remove(key);
        }
        else Save(path, bitmap);
        if (source is not null && bitmap is not null) File.WriteAllText(PathFor(key, ".custom.source"), source);
        else File.Delete(PathFor(key, ".custom.source"));
        Reload();
    }

    public void Stop() => _stop.Cancel();
}
