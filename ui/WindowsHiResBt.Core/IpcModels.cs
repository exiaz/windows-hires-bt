namespace WindowsHiResBt.Core;

public enum IpcCommand : ushort
{
    Ping = 1,
    GetStatus = 2,
    ListDevices = 3,
    SelectDevice = 4,
    SetProfile = 5,
    SetPreferences = 6,
    SetLdacQuality = 7,
    Reconnect = 8,
    RollbackLastGood = 9,
    PollNotification = 10,
    GetDiagnostics = 11,
    SimControl = 12,
}

public enum IpcStatus : uint
{
    Ok = 0,
    InvalidRequest = 1,
    UnsupportedVersion = 2,
    UnknownCommand = 3,
    NotFound = 4,
    NotReady = 5,
    Busy = 6,
    Denied = 7,
    Failed = 8,
}

public enum ConnectionState : byte
{
    Disconnected = 0,
    ConnectedIdle = 1,
    Negotiating = 2,
    Streaming = 3,
    ServiceUnavailable = 4,
}

public enum ListeningProfile : byte
{
    HighQuality = 0,
    LowLatency = 1,
}

public enum A2dpCodec : byte
{
    None = 0,
    Sbc = 1,
    Ldac = 2,
}

public enum DriverBindingKind : byte
{
    MicrosoftInbox = 0,
    CustomDriver = 1,
    OtherOrUnknown = 2,
}

public enum PcmSampleFormat : byte
{
    S16Le = 0,
    S24Le = 1,
    S32Le = 2,
    F32Le = 3,
}

public enum LdacQualityMode : byte
{
    Hq = 0,
    Sq = 1,
    Mq = 2,
}

public enum CodecChoice : byte
{
    Ldac = 0,
    Sbc = 1,
    SbcDualChannel = 2,
}

[Flags]
public enum StatusFlags : uint
{
    None = 0,
    Simulated = 1u << 0,
    Resampling = 1u << 1,
    PendingRenegotiation = 1u << 2,
    IdleSuspended = 1u << 3,
    AbrEnabled = 1u << 4,
    HasLastGood = 1u << 5,
    HfpActive = 1u << 6,
    AudioFeedActive = 1u << 7,
}

public static class A2dpMasks
{
    public const byte LdacFreq44100 = 0x20;
    public const byte LdacFreq48000 = 0x10;
    public const byte LdacFreq88200 = 0x08;
    public const byte LdacFreq96000 = 0x04;

    public const byte SbcFreq44100 = 0x20;
    public const byte SbcFreq48000 = 0x10;
    public const byte SbcCmDual = 0x04;
    public const byte SbcCmStereo = 0x02;
    public const byte SbcCmJoint = 0x01;
}

public sealed record DeviceEntry(
    string DeviceKey,
    string DisplayName,
    DriverBindingKind BindingKind,
    bool Present,
    bool IsActive,
    bool HasSavedPrefs,
    ListeningProfile Profile,
    bool AllowLdac,
    bool EnableAbr,
    bool HasLastGood,
    uint LdacPrefRate,
    LdacQualityMode LdacQuality,
    byte SbcCmMask,
    byte SbcMaxBitpool)
{
    // Screen readers read this text for a device in a list.
    public override string ToString() =>
        $"{DisplayName}, {(BindingKind == DriverBindingKind.CustomDriver ? "Windows Audio Control driver" : "Windows default driver")}";
}

public sealed record ServiceStatusSnapshot(
    ulong SessionId,
    ulong SnapshotSeq,
    ulong UptimeMs,
    StatusFlags Flags,
    ConnectionState State,
    ListeningProfile Profile,
    A2dpCodec RequestedCodec,
    A2dpCodec ActiveCodec,
    DriverBindingKind BindingKind,
    PcmSampleFormat SourceFormat,
    byte ActiveSbcBitpool,
    byte ActiveSbcChannelMode,
    int ActiveLdacEqmid,
    uint SampleRate,
    uint SourceSampleRate,
    uint TargetBitrateKbps,
    bool PeerDiscovered,
    bool PeerSupportsLdac,
    byte PeerLdacFreqMask,
    byte PeerLdacCmMask,
    bool PeerSupportsSbc,
    byte PeerSbcFreqMask,
    byte PeerSbcCmMask,
    byte PeerSbcMinBitpool,
    byte PeerSbcMaxBitpool,
    bool PeerSupportsAac,
    bool PeerSupportsDelayReporting,
    ushort PeerDelay100Us,
    ulong TxSubmitted,
    ulong TxCompleted,
    ulong TxFailed,
    ulong TxCancelled,
    ulong TxDropped,
    ulong BitrateChangeCount,
    ulong PcmUnderruns,
    ulong PcmOverruns,
    ulong PacerStallClamps,
    string DeviceKey,
    string DeviceName,
    string FallbackReason,
    string MonitoredEndpoint)
{
    public bool IsSimulated => (Flags & StatusFlags.Simulated) != 0;
    public bool IsResampling => (Flags & StatusFlags.Resampling) != 0;
    public bool IsPendingRenegotiation => (Flags & StatusFlags.PendingRenegotiation) != 0;
    public bool IsIdleSuspended => (Flags & StatusFlags.IdleSuspended) != 0;
    public bool IsAbrEnabled => (Flags & StatusFlags.AbrEnabled) != 0;
    public bool HasLastGood => (Flags & StatusFlags.HasLastGood) != 0;
    public bool IsHfpActive => (Flags & StatusFlags.HfpActive) != 0;
    public bool IsAudioFeedActive => (Flags & StatusFlags.AudioFeedActive) != 0;
}

public sealed record CodecSwitchNotification(
    ulong SessionId,
    A2dpCodec PreviousCodec,
    A2dpCodec NewCodec,
    string DeviceName,
    string Reason);

public sealed record PreferencesUpdateRequest(
    string DeviceKey,
    bool AllowLdac,
    LdacQualityMode LdacQuality,
    LdacQualityMode LdacAbrMaxQuality,
    bool EnableAbr,
    PcmSampleFormat LdacSampleFormat,
    byte SbcCmMask,
    byte SbcMaxBitpool,
    bool RenegotiateNow,
    uint LdacPrefRate,
    uint SbcPrefRate,
    uint IdleSuspendMs);

public interface IServiceBackend
{
    bool TryGetStatus(out ServiceStatusSnapshot? status, out IpcStatus ipcStatus);
    bool TryListDevices(out IReadOnlyList<DeviceEntry> devices, out int activeIndex, out IpcStatus ipcStatus);
    bool SelectDevice(string deviceKey, out IpcStatus ipcStatus);
    bool SetProfile(string deviceKey, ListeningProfile profile, out IpcStatus ipcStatus);
    bool SetPreferences(PreferencesUpdateRequest request, out IpcStatus ipcStatus);
    bool SetLdacQuality(string deviceKey, LdacQualityMode quality, out IpcStatus ipcStatus);
    bool Reconnect(string deviceKey, out IpcStatus ipcStatus);
    bool RollbackLastGood(string deviceKey, out IpcStatus ipcStatus);
    bool TryPollNotification(out CodecSwitchNotification? notification, out IpcStatus ipcStatus);
    bool TryGetDiagnostics(out string diagnosticsText, out IpcStatus ipcStatus);
}
