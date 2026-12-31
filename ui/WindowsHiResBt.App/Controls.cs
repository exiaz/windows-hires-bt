using System.Collections;
using System.Globalization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using WindowsHiResBt.App.Win32;
using WindowsHiResBt.Core;

namespace WindowsHiResBt.App;

public delegate void PickedHandler(Picker sender, object item);

/// <summary>
/// A list that shows the state of Windows, not the last click. Current changes only when Windows reports the change.
/// </summary>
public sealed class Picker : ComboBox
{
    public static readonly DependencyProperty CurrentProperty = DependencyProperty.Register(nameof(Current), typeof(object), typeof(Picker));
    public static readonly DependencyProperty ChoicesProperty = DependencyProperty.Register(nameof(Choices), typeof(IEnumerable), typeof(Picker));
    public static readonly DependencyProperty FaceProperty = DependencyProperty.Register(nameof(Face), typeof(DataTemplate), typeof(Picker));
    public static readonly DependencyProperty HeaderProperty = DependencyProperty.Register(nameof(Header), typeof(string), typeof(Picker), new(""));
    public static readonly DependencyProperty FooterProperty = DependencyProperty.Register(nameof(Footer), typeof(string), typeof(Picker), new(""));

    // The open list keeps its rows while the state of Windows refreshes.
    public IEnumerable? Choices { get => (IEnumerable?)GetValue(ChoicesProperty); set => SetValue(ChoicesProperty, value); }
    public object? Current { get => GetValue(CurrentProperty); set => SetValue(CurrentProperty, value); }
    public DataTemplate? Face { get => (DataTemplate?)GetValue(FaceProperty); set => SetValue(FaceProperty, value); }
    public string Header { get => (string)GetValue(HeaderProperty); set => SetValue(HeaderProperty, value); }
    public string Footer { get => (string)GetValue(FooterProperty); set => SetValue(FooterProperty, value); }
    public event PickedHandler? Picked;
    public static bool AnyOpen { get; private set; }
    private bool _syncing;

    protected override void OnDropDownOpened(EventArgs e)
    {
        base.OnDropDownOpened(e);
        AnyOpen = true;
        _syncing = true;
        GetBindingExpression(ChoicesProperty)?.UpdateTarget();
        ItemsSource = Choices;
        string? current = Current?.ToString();
        SelectedItem = Items.Cast<object>().FirstOrDefault(i => i.Equals(Current)) ?? Items.Cast<object>().FirstOrDefault(i => i.ToString() == current);
        _syncing = false;
    }

    protected override void OnDropDownClosed(EventArgs e)
    {
        base.OnDropDownClosed(e);
        AnyOpen = false;
    }

    protected override void OnSelectionChanged(SelectionChangedEventArgs e)
    {
        base.OnSelectionChanged(e);
        if (!_syncing && e.AddedItems.Count > 0) Picked?.Invoke(this, e.AddedItems[0]!);
    }

    // In a closed ComboBox, one arrow key, letter or wheel step would already switch the device.
    protected override void OnPreviewKeyDown(KeyEventArgs e)
    {
        if (!IsDropDownOpen && e.Key is (Key.Up or Key.Down or Key.Home or Key.End or Key.PageUp or Key.PageDown or Key.Enter or Key.Space))
        {
            IsDropDownOpen = true;
            e.Handled = true;
        }
        base.OnPreviewKeyDown(e);
    }

    protected override void OnTextInput(TextCompositionEventArgs e)
    {
        if (IsDropDownOpen) base.OnTextInput(e);
    }

    protected override void OnMouseWheel(MouseWheelEventArgs e)
    {
        if (IsDropDownOpen) base.OnMouseWheel(e);
    }
}

/// <summary>The last levels of the microphone.</summary>
public sealed class LevelMeter : FrameworkElement
{
    public static readonly DependencyProperty StrokeProperty =
        DependencyProperty.Register(nameof(Stroke), typeof(Brush), typeof(LevelMeter), new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsRender));
    public Brush? Stroke { get => (Brush?)GetValue(StrokeProperty); set => SetValue(StrokeProperty, value); }
    private readonly double[] _levels = new double[32];

    public void Push(double level)
    {
        Array.Copy(_levels, 1, _levels, 0, _levels.Length - 1);
        _levels[^1] = Math.Sqrt(Math.Clamp(level, 0, 1)); // Speech is a small part of full scale.
        InvalidateVisual();
    }

    protected override void OnRender(DrawingContext context)
    {
        var pen = new Pen(Stroke, 2) { StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round };
        double step = ActualWidth / _levels.Length, middle = ActualHeight / 2;
        for (int i = 0; i < _levels.Length; i++)
        {
            double half = Math.Max(.5, _levels[i] * (ActualHeight - 4) / 2), x = (i + .5) * step;
            context.DrawLine(pen, new Point(x, middle - half), new Point(x, middle + half));
        }
    }
}

