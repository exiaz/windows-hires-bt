using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Security.Principal;
using Microsoft.Win32;

namespace WindowsHiResBt.Setup;

/// <summary>
/// Registers a Windows event session that records which codec a Bluetooth headset uses. Windows starts it at each boot.
/// Signed-in users can read it but cannot change it, so the app shows the codec without administrator rights.
/// </summary>
internal static class CodecSession
{
    private const string Name = "WindowsAudioControl-Codec"; // CodecReader opens the same name.
    private const string Key = @"SYSTEM\CurrentControlSet\Control\WMI\Autologger\" + Name;
    private static Guid _session = new("24bb56eb-0f2e-4ac7-9d2e-b3c8533c8d90");
    private static Guid _provider = new("8776ad1e-5022-4451-a566-f47e708b9075"); // Microsoft.Windows.Bluetooth.BthA2dp
    private const long Keywords = 0x0000400000000000; // The codec events. The events of each audio packet are not in this group.
    private const int Level = 5, BufferKb = 8, Buffers = 4, FlushSeconds = 1;
    private const int Mode = 0x10000100; // Real time, with one set of buffers for all processors.

    public static void Register()
    {
        // This list replaces the default access list. The rights are for SYSTEM and administrators, and read-only for signed-in users.
        Allow(0, WellKnownSidType.LocalSystemSid, 0x1FFFFF);
        Allow(2, WellKnownSidType.BuiltinAdministratorsSid, 0x1FFFFF);
        Allow(2, WellKnownSidType.InteractiveSid, 0x0401); // TRACELOG_ACCESS_REALTIME | WMIGUID_QUERY

        using (var key = Registry.LocalMachine.CreateSubKey(Key))
        {
            key.SetValue("Guid", _session.ToString("B"));
            foreach (var (name, value) in new[] { ("Start", 1), ("LogFileMode", Mode), ("BufferSize", BufferKb), ("MinimumBuffers", Buffers),
                ("MaximumBuffers", Buffers), ("FlushTimer", FlushSeconds), ("ClockType", 1) }) key.SetValue(name, value);
            using var provider = key.CreateSubKey(_provider.ToString("B"));
            provider.SetValue("Enabled", 1);
            provider.SetValue("EnableLevel", Level);
            provider.SetValue("MatchAnyKeyword", Keywords, RegistryValueKind.QWord);
        }

        // Start it now too, so that the codec works before the next restart.
        Stop();
        var properties = Properties.Create();
        Check(StartTraceW(out ulong handle, Name, ref properties));
        Check(EnableTraceEx2(handle, ref _provider, 1, Level, Keywords, 0, 0, IntPtr.Zero));
    }

    public static void Remove()
    {
        Registry.LocalMachine.DeleteSubKeyTree(Key, throwOnMissingSubKey: false);
        Stop();
        if (EventAccessRemove(ref _session) is not (0 or 2) and int error) throw new Win32Exception(error); // 2: nothing to remove
    }

    private static void Stop()
    {
        var properties = Properties.Create();
        if (ControlTraceW(0, Name, ref properties, 1) is not (0 or 4201) and int error) throw new Win32Exception(error); // 4201: not running
    }

    private static void Allow(int operation, WellKnownSidType who, int rights)
    {
        var sid = new SecurityIdentifier(who, null);
        byte[] bytes = new byte[sid.BinaryLength];
        sid.GetBinaryForm(bytes, 0);
        Check(EventAccessControl(ref _session, operation, bytes, rights, true));
    }

    private static void Check(int error) { if (error != 0) throw new Win32Exception(error); }

    // EVENT_TRACE_PROPERTIES on x64, and after it the space where Windows writes the session name.
    [StructLayout(LayoutKind.Explicit, Size = 120 + 512)]
    private struct Properties
    {
        [FieldOffset(0)] public int Size;
        [FieldOffset(24)] public Guid Session;
        [FieldOffset(40)] public int Clock;
        [FieldOffset(44)] public int Flags;
        [FieldOffset(48)] public int BufferKb;
        [FieldOffset(52)] public int MinimumBuffers;
        [FieldOffset(56)] public int MaximumBuffers;
        [FieldOffset(64)] public int Mode;
        [FieldOffset(68)] public int FlushSeconds;
        [FieldOffset(116)] public int NameOffset;

        public static Properties Create() => new()
        {
            Size = 120 + 512, Session = _session, Clock = 1, Flags = 0x20000, // WNODE_FLAG_TRACED_GUID
            BufferKb = CodecSession.BufferKb, MinimumBuffers = Buffers, MaximumBuffers = Buffers,
            Mode = CodecSession.Mode, FlushSeconds = CodecSession.FlushSeconds, NameOffset = 120,
        };
    }

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)] private static extern int StartTraceW(out ulong handle, string name, ref Properties properties);
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)] private static extern int ControlTraceW(ulong handle, string name, ref Properties properties, int control);
    [DllImport("advapi32.dll")]
    private static extern int EnableTraceEx2(ulong handle, ref Guid provider, int control, byte level, long any, long all, int timeout, IntPtr parameters);
    [DllImport("advapi32.dll")]
    private static extern int EventAccessControl(ref Guid guid, int operation, byte[] sid, int rights, [MarshalAs(UnmanagedType.U1)] bool allow);
    [DllImport("advapi32.dll")] private static extern int EventAccessRemove(ref Guid guid);
}
