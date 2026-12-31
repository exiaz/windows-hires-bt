using System.Runtime.InteropServices;

namespace WindowsHiResBt.Core;

// Product is the part of the name that the device or its driver supplies. The owner can only change the other part.
public sealed record AudioDevice(string Id, string Name, string Product, string Bus, bool IsInput, bool Active)
{
    public bool IsBluetooth => Bus.StartsWith("BTH", StringComparison.OrdinalIgnoreCase);
    // Some USB audio drivers use their own bus name, for example TUSBAUDIO_ENUM.
    public string? PictureModel => Bus.Contains("USB", StringComparison.OrdinalIgnoreCase)
        ? PictureSearch.Product(Product)
        : PictureSearch.Model(Name);
}

// Path is empty when Windows does not let this process read it. PackageId is set for Microsoft Store apps.
public sealed record AudioApp(uint ProcessId, string Name, string Path, string PackageId, bool IsSystemSounds);

/// <summary>Reads the Windows audio devices and the apps that use them. It does not change a setting.</summary>
public static class AudioDevices
{
    private const int StateActive = 1, StateAll = 0xF;

    public static IReadOnlyList<AudioDevice> List(bool includeInactive = false)
    {
        var found = new List<AudioDevice>();
        var devices = (IMMDeviceEnumerator)new MMDeviceEnumerator();
        for (int flow = 0; flow < 2; flow++)
        {
            foreach (var device in Endpoints(devices, flow, includeInactive ? StateAll : StateActive))
            {
                if (device.GetId(out string id) != 0 || device.GetState(out int state) != 0 ||
                    device.OpenPropertyStore(0, out var store) != 0) continue;
                found.Add(new AudioDevice(id, Read(store, DeviceGroup, 14), Read(store, InterfaceGroup, 2),
                    Read(store, DeviceGroup, 24), flow == 1, state == StateActive));
            }
        }
        return found;
    }

    public static IReadOnlyList<AudioApp> ListApps()
    {
        var found = new Dictionary<uint, AudioApp>();
        Guid managerId = typeof(IAudioSessionManager2).GUID;
        foreach (var device in Endpoints((IMMDeviceEnumerator)new MMDeviceEnumerator(), 0, StateActive))
        {
            if (device.Activate(ref managerId, 23, IntPtr.Zero, out object manager) != 0 ||
                ((IAudioSessionManager2)manager).GetSessionEnumerator(out var sessions) != 0 ||
                sessions.GetCount(out int count) != 0) continue;
            for (int i = 0; i < count; i++)
            {
                if (sessions.GetSession(i, out object session) != 0 || session is not IAudioSessionControl2 control) continue;
                bool system = control.IsSystemSoundsSession() == 0;
                if (control.GetProcessId(out uint pid) < 0 || (pid == 0 && !system) || found.ContainsKey(system ? 0 : pid)) continue;
                if (system) found[0] = new AudioApp(0, "System sounds", "", "", true);
                else if (AppIdentity.Read(pid) is { } app) found[pid] = app;
            }
        }
        return [.. found.Values];
    }

    private static IEnumerable<IMMDevice> Endpoints(IMMDeviceEnumerator devices, int flow, int states)
    {
        if (devices.EnumAudioEndpoints(flow, states, out var list) != 0 || list.GetCount(out int count) != 0) yield break;
        for (int i = 0; i < count; i++)
            if (list.Item(i, out var device) == 0) yield return device;
    }

    private static readonly Guid DeviceGroup = new("a45c254e-df1c-4efd-8020-67d146a850e0");
    private static readonly Guid InterfaceGroup = new("026e516e-b814-414b-83cd-856d6fef4822");

    private static string Read(IPropertyStore store, Guid group, int id)
    {
        var key = new PropertyKey { Group = group, Id = id };
        if (store.GetValue(ref key, out var value) != 0) return "";
        string? text = value.Type == 31 ? Marshal.PtrToStringUni(value.Pointer) : null;
        PropVariantClear(ref value);
        return text ?? "";
    }

    [DllImport("ole32.dll")] private static extern int PropVariantClear(ref PropVariant value);

    [StructLayout(LayoutKind.Sequential)] private struct PropertyKey { public Guid Group; public int Id; }
    [StructLayout(LayoutKind.Explicit, Size = 24)] private struct PropVariant
    {
        [FieldOffset(0)] public short Type;
        [FieldOffset(8)] public IntPtr Pointer;
    }

    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] private class MMDeviceEnumerator;

    [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IMMDeviceEnumerator
    {
        [PreserveSig] int EnumAudioEndpoints(int flow, int states, out IMMDeviceCollection devices);
    }

    [ComImport, Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IMMDeviceCollection
    {
        [PreserveSig] int GetCount(out int count);
        [PreserveSig] int Item(int index, out IMMDevice device);
    }

    [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IMMDevice
    {
        [PreserveSig] int Activate(ref Guid id, int context, IntPtr options, [MarshalAs(UnmanagedType.IUnknown)] out object result);
        [PreserveSig] int OpenPropertyStore(int access, out IPropertyStore store);
        [PreserveSig] int GetId([MarshalAs(UnmanagedType.LPWStr)] out string id);
        [PreserveSig] int GetState(out int state);
    }

    [ComImport, Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IPropertyStore
    {
        void GetCount();
        void GetAt();
        [PreserveSig] int GetValue(ref PropertyKey key, out PropVariant value);
    }

    [ComImport, Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IAudioSessionManager2
    {
        void GetAudioSessionControl();
        void GetSimpleAudioVolume();
        [PreserveSig] int GetSessionEnumerator(out IAudioSessionEnumerator sessions);
    }

    [ComImport, Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IAudioSessionEnumerator
    {
        [PreserveSig] int GetCount(out int count);
        [PreserveSig] int GetSession(int index, [MarshalAs(UnmanagedType.IUnknown)] out object session);
    }

    [ComImport, Guid("BFB7FF88-7239-4FC9-8FA2-07C950BE9C6D"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IAudioSessionControl2
    {
        void GetState();
        void GetDisplayName();
        void SetDisplayName();
        void GetIconPath();
        void SetIconPath();
        void GetGroupingParam();
        void SetGroupingParam();
        void RegisterAudioSessionNotification();
        void UnregisterAudioSessionNotification();
        void GetSessionIdentifier();
        void GetSessionInstanceIdentifier();
        [PreserveSig] int GetProcessId(out uint pid);
        [PreserveSig] int IsSystemSoundsSession();
    }
}
