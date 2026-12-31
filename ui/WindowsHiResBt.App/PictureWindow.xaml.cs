using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media.Imaging;
using Microsoft.Win32;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

public partial class PictureWindow : Window
{
    private readonly DeviceItem _item;
    private readonly DevicePictures _pictures;
    private readonly CancellationTokenSource _closing = new();
    private BitmapSource? _draft;
    private string? _link;

    public PictureWindow(DeviceItem item, DevicePictures pictures)
    {
        InitializeComponent();
        DataContext = _item = item;
        _pictures = pictures;
        Model.Text = item.Device?.PictureModel ?? "";
        Colors.Visibility = Model.Text == "WH950NB" ? Visibility.Visible : Visibility.Collapsed;
        pictures.Changed += OnUpdate;
        Update();
    }

    protected override void OnClosed(EventArgs e)
    {
        _closing.Cancel();
        _pictures.Changed -= OnUpdate;
        base.OnClosed(e);
    }

    private void OnUpdate()
    {
        if (_draft is null) Update();
    }

    private void Update()
    {
        Preview.Source = _draft ?? _item.Picture;
        Glyph.Visibility = Preview.Source is null ? Visibility.Visible : Visibility.Collapsed;
        Save.IsEnabled = _draft is not null;
        _link = _draft is null ? _pictures.Source(_item) : _link;
        SourceButton.Visibility = _link is null ? Visibility.Collapsed : Visibility.Visible;
        Message.Text = _draft is not null ? "Preview" : _pictures.Searching(_item) ? "Searching…" : Preview.Source is null ? "No picture found" :
            _link is null || _pictures.HasCustom(_item) ? "Saved on this PC" : _link.Contains("ifixit", StringComparison.OrdinalIgnoreCase) ? "Found on iFixit" : "Found on Wikimedia Commons";
    }

    private void SetDraft(BitmapSource bitmap, string? source = null)
    {
        _draft = bitmap;
        _link = source;
        Update();
    }

    private void OnColor(object sender, RoutedEventArgs e) =>
        SetDraft(DevicePictures.Asset((string)((Button)sender).Content));

    private void OnFile(object sender, RoutedEventArgs e)
    {
        var picker = new OpenFileDialog { Filter = "Pictures|*.jpg;*.jpeg;*.png" };
        if (picker.ShowDialog(this) != true) return;
        try
        {
            if (new FileInfo(picker.FileName).Length > 6 * 1024 * 1024) throw new InvalidDataException();
            SetDraft(DevicePictures.Decode(File.ReadAllBytes(picker.FileName)));
        }
        catch (Exception) { Message.Text = "Choose a valid PNG or JPEG up to 6 MB and 16 MP."; }
    }

    private void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape) { Close(); return; }
        if (e.Key != Key.V || Keyboard.Modifiers != ModifierKeys.Control) return;
        try
        {
            if (Clipboard.GetImage() is not { } image) return;
            e.Handled = true;
            if ((long)image.PixelWidth * image.PixelHeight > 16_000_000) throw new InvalidDataException();
            double scale = Math.Min(1, 448.0 / Math.Max(image.PixelHeight, image.PixelWidth));
            SetDraft(new TransformedBitmap(image, new System.Windows.Media.ScaleTransform(scale, scale)));
        }
        catch (Exception) { Message.Text = "Cannot paste this picture."; }
    }

    private async void OnSearch(object sender, RoutedEventArgs e)
    {
        string model = Model.Text.Trim();
        if (model.Length < 3) { Message.Text = "Enter the model."; return; }
        Search.IsEnabled = false;
        Message.Text = "Searching…";
        try
        {
            var result = await PictureSearch.FindAsync(model, _closing.Token);
            if (result is null) Message.Text = "No match. Try Google Images.";
            else SetDraft(DevicePictures.Decode(result.Value.Bytes), result.Value.Source);
        }
        catch (Exception) { Message.Text = "Picture search unavailable."; }
        finally { Search.IsEnabled = true; }
    }

    private void OnWeb(object sender, RoutedEventArgs e)
    {
        if (!string.IsNullOrWhiteSpace(Model.Text))
            App.LaunchSettingsUri("https://www.google.com/search?udm=2&q=" + Uri.EscapeDataString(Model.Text.Trim() + " product png"));
    }
    private void OnSource(object sender, RoutedEventArgs e)
    {
        if (_link is not null) App.LaunchSettingsUri(_link);
    }

    private void OnReset(object sender, RoutedEventArgs e) => Commit(null);
    private void OnSave(object sender, RoutedEventArgs e) => Commit(_draft);
    private void OnCancel(object sender, RoutedEventArgs e) => Close();

    private void Commit(BitmapSource? image)
    {
        try
        {
            _pictures.SetCustom(_item, image, _link);
            Close();
        }
        catch (Exception) { Message.Text = "Cannot update the local picture."; }
    }
}
