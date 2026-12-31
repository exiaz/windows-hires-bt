using System.Buffers.Binary;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Text;

namespace WindowsHiResBt.Core;

// Exact wire-compatible client for src/service_ipc.h (WindowsHiResBtIpcV1).
public sealed class NamedPipeServiceBackend : IServiceBackend
{
    public const string DefaultPipeShortName = "WindowsHiResBtIpcV1";
    private const uint IpcMagic = 0x49424857u; // "WHBI"
    private const ushort IpcVersion = 1;
    private const int HeaderSize = 16;
    private const int MaxPayload = 16384;
    private const int DeviceEntrySize = 152;
    private const int MaxDevices = 16;
    private const int StatusRespSize = 468;
    private const int NotificationRespSize = 204;

    private readonly string _pipeShortName;
    private readonly int _timeoutMs;

    public NamedPipeServiceBackend(string pipeName = DefaultPipeShortName, int timeoutMs = 1500)
    {
        _pipeShortName = NormalizePipeName(pipeName);
        _timeoutMs = Math.Clamp(timeoutMs, 100, 10000);
    }

    public static string NormalizePipeName(string pipeName)
    {
        if (string.IsNullOrWhiteSpace(pipeName))
        {
            return DefaultPipeShortName;
        }
        const string prefix = @"\\.\pipe\";
        return pipeName.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)
            ? pipeName[prefix.Length..]
            : pipeName;
    }

    public bool TryGetStatus(out ServiceStatusSnapshot? status, out IpcStatus ipcStatus)
    {
        status = null;
        if (!Call(IpcCommand.GetStatus, ReadOnlySpan<byte>.Empty, out var body, out ipcStatus) ||
            ipcStatus != IpcStatus.Ok ||
            body.Length != StatusRespSize)
        {
            return false;
        }

        ReadOnlySpan<byte> s = body;
        int o = 0;
        ulong sessionId = ReadU64(s, ref o);
        ulong snapshotSeq = ReadU64(s, ref o);
        ulong uptimeMs = ReadU64(s, ref o);
        var flags = (StatusFlags)ReadU32(s, ref o);
        var state = (ConnectionState)s[o++];
        var profile = (ListeningProfile)s[o++];
        var reqCodec = (A2dpCodec)s[o++];
        var actCodec = (A2dpCodec)s[o++];
        var binding = (DriverBindingKind)s[o++];
        var srcFmt = (PcmSampleFormat)s[o++];
        byte sbcBitpool = s[o++];
        byte sbcCm = s[o++];
        int ldacEqmid = ReadI32(s, ref o);
        uint sampleRate = ReadU32(s, ref o);
        uint sourceSampleRate = ReadU32(s, ref o);
        uint targetBitrate = ReadU32(s, ref o);

        bool peerDiscovered = s[o++] != 0;
        bool peerLdac = s[o++] != 0;
        byte peerLdacFreq = s[o++];
        byte peerLdacCm = s[o++];
        bool peerSbc = s[o++] != 0;
        byte peerSbcFreq = s[o++];
        byte peerSbcCm = s[o++];
        byte peerSbcMinBp = s[o++];
        byte peerSbcMaxBp = s[o++];
        bool peerAac = s[o++] != 0;
        bool peerDelayRep = s[o++] != 0;
        o++; // reserved
        ushort peerDelay100Us = ReadU16(s, ref o);
        o += 2; // reserved2

        ulong txSubmitted = ReadU64(s, ref o);
        ulong txCompleted = ReadU64(s, ref o);
        ulong txFailed = ReadU64(s, ref o);
        ulong txCancelled = ReadU64(s, ref o);
        ulong txDropped = ReadU64(s, ref o);
        ulong bitrateChanges = ReadU64(s, ref o);
        ulong pcmUnderruns = ReadU64(s, ref o);
        ulong pcmOverruns = ReadU64(s, ref o);
        ulong stallClamps = ReadU64(s, ref o);

        string devKey = ReadFixedUtf8(s, ref o, 40);
        string devName = ReadFixedUtf8(s, ref o, 96);
        string fallback = ReadFixedUtf8(s, ref o, 96);
        string monitored = ReadFixedUtf8(s, ref o, 96);

        status = new ServiceStatusSnapshot(
            sessionId, snapshotSeq, uptimeMs, flags, state, profile, reqCodec, actCodec, binding, srcFmt,
            sbcBitpool, sbcCm, ldacEqmid, sampleRate, sourceSampleRate, targetBitrate,
            peerDiscovered, peerLdac, peerLdacFreq, peerLdacCm,
            peerSbc, peerSbcFreq, peerSbcCm, peerSbcMinBp, peerSbcMaxBp,
            peerAac, peerDelayRep, peerDelay100Us,
            txSubmitted, txCompleted, txFailed, txCancelled, txDropped,
            bitrateChanges, pcmUnderruns, pcmOverruns, stallClamps,
            devKey, devName, fallback, monitored);
        return true;
    }

    public bool TryListDevices(out IReadOnlyList<DeviceEntry> devices, out int activeIndex, out IpcStatus ipcStatus)
    {
        devices = Array.Empty<DeviceEntry>();
        activeIndex = -1;
        const int expectedLen = 8 + MaxDevices * DeviceEntrySize;
        if (!Call(IpcCommand.ListDevices, ReadOnlySpan<byte>.Empty, out var body, out ipcStatus) ||
            ipcStatus != IpcStatus.Ok ||
            body.Length != expectedLen)
        {
            return false;
        }

        ReadOnlySpan<byte> s = body;
        int o = 0;
        uint count = Math.Min(ReadU32(s, ref o), (uint)MaxDevices);
        uint activeRaw = ReadU32(s, ref o);
        activeIndex = activeRaw == 0xFFFFFFFFu ? -1 : (int)activeRaw;

        var list = new List<DeviceEntry>((int)count);
        for (int i = 0; i < count; i++)
        {
            int entryOffset = 8 + i * DeviceEntrySize;
            int e = entryOffset;
            string key = ReadFixedUtf8(s, ref e, 40);
            string name = ReadFixedUtf8(s, ref e, 96);
            var binding = (DriverBindingKind)s[e++];
            bool present = s[e++] != 0;
            bool isActive = s[e++] != 0;
            bool hasSaved = s[e++] != 0;
            var profile = (ListeningProfile)s[e++];
            bool allowLdac = s[e++] != 0;
            bool enableAbr = s[e++] != 0;
            bool hasLastGood = s[e++] != 0;
            uint ldacRate = ReadU32(s, ref e);
            var ldacQuality = (LdacQualityMode)s[e++];
            byte sbcCm = s[e++];
            byte sbcMaxBp = s[e++];
            list.Add(new DeviceEntry(
                key, name, binding, present, isActive, hasSaved, profile,
                allowLdac, enableAbr, hasLastGood, ldacRate, ldacQuality, sbcCm, sbcMaxBp));
        }

        devices = list;
        return true;
    }

    public bool SelectDevice(string deviceKey, out IpcStatus ipcStatus)
    {
        Span<byte> req = stackalloc byte[40];
        WriteFixedUtf8(req, 0, 40, deviceKey);
        return Call(IpcCommand.SelectDevice, req, out _, out ipcStatus) && ipcStatus == IpcStatus.Ok;
    }

    public bool SetProfile(string deviceKey, ListeningProfile profile, out IpcStatus ipcStatus)
    {
        Span<byte> req = stackalloc byte[44];
        WriteFixedUtf8(req, 0, 40, deviceKey);
        req[40] = (byte)profile;
        return Call(IpcCommand.SetProfile, req, out _, out ipcStatus) && ipcStatus == IpcStatus.Ok;
    }

    public bool SetPreferences(PreferencesUpdateRequest request, out IpcStatus ipcStatus)
    {
        Span<byte> req = stackalloc byte[60];
        WriteFixedUtf8(req, 0, 40, request.DeviceKey);
        req[40] = (byte)(request.AllowLdac ? 1 : 0);
        req[41] = (byte)request.LdacQuality;
        req[42] = (byte)request.LdacAbrMaxQuality;
        req[43] = (byte)(request.EnableAbr ? 1 : 0);
        req[44] = (byte)request.LdacSampleFormat;
        req[45] = request.SbcCmMask;
        req[46] = request.SbcMaxBitpool;
        req[47] = (byte)(request.RenegotiateNow ? 1 : 0);
        BinaryPrimitives.WriteUInt32LittleEndian(req[48..52], request.LdacPrefRate);
        BinaryPrimitives.WriteUInt32LittleEndian(req[52..56], request.SbcPrefRate);
        BinaryPrimitives.WriteUInt32LittleEndian(req[56..60], request.IdleSuspendMs);
        return Call(IpcCommand.SetPreferences, req, out _, out ipcStatus) && ipcStatus == IpcStatus.Ok;
    }

    public bool SetLdacQuality(string deviceKey, LdacQualityMode quality, out IpcStatus ipcStatus)
    {
        Span<byte> req = stackalloc byte[44];
        WriteFixedUtf8(req, 0, 40, deviceKey);
        req[40] = (byte)quality;
        return Call(IpcCommand.SetLdacQuality, req, out _, out ipcStatus) && ipcStatus == IpcStatus.Ok;
    }

    public bool Reconnect(string deviceKey, out IpcStatus ipcStatus)
    {
        Span<byte> req = stackalloc byte[40];
        WriteFixedUtf8(req, 0, 40, deviceKey);
        return Call(IpcCommand.Reconnect, req, out _, out ipcStatus) && ipcStatus == IpcStatus.Ok;
    }

    public bool RollbackLastGood(string deviceKey, out IpcStatus ipcStatus)
    {
        Span<byte> req = stackalloc byte[40];
        WriteFixedUtf8(req, 0, 40, deviceKey);
        return Call(IpcCommand.RollbackLastGood, req, out _, out ipcStatus) && ipcStatus == IpcStatus.Ok;
    }

    public bool TryPollNotification(out CodecSwitchNotification? notification, out IpcStatus ipcStatus)
    {
        notification = null;
        if (!Call(IpcCommand.PollNotification, ReadOnlySpan<byte>.Empty, out var body, out ipcStatus) ||
            ipcStatus != IpcStatus.Ok ||
            body.Length != NotificationRespSize)
        {
            return false;
        }

        ReadOnlySpan<byte> s = body;
        int o = 0;
        bool has = s[o++] != 0;
        var prev = (A2dpCodec)s[o++];
        var next = (A2dpCodec)s[o++];
        o++; // reserved
        ulong sessionId = ReadU64(s, ref o);
        string devName = ReadFixedUtf8(s, ref o, 96);
        string reason = ReadFixedUtf8(s, ref o, 96);

        if (has)
        {
            notification = new CodecSwitchNotification(sessionId, prev, next, devName, reason);
        }
        return true;
    }

    public bool TryGetDiagnostics(out string diagnosticsText, out IpcStatus ipcStatus)
    {
        diagnosticsText = string.Empty;
        if (!Call(IpcCommand.GetDiagnostics, ReadOnlySpan<byte>.Empty, out var body, out ipcStatus) ||
            ipcStatus != IpcStatus.Ok)
        {
            return false;
        }
        diagnosticsText = Encoding.UTF8.GetString(body);
        return true;
    }

    private bool Call(IpcCommand cmd, ReadOnlySpan<byte> payload, out byte[] responseBody, out IpcStatus ipcStatus)
    {
        responseBody = Array.Empty<byte>();
        ipcStatus = IpcStatus.NotReady;
        if (payload.Length > MaxPayload)
        {
            ipcStatus = IpcStatus.InvalidRequest;
            return false;
        }

        // Connect() spins until its timeout if the pipe does not exist. This call returns at once.
        if (!WaitNamedPipeW(@"\\.\pipe\" + _pipeShortName, (uint)_timeoutMs))
        {
            return false;
        }

        try
        {
            using var timeout = new CancellationTokenSource(_timeoutMs);
            using var pipe = new NamedPipeClientStream(
                ".",
                _pipeShortName,
                PipeDirection.InOut,
                PipeOptions.Asynchronous, // Needed to stop waiting for a stuck service.
                System.Security.Principal.TokenImpersonationLevel.Identification);
            pipe.Connect(_timeoutMs);
            pipe.ReadMode = PipeTransmissionMode.Message;

            byte[] wireIn = new byte[HeaderSize + payload.Length];
            BinaryPrimitives.WriteUInt32LittleEndian(wireIn.AsSpan(0, 4), IpcMagic);
            BinaryPrimitives.WriteUInt16LittleEndian(wireIn.AsSpan(4, 2), IpcVersion);
            BinaryPrimitives.WriteUInt16LittleEndian(wireIn.AsSpan(6, 2), (ushort)cmd);
            BinaryPrimitives.WriteUInt32LittleEndian(wireIn.AsSpan(8, 4), (uint)payload.Length);
            BinaryPrimitives.WriteUInt32LittleEndian(wireIn.AsSpan(12, 4), 0);
            if (!payload.IsEmpty)
            {
                payload.CopyTo(wireIn.AsSpan(HeaderSize));
            }

            pipe.WriteAsync(wireIn, timeout.Token).AsTask().GetAwaiter().GetResult();
            pipe.Flush();

            using var ms = new MemoryStream();
            byte[] buf = new byte[4096];
            do
            {
                int read = pipe.ReadAsync(buf, timeout.Token).AsTask().GetAwaiter().GetResult();
                if (read <= 0) break;
                ms.Write(buf, 0, read);
            } while (!pipe.IsMessageComplete);

            byte[] wireOut = ms.ToArray();
            if (wireOut.Length < HeaderSize)
            {
                ipcStatus = IpcStatus.Failed;
                return false;
            }

            uint magic = BinaryPrimitives.ReadUInt32LittleEndian(wireOut.AsSpan(0, 4));
            ushort version = BinaryPrimitives.ReadUInt16LittleEndian(wireOut.AsSpan(4, 2));
            uint bodyLen = BinaryPrimitives.ReadUInt32LittleEndian(wireOut.AsSpan(8, 4));
            ipcStatus = (IpcStatus)BinaryPrimitives.ReadUInt32LittleEndian(wireOut.AsSpan(12, 4));

            if (magic != IpcMagic || version != IpcVersion || bodyLen > MaxPayload ||
                wireOut.Length != HeaderSize + (int)bodyLen)
            {
                ipcStatus = IpcStatus.Failed;
                return false;
            }

            responseBody = bodyLen == 0 ? Array.Empty<byte>() : wireOut[HeaderSize..];
            return true;
        }
        catch (Exception ex) when (ex is TimeoutException or OperationCanceledException)
        {
            ipcStatus = IpcStatus.NotReady;
            return false;
        }
        catch (UnauthorizedAccessException)
        {
            ipcStatus = IpcStatus.Denied;
            return false;
        }
        catch (IOException)
        {
            ipcStatus = IpcStatus.NotReady;
            return false;
        }
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool WaitNamedPipeW(string lpNamedPipeName, uint nTimeOut);

    private static ushort ReadU16(ReadOnlySpan<byte> s, ref int o)
    {
        ushort v = BinaryPrimitives.ReadUInt16LittleEndian(s.Slice(o, 2));
        o += 2;
        return v;
    }

    private static uint ReadU32(ReadOnlySpan<byte> s, ref int o)
    {
        uint v = BinaryPrimitives.ReadUInt32LittleEndian(s.Slice(o, 4));
        o += 4;
        return v;
    }

    private static int ReadI32(ReadOnlySpan<byte> s, ref int o)
    {
        int v = BinaryPrimitives.ReadInt32LittleEndian(s.Slice(o, 4));
        o += 4;
        return v;
    }

    private static ulong ReadU64(ReadOnlySpan<byte> s, ref int o)
    {
        ulong v = BinaryPrimitives.ReadUInt64LittleEndian(s.Slice(o, 8));
        o += 8;
        return v;
    }

    private static string ReadFixedUtf8(ReadOnlySpan<byte> s, ref int o, int len)
    {
        var slice = s.Slice(o, len);
        o += len;
        int nul = slice.IndexOf((byte)0);
        if (nul >= 0) slice = slice[..nul];
        return Encoding.UTF8.GetString(slice);
    }

    private static void WriteFixedUtf8(Span<byte> dst, int offset, int len, string value)
    {
        if (string.IsNullOrEmpty(value)) return;
        byte[] bytes = Encoding.UTF8.GetBytes(value);
        int take = Math.Min(bytes.Length, len - 1);
        bytes.AsSpan(0, take).CopyTo(dst.Slice(offset, take));
    }
}