/// <summary>A small response curve without scales.</summary>
public sealed class EqCurve : FrameworkElement
{
    public static readonly DependencyProperty StrokeProperty =
        DependencyProperty.Register(nameof(Stroke), typeof(Brush), typeof(EqCurve), new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsRender));
    public static readonly DependencyProperty BandsProperty =
        DependencyProperty.Register(nameof(Bands), typeof(IReadOnlyList<EqBand>), typeof(EqCurve), new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsRender));
    public Brush? Stroke { get => (Brush?)GetValue(StrokeProperty); set => SetValue(StrokeProperty, value); }
    public IReadOnlyList<EqBand>? Bands { get => (IReadOnlyList<EqBand>?)GetValue(BandsProperty); set => SetValue(BandsProperty, value); }

    protected override void OnRender(DrawingContext context) =>
        context.DrawGeometry(null, new Pen(Stroke, 2) { LineJoin = PenLineJoin.Round }, Line(IsEnabled ? Bands ?? [] : [], new Size(ActualWidth, ActualHeight), 8, closed: false));

    // The curve from 20 Hz to 20 kHz. Range is the gain in dB at the top edge.
    internal static Geometry Line(IReadOnlyList<EqBand> bands, Size size, double range, bool closed)
    {
        var points = EqResponse.Frequencies.Select((f, i) => new Point(size.Width * i / (EqResponse.Frequencies.Length - 1),
            Math.Clamp(size.Height / 2 * (1 - EqResponse.Gain(bands, f) / range), 0, size.Height))).ToList();
        if (closed) points.AddRange([new(size.Width, size.Height / 2), new(0, size.Height / 2)]);
        var line = new StreamGeometry();
        using (var draw = line.Open())
        {
            draw.BeginFigure(points[0], closed, closed);
            draw.PolyLineTo(points[1..], true, true);
        }
        line.Freeze();
        return line;
    }
}

