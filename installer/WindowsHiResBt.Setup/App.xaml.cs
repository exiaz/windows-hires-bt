using System.Windows;

namespace WindowsHiResBt.Setup;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        var options = SetupOptions.ParseArgs(e.Args);

        if (options.Quiet && options.Action != SetupAction.Interactive)
        {
            var logs = new List<string>();
            InstallResult result = options.Action == SetupAction.Uninstall
                ? InstallEngine.ExecuteUninstall(options, (_, _) => { }, msg => logs.Add(msg))
                : InstallEngine.ExecuteInstall(options, (_, _) => { }, msg => logs.Add(msg));

            try
            {
                string logDir = options.Sandbox && options.Action == SetupAction.Install && result.Success
                    ? options.InstallDir
                    : System.IO.Path.GetTempPath();
                System.IO.Directory.CreateDirectory(logDir);
                string logFile = System.IO.Path.Combine(logDir, "whbt-setup-last.log");
                System.IO.File.WriteAllLines(logFile, logs);
            }
            catch
            {
                // Ignore best-effort log file errors in quiet mode.
            }

            Shutdown(result.Success ? 0 : 1);
            return;
        }

        ShutdownMode = ShutdownMode.OnMainWindowClose;
        var win = new MainWindow(options);
        MainWindow = win;
        win.Show();
    }
}
