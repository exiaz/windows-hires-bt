using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace WindowsHiResBt.Core;

// Premultiplied BGRA, top row first.
public sealed record AppIcon(int Width, int Height, byte[] Pixels);

/// <summary>Finds the name and the original icon of a running app.</summary>
public static class AppIdentity
{
    public static AudioApp? Read(uint pid)
    {
        IntPtr process = OpenProcess(0x1000, false, pid); // PROCESS_QUERY_LIMITED_INFORMATION
        if (process == IntPtr.Zero) return ByName(pid);
        try
        {
            var text = new StringBuilder(1024);
            int length = text.Capacity;
            string path = QueryFullProcessImageNameW(process, 0, text, ref length) ? text.ToString() : "";
            text.Clear();
            length = text.Capacity;
            string package = GetApplicationUserModelId(process, ref length, text) == 0 ? text.ToString() : "";
            if (path.Length == 0 && package.Length == 0) return ByName(pid);
            return new AudioApp(pid, package.Length > 0 && ShellName(package) is { Length: > 0 } title ? title : FileTitle(path), path, package, false);
        }
        finally { CloseHandle(process); }
    }

    // Null means that the app has no readable icon. Show a general symbol then.
    public static AppIcon? Icon(AudioApp app, int size) =>
        (app.PackageId.Length > 0 ? Icon(AppsFolder + app.PackageId, size) : null) ??
        (app.Path.Length > 0 ? Icon(app.Path, size) : null);

    // The apps in the Start menu, with the ID that Icon() accepts as PackageId.
    public static IReadOnlyList<(string Name, string Id)> Installed()
    {
        var found = new List<(string, string)>();
        Guid id = typeof(IShellItem).GUID, items = new("94F60519-2850-4924-AA5A-D15E84868039"), list = typeof(IEnumShellItems).GUID;
        if (SHCreateItemFromParsingName("shell:AppsFolder", IntPtr.Zero, ref id, out object? folder) != 0 ||
            ((IShellItem)folder!).BindToHandler(IntPtr.Zero, ref items, ref list, out object? apps) != 0) return found;
        while (((IEnumShellItems)apps!).Next(1, out IShellItem? app, IntPtr.Zero) == 0 && app is not null)
            if (app.GetDisplayName(0, out string name) == 0 && app.GetDisplayName(0x80018001, out string path) == 0) found.Add((name, path));
        return found;
    }

    private const string AppsFolder = @"shell:AppsFolder\";

    private static AudioApp? ByName(uint pid)
    {
        try
        {
            using var process = Process.GetProcessById((int)pid);
            return new AudioApp(pid, process.ProcessName, "", "", false);
        }
        catch (Exception) { return null; } // The app closed after Windows listed it.
    }

    private static string FileTitle(string path)
    {
        try
        {
            if (FileVersionInfo.GetVersionInfo(path).FileDescription?.Trim() is { Length: > 0 } title) return title;
        }
        catch (Exception) { }
        return Path.GetFileNameWithoutExtension(path);
    }

    private static string? ShellName(string package)
    {
        Guid id = typeof(IShellItem).GUID;
        return SHCreateItemFromParsingName(AppsFolder + package, IntPtr.Zero, ref id, out object? item) == 0 &&
            ((IShellItem)item!).GetDisplayName(0, out string name) == 0 ? name : null;
    }

    private static AppIcon? Icon(string shellPath, int size)
    {
        Guid id = typeof(IShellItemImageFactory).GUID;
        if (SHCreateItemFromParsingName(shellPath, IntPtr.Zero, ref id, out object? item) != 0) return null;
        // SIIGBF_ICONONLY: never a thumbnail of the file content.
        if (((IShellItemImageFactory)item!).GetImage(new Size { Width = size, Height = size }, 0x4, out IntPtr bitmap) != 0) return null;
        IntPtr screen = GetDC(IntPtr.Zero);
        try
        {
            if (GetObjectW(bitmap, Marshal.SizeOf<Bitmap>(), out Bitmap info) == 0 ||
                info.Width is < 1 or > 1024 || info.Height is < 1 or > 1024) return null;
            var header = new BitmapHeader { Size = 40, Width = info.Width, Height = -info.Height, Planes = 1, BitCount = 32 };
            var pixels = new byte[info.Width * info.Height * 4];
            if (GetDIBits(screen, bitmap, 0, info.Height, pixels, ref header, 0) != info.Height) return null;
            return pixels.Any(b => b != 0) ? new AppIcon(info.Width, info.Height, pixels) : null;
        }
        finally
        {
            ReleaseDC(IntPtr.Zero, screen);
            DeleteObject(bitmap);
        }
    }

    [StructLayout(LayoutKind.Sequential)] private struct Size { public int Width, Height; }
    [StructLayout(LayoutKind.Sequential)] private struct Bitmap
    {
        public int Type, Width, Height, WidthBytes;
        public short Planes, BitsPixel;
        public IntPtr Bits;
    }
    [StructLayout(LayoutKind.Sequential)] private struct BitmapHeader
    {
        public int Size, Width, Height;
        public short Planes, BitCount;
        public int Compression, SizeImage, XPelsPerMeter, YPelsPerMeter, ClrUsed, ClrImportant;
        public int Color; // GetDIBits can write a color table after the header.
    }

    [ComImport, Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IShellItem
    {
        [PreserveSig] int BindToHandler(IntPtr context, ref Guid handler, ref Guid id, [MarshalAs(UnmanagedType.IUnknown)] out object? result);
        void GetParent();
        [PreserveSig] int GetDisplayName(uint form, [MarshalAs(UnmanagedType.LPWStr)] out string name);
    }

    [ComImport, Guid("70629033-E363-4A28-A567-0DB78006E6D7"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IEnumShellItems
    {
        [PreserveSig] int Next(uint count, out IShellItem? item, IntPtr fetched);
    }

    [ComImport, Guid("BCC18B79-BA16-442F-80C4-8A59C30C463B"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IShellItemImageFactory
    {
        [PreserveSig] int GetImage(Size size, int flags, out IntPtr bitmap);
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern int SHCreateItemFromParsingName(string path, IntPtr context, ref Guid id, [MarshalAs(UnmanagedType.IUnknown)] out object? item);
    [DllImport("kernel32.dll")] private static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern bool QueryFullProcessImageNameW(IntPtr process, int flags, StringBuilder path, ref int length);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetApplicationUserModelId(IntPtr process, ref int length, StringBuilder id);
    [DllImport("user32.dll")] private static extern IntPtr GetDC(IntPtr window);
    [DllImport("user32.dll")] private static extern int ReleaseDC(IntPtr window, IntPtr dc);
    [DllImport("gdi32.dll")] private static extern bool DeleteObject(IntPtr handle);
    [DllImport("gdi32.dll")] private static extern int GetObjectW(IntPtr handle, int size, out Bitmap info);
    [DllImport("gdi32.dll")]
    private static extern int GetDIBits(IntPtr dc, IntPtr bitmap, int start, int lines, byte[] pixels, ref BitmapHeader header, int usage);
}
