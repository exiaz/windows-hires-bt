using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using static WindowsHiResBt.Core.CoreAudio;

namespace WindowsHiResBt.Core;

// Address is the Bluetooth address of a stereo output, or 0. Use it only to find the codec, and never write it to a log.
// Product is the part of the name that the device or its driver supplies. The owner can only change the other part.
public sealed partial record AudioDevice(string Id, string Name, string Product, string Bus, bool IsInput, bool Active,
    string Container = "", int Form = 10, bool Unplugged = false, ulong Address = 0)
{
    public bool IsBluetooth => Bus.StartsWith("BTH", StringComparison.OrdinalIgnoreCase);
    // Some USB audio drivers use their own bus name, for example TUSBAUDIO_ENUM.
    private bool IsUsb => Bus.Contains("USB", StringComparison.OrdinalIgnoreCase);
    public string? PictureModel => IsUsb ? PictureSearch.Product(Product) : PictureSearch.Model(Name);

    // Form is the Windows EndpointFormFactor: 3 headphones, 4 microphone, 5 headset, 9 display.
    public string Kind => IsBluetooth ? "Bluetooth" : IsUsb ? "USB" : Form == 9 ? "Display"
        : Bus.Equals("ROOT", StringComparison.OrdinalIgnoreCase) ? "Virtual" : "Built-in";

    // Bluetooth and USB devices are known by their product. Other devices are known by the name of the connector.
    public string Title
    {
        get
        {
            string text = NumberPrefix().Replace(IsBluetooth || IsUsb ? Product : Name.Split(" (")[0], "");
            if (IsBluetooth && text.EndsWith(" Hands-Free", StringComparison.OrdinalIgnoreCase)) text = text[..^11];
            return text.Trim().Length > 0 ? text.Trim() : Name;
        }
    }

    [GeneratedRegex(@"^\d+\s*- ")] private static partial Regex NumberPrefix();
}

// Path is empty when Windows does not let this process read it. PackageId is set for Microsoft Store apps.
public sealed record AudioApp(uint ProcessId, string Name, string Path, string PackageId, bool IsSystemSounds)
{
    // One app can use more than one process, for example a browser.
    public string Key => IsSystemSounds ? "system" : PackageId.Length > 0 ? PackageId : Path.Length > 0 ? Path : Name;
}

/// <summary>Reads the Windows audio devices. It does not change a setting.</summary>
public static partial class AudioDevices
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
                    Read(store, DeviceGroup, 24), flow == 1, state == StateActive,
                    Read(store, ContainerGroup, 2), int.TryParse(Read(store, EndpointGroup, 0), out int form) ? form : 10, state == 8,
                    BluetoothAddress(Read(store, DriverGroup, 2))));
            }
        }
        return found;
    }

    internal static IEnumerable<IMMDevice> Endpoints(IMMDeviceEnumerator devices, int flow, int states)
    {
        if (devices.EnumAudioEndpoints(flow, states, out var list) != 0 || list.GetCount(out int count) != 0) yield break;
        for (int i = 0; i < count; i++)
            if (list.Item(i, out var device) == 0) yield return device;
    }

    internal static readonly Guid DeviceGroup = new("a45c254e-df1c-4efd-8020-67d146a850e0");
    private static readonly Guid InterfaceGroup = new("026e516e-b814-414b-83cd-856d6fef4822");
    private static readonly Guid ContainerGroup = new("8c7ed206-3f8a-4827-b3ab-ae9e1faefc6c");
    private static readonly Guid DriverGroup = new("b3f8fa53-0004-438e-9003-51a46e139bfc");
    private static readonly Guid EndpointGroup = new("1da5d803-d492-4edd-8c23-e0c0ffee7f0e");

    // The path of a stereo output ends with the address, for example {1}.BTHENUM\{0000110B-...}_LOCALMFG&0000\9&1&0&001122334455_C00000000.
    public static ulong BluetoothAddress(string path) =>
        AddressInPath().Match(path) is { Success: true } match ? Convert.ToUInt64(match.Groups[1].Value, 16) : 0;

    [GeneratedRegex(@"\.BTHENUM\\.*&([0-9A-F]{12})_C[0-9A-F]{8}$", RegexOptions.IgnoreCase)] private static partial Regex AddressInPath();

    private static string Read(IPropertyStore store, Guid group, int id)
    {
        var key = new PropertyKey { Group = group, Id = id };
        if (store.GetValue(ref key, out var value) != 0) return "";
        string? text = value.Type switch
        {
            31 => Marshal.PtrToStringUni(value.Pointer),
            19 => ((uint)value.Pointer).ToString(),                     // VT_UI4
            72 => Marshal.PtrToStructure<Guid>(value.Pointer).ToString(), // VT_CLSID
            _ => null,
        };
        PropVariantClear(ref value);
        return text ?? "";
    }
}
