using System.Collections.Concurrent;
using System.Runtime.InteropServices;

namespace WindowsHiResBt.Core;

/// <summary>
/// Reads the codec of Bluetooth headsets from the event session that Setup registers. The session lets a signed-in
/// user read these events, so this app needs no administrator rights. Without the session, each codec stays unknown.
/// </summary>
public sealed class CodecReader : IDisposable
{
    public const string SessionName = "WindowsAudioControl-Codec"; // Setup uses the same name.
    private const ulong Invalid = ulong.MaxValue;

    private readonly ConcurrentDictionary<ulong, string> _codecs = []; // By Bluetooth address. Never write an address to a log.
    private readonly EventCallback _callback;
    private readonly Action _changed;
    private readonly ulong _trace;

    // Windows keeps events for a time while no app reads the session, so events from before the start also arrive here.
    public CodecReader(Action changed)
    {
        _changed = changed;
        _callback = OnEvent;
        var file = new LogFile { LoggerName = SessionName, Mode = 0x10000100, Callback = _callback }; // Event records, in real time.
        _trace = OpenTraceW(ref file);
        if (_trace != Invalid) new Thread(Process) { IsBackground = true, Name = "Codec events" }.Start();
    }

    public void Dispose() { if (_trace != Invalid) _ = CloseTrace(_trace); }

    public string? CodecOf(ulong address) => _codecs.GetValueOrDefault(address);

    // Null means a codec that this app does not know. The IDs are from the Bluetooth A2DP specification.
    public static string? Name(ulong standard, ulong vendor, ulong codec) => (standard, vendor, codec) switch
    {
        (0, _, _) => "SBC",
        (2, _, _) => "AAC",
        (255, 0x4F, 1) => "aptX",
        _ => null,
    };

    private void Process()
    {
        ulong trace = _trace;
        _ = ProcessTrace(ref trace, 1, IntPtr.Zero, IntPtr.Zero); // Returns after CloseTrace, or when the session does not exist.
        GC.KeepAlive(this);
    }

    private void OnEvent(IntPtr record)
    {
        // The driver sends the first event when a headset connects, and the second event when the audio stops.
        string? field = EventName(record) switch
        {
            "AvdtpSetConfigInfo" when Read(record, "ResultCode") == 0 => "BTDeviceAddressRemote",
            "A2dpStreaming" when Read(record, "A2dpIsSink") == 0 => "BTDeviceAddress",
            _ => null,
        };
        if (field is null || Read(record, field) is not { } address || Read(record, "A2dpStandardCodecId") is not { } standard ||
            Read(record, "A2dpVendorId") is not { } vendor || Read(record, "A2dpVendorCodecId") is not { } codec) return;
        string? name = Name(standard, vendor, codec);
        if (name == CodecOf(address)) return;
        if (name is null) _codecs.TryRemove(address, out _);
        else _codecs[address] = name;
        _changed();
    }

    private static string? EventName(IntPtr record)
    {
        int size = 0;
        if (TdhGetEventInformation(record, 0, IntPtr.Zero, IntPtr.Zero, ref size) != 122) return null; // ERROR_INSUFFICIENT_BUFFER
        IntPtr info = Marshal.AllocHGlobal(size);
        try
        {
            if (TdhGetEventInformation(record, 0, IntPtr.Zero, info, ref size) != 0) return null;
            int offset = Marshal.ReadInt32(info, 68); // TRACE_EVENT_INFO.TaskNameOffset
            return offset > 0 && offset < size ? Marshal.PtrToStringUni(info + offset) : null;
        }
        finally { Marshal.FreeHGlobal(info); }
    }

    private static ulong? Read(IntPtr record, string field)
    {
        IntPtr name = Marshal.StringToHGlobalUni(field);
        try
        {
            var property = new PropertyName { Name = name, ArrayIndex = -1 };
            ulong value = 0;
            return TdhGetProperty(record, 0, IntPtr.Zero, 1, ref property, sizeof(ulong), ref value) == 0 ? value : null;
        }
        finally { Marshal.FreeHGlobal(name); }
    }

    private delegate void EventCallback(IntPtr record);

    // EVENT_TRACE_LOGFILEW on x64.
    [StructLayout(LayoutKind.Explicit, Size = 448, CharSet = CharSet.Unicode)]
    private struct LogFile
    {
        [FieldOffset(8), MarshalAs(UnmanagedType.LPWStr)] public string LoggerName;
        [FieldOffset(28)] public int Mode;
        [FieldOffset(424)] public EventCallback Callback;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct PropertyName { public IntPtr Name; public int ArrayIndex, Reserved; }

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)] private static extern ulong OpenTraceW(ref LogFile file);
    [DllImport("advapi32.dll")] private static extern int ProcessTrace(ref ulong traces, int count, IntPtr start, IntPtr end);
    [DllImport("advapi32.dll")] private static extern int CloseTrace(ulong trace);
    [DllImport("tdh.dll")]
    private static extern int TdhGetEventInformation(IntPtr record, int contextCount, IntPtr context, IntPtr info, ref int size);
    [DllImport("tdh.dll")]
    private static extern int TdhGetProperty(IntPtr record, int contextCount, IntPtr context, int count, ref PropertyName property, int size, ref ulong value);
}
