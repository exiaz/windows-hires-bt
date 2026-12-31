using System.Windows;
using WindowsHiResBt.App.Win32;

namespace WindowsHiResBt.App;

public partial class DiagnosticsPreviewWindow : Window
{
    public DiagnosticsPreviewWindow(string redactedText)
    {
        InitializeComponent();
        PreviewBox.Text = redactedText;
        SourceInitialized += (_, _) => FluentWindowHelper.ApplyWindows11Chrome(this, transientAcrylic: false);
    }

    private void OnCopyClick(object sender, RoutedEventArgs e)
    {
        try
        {
            Clipboard.SetText(PreviewBox.Text);
            CopiedNotice.Text = "Copied to clipboard";
        }
        catch
        {
            CopiedNotice.Text = "Clipboard busy — try again";
        }
        CopiedNotice.Visibility = Visibility.Visible;
        FluentWindowHelper.AnnounceLiveRegion(CopiedNotice);
    }

    private void OnCloseClick(object sender, RoutedEventArgs e)
    {
        Close();
    }
}