/// <summary>The response of the profile, with one point for each band. The user can drag the points.</summary>
public sealed class EqGraph : FrameworkElement
{
    private const double Range = 12, Radius = 11, Labels = 18;
    private static readonly double[] Lines = [50, 100, 200, 500, 1000, 2000, 5000, 10000];
    // Brushes of the palette. A change of the Windows theme draws the graph again.
    private static readonly Dictionary<string, DependencyProperty> Palette = new[] { "Ice", "Rim", "Sub", "Active", "SelectedInk", "Popup" }.ToDictionary(key => key, key =>
        DependencyProperty.Register(key, typeof(Brush), typeof(EqGraph), new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsRender)));
    private EqualizerViewModel? _equalizer;
    private int _drag = -1;

    public EqGraph()
    {
        foreach (var (key, property) in Palette) SetResourceReference(property, key);
        DataContextChanged += (_, e) =>
        {
            if (_equalizer is not null) Watch(_equalizer, false);
            _equalizer = e.NewValue as EqualizerViewModel;
            if (_equalizer is not null) Watch(_equalizer, true);
            InvalidateVisual();
        };
    }

    // The view model lives longer than the window.
    private void Watch(EqualizerViewModel equalizer, bool on)
    {
        equalizer.CurveChanged -= InvalidateVisual;
        equalizer.PropertyChanged -= OnChanged;
        if (!on) return;
        equalizer.CurveChanged += InvalidateVisual;
        equalizer.PropertyChanged += OnChanged;
    }

    private void OnChanged(object? sender, System.ComponentModel.PropertyChangedEventArgs e) => InvalidateVisual();

    private double PlotHeight => Math.Max(1, ActualHeight - Labels);
    private double X(double frequency) => Math.Log10(frequency / 20) / 3 * ActualWidth;
    private double Y(double gain) => PlotHeight / 2 * (1 - gain / Range);

    protected override void OnRender(DrawingContext context)
    {
        if (_equalizer is null || ActualWidth < 1) return;
        Brush Paint(string key) => (Brush?)GetValue(Palette[key]) ?? Brushes.Gray;
        double scale = VisualTreeHelper.GetDpi(this).PixelsPerDip;
        FormattedText Text(string text, Brush brush, FontWeight weight) => new(text, CultureInfo.InvariantCulture, FlowDirection.LeftToRight,
            new Typeface(new FontFamily("Segoe UI Variable Text, Segoe UI"), FontStyles.Normal, weight, FontStretches.Normal), 12, brush, scale);

        context.DrawRectangle(Brushes.Transparent, null, new Rect(RenderSize)); // The mouse also works between the lines.
        foreach (double gain in new[] { -6.0, 0, 6 })
        {
            var pen = new Pen(Paint("Rim"), 1);
            if (gain != 0) pen.DashStyle = new DashStyle([2, 5], 0);
            context.DrawLine(pen, new Point(0, Y(gain)), new Point(ActualWidth, Y(gain)));
            context.DrawText(Text(gain == 0 ? "0 dB" : gain > 0 ? "+6" : "−6", Paint("Sub"), FontWeights.Normal), new Point(2, Y(gain) - 19));
        }
        foreach (double f in Lines)
        {
            context.PushOpacity(.45);
            context.DrawLine(new Pen(Paint("Rim"), 1), new Point(X(f), 0), new Point(X(f), PlotHeight));
            context.Pop();
            var label = Text(f < 1000 ? $"{f}" : $"{f / 1000}k", Paint("Sub"), FontWeights.Normal);
            context.DrawText(label, new Point(X(f) - label.Width / 2, PlotHeight + 3));
        }

        context.PushOpacity(_equalizer.On ? 1 : .35);
        EqBand[] bands = [.. _equalizer.Bands.Select(b => b.Band)];
        var size = new Size(ActualWidth, PlotHeight);
        context.PushOpacity(.16);
        context.DrawGeometry(Paint("Ice"), null, EqCurve.Line(bands, size, Range, closed: true));
        context.Pop();
        context.DrawGeometry(null, new Pen(Paint("Ice"), 2.5) { LineJoin = PenLineJoin.Round }, EqCurve.Line(bands, size, Range, closed: false));
        for (int i = 0; i < bands.Length; i++)
        {
            bool selected = i == _equalizer.Selected;
            var point = new Point(X(bands[i].Frequency), Y(bands[i].Gain));
            context.DrawEllipse(Paint(selected ? "Ice" : "Active"), new Pen(Paint("Ice"), 1.5), point, Radius, Radius);
            var number = Text($"{i + 1}", Paint(selected ? "Popup" : "SelectedInk"), FontWeights.SemiBold);
            context.DrawText(number, new Point(point.X - number.Width / 2, point.Y - number.Height / 2));
        }
        context.Pop();
    }

    protected override void OnMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        if (_equalizer is null) return;
        var at = e.GetPosition(this);
        double Distance(BandItem b) => (new Point(X(b.Frequency), Y(b.Gain)) - at).Length;
        // The selected point is first, because another point can cover it.
        var near = _equalizer.Bands.Where(b => Distance(b) <= Radius + 4).OrderBy(b => b.Number - 1 == _equalizer.Selected ? 0 : 1).ThenBy(Distance).FirstOrDefault();
        if (near is null) return;
        _drag = near.Number - 1;
        _equalizer.Selected = _drag;
        CaptureMouse();
        e.Handled = true;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (_equalizer is null || _drag < 0 || _drag >= _equalizer.Bands.Count) return;
        var at = e.GetPosition(this);
        var band = _equalizer.Bands[_drag];
        band.Frequency = 20 * Math.Pow(1000, Math.Clamp(at.X / ActualWidth, 0, 1));
        band.Gain = Math.Round((1 - at.Y / (PlotHeight / 2)) * Range * 2) / 2;
    }

    protected override void OnMouseLeftButtonUp(MouseButtonEventArgs e) => ReleaseMouseCapture();
    protected override void OnLostMouseCapture(MouseEventArgs e)
    {
        if (_drag < 0) return;
        _drag = -1;
        _equalizer?.Flush();
    }
}

/// <summary>A switch that shows the state of Windows. A click only asks for a change.</summary>
public sealed class StateToggle : ToggleButton
{
    public event RoutedEventHandler? Toggled;
    protected override void OnToggle() => Toggled?.Invoke(this, new RoutedEventArgs());
}

/// <summary>A result that screen readers announce once. WPF does not tell them when the text changes.</summary>
public sealed class LiveText : TextBlock
{
    static LiveText() => TextProperty.OverrideMetadata(typeof(LiveText), new FrameworkPropertyMetadata("", (d, e) =>
    {
        if ((string)e.NewValue is { Length: > 0 } text) d.Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () =>
        {
            if (d is LiveText { IsVisible: true } live && live.Text == text) FluentWindowHelper.AnnounceLiveRegion(live);
        });
    }));

    public LiveText() => AutomationProperties.SetLiveSetting(this, AutomationLiveSetting.Polite);
}

/// <summary>A button for one action of a message, for example Undo.</summary>
public sealed class ActionButton : Button
{
    protected override void OnClick()
    {
        base.OnClick();
        (DataContext as MessageAction)?.Run();
    }
}

/// <summary>A number field. Enter saves the number, and the arrow keys change it.</summary>
public sealed class NumberBox : TextBox
{
    public double Step { get; set; } = 1;

    protected override void OnPreviewKeyDown(KeyEventArgs e)
    {
        base.OnPreviewKeyDown(e);
        if (e.Key is not (Key.Up or Key.Down or Key.Enter)) return;
        if (e.Key != Key.Enter && NumberText.Parse(Text) is { } number)
            SetCurrentValue(TextProperty, (number + (e.Key == Key.Up ? Step : -Step)).ToString("0.##", CultureInfo.CurrentCulture));
        GetBindingExpression(TextProperty)?.UpdateSource();
        SelectAll();
        e.Handled = true;
    }

    protected override void OnLostKeyboardFocus(KeyboardFocusChangedEventArgs e)
    {
        base.OnLostKeyboardFocus(e);
        GetBindingExpression(TextProperty)?.UpdateTarget(); // Text that is not a number goes back to the last number.
    }
}

/// <summary>A device picture. A photo without transparency gets a white background and round corners.</summary>
public sealed class Picture : FrameworkElement
{
    public static readonly DependencyProperty SourceProperty =
        DependencyProperty.Register(nameof(Source), typeof(object), typeof(Picture), new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsRender));
    public object? Source { get => GetValue(SourceProperty); set => SetValue(SourceProperty, value); }
    public bool Filled { get; set; } // The background fills the element, not only the area of the photo.
    private static readonly PixelFormat[] Transparent = [PixelFormats.Bgra32, PixelFormats.Pbgra32, PixelFormats.Rgba64, PixelFormats.Prgba64];

    protected override void OnRender(DrawingContext context)
    {
        if (Source is not BitmapSource image || ActualWidth < 1 || ActualHeight < 1) return;
        double scale = Math.Min(ActualWidth / image.PixelWidth, ActualHeight / image.PixelHeight), width = image.PixelWidth * scale, height = image.PixelHeight * scale;
        var area = new Rect((ActualWidth - width) / 2, (ActualHeight - height) / 2, width, height);
        if (!Transparent.Contains(image.Format) && image.Palette?.Colors.Any(c => c.A < 255) != true)
        {
            var frame = Filled ? new Rect(RenderSize) : area;
            double radius = Math.Min(18, frame.Width * .28);
            context.PushClip(new RectangleGeometry(frame, radius, radius));
            context.DrawRectangle(Brushes.White, null, frame);
        }
        context.DrawImage(image, area);
    }
}

/// <summary>A slider that follows the mouse after a click on any part of the track.</summary>
public sealed class LevelSlider : Slider
{
    protected override void OnPreviewMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        Focus();
        CaptureMouse();
        Follow(e);
        e.Handled = true;
    }

    protected override void OnMouseMove(MouseEventArgs e) { if (IsMouseCaptured) Follow(e); }
    protected override void OnMouseLeftButtonUp(MouseButtonEventArgs e) => ReleaseMouseCapture();
    private void Follow(MouseEventArgs e)
    {
        if (GetTemplateChild("PART_Track") is Track track) SetCurrentValue(ValueProperty, Math.Clamp(track.ValueFromPoint(e.GetPosition(track)), Minimum, Maximum));
    }
}

/// <summary>Shows an element only when its value is not empty, or with the parameter "not" only when it is empty.</summary>
public sealed class Present : IValueConverter
{
    public static readonly Present Instance = new();
    public object Convert(object? value, Type type, object parameter, CultureInfo culture) => (value is null or "" or false or 0) == (parameter is null) ? Visibility.Collapsed : Visibility.Visible;
    public object ConvertBack(object value, Type type, object parameter, CultureInfo culture) => Binding.DoNothing;
}

/// <summary>The unit after a live number. Without live data there is no unit.</summary>
public sealed class Unit : IValueConverter
{
    public static readonly Unit Instance = new();
    public object Convert(object value, Type type, object parameter, CultureInfo culture) => value is true ? $" {parameter}" : "";
    public object ConvertBack(object value, Type type, object parameter, CultureInfo culture) => Binding.DoNothing;
}

/// <summary>Reads a decimal number with a point or a comma. A thousands separator would change 1,4 to 14.</summary>
public sealed class NumberText : IValueConverter
{
    public object Convert(object value, Type type, object parameter, CultureInfo culture) => ((double)value).ToString("0.##", CultureInfo.CurrentCulture);
    public object ConvertBack(object value, Type type, object parameter, CultureInfo culture) => Parse((string)value) is { } number ? number : Binding.DoNothing;
    public static double? Parse(string text) =>
        double.TryParse(text.Trim().Replace(',', '.').Replace('\u2212', '-'), NumberStyles.AllowLeadingSign | NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out double number) ? number : null;
}
