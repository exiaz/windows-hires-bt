namespace WindowsHiResBt.Core;

public enum DemoScenario
{
    StreamingLdac,
    StreamingNoAudio,
    AbrBitrateDrop,
    FallbackLdacToSbc,
    ConnectedIdle,
    PendingRenegotiation,
    WindowsDefaultUnknown,
    HfpCallActive,
    NoBluetoothDevice,
    ServiceUnavailable,
}

// Deterministic in-memory backend for DESIGN.md prototyping and automated UI testing.
public sealed class DemoServiceBackend : IServiceBackend
{
    private sealed class DeviceState
    {
        public required string Key { get; init; }
        public required string Name { get; set; }
        public DriverBindingKind Binding { get; set; }
        public bool Present { get; set; } = true;
        public ListeningProfile Profile { get; set; } = ListeningProfile.HighQuality;
        public bool AllowLdac { get; set; } = true;
        public bool EnableAbr { get; set; } = true;
        public uint LdacPrefRate { get; set; } = 48000;
        public LdacQualityMode LdacQuality { get; set; } = LdacQualityMode.Sq;
        public byte SbcCmMask { get; set; } = A2dpMasks.SbcCmJoint | A2dpMasks.SbcCmStereo;
        public byte SbcMaxBitpool { get; set; } = 53;
        public bool HasLastGood { get; set; } = true;
        public bool LastGoodAllowLdac { get; set; } = true;
        public uint LastGoodRate { get; set; } = 48000;
        public byte LastGoodSbcCmMask { get; set; } = A2dpMasks.SbcCmJoint | A2dpMasks.SbcCmStereo;
        public byte LastGoodSbcMaxBitpool { get; set; } = 53;
    }

    private readonly List<DeviceState> _devices =
    [
        new()
        {
            Key = "dev_sim_wh950nb",
            Name = "EDIFIER WH950NB",
            Binding = DriverBindingKind.CustomDriver,
        },
        new()
        {
            Key = "dev_sim_buds",
            Name = "Galaxy Buds3 FE",
            Binding = DriverBindingKind.MicrosoftInbox,
        },
    ];

    private readonly Queue<CodecSwitchNotification> _notifications = new();
    private int _activeIndex;
    private ulong _sessionId = 500;
    private ulong _seq = 1;
    private bool _serviceUnavailable;
    private ConnectionState _connState = ConnectionState.Streaming;
    private A2dpCodec _activeCodec = A2dpCodec.Ldac;
    private uint _sampleRate = 48000;
    private uint _sourceSampleRate = 48000;
    private uint _targetBitrate = 660;
    private bool _pendingRenegotiation;
    private bool _idleSuspended;
    private bool _hfpActive;
    private string _fallbackReason = string.Empty;
    private string _monitoredEndpoint = "Speakers (Senary Audio)";
    private ulong _bitrateChanges;

    public bool ServiceStopped { get; private set; }

    public void ApplyScenario(DemoScenario scenario)
    {
        _serviceUnavailable = false;
        _pendingRenegotiation = false;
        _idleSuspended = false;
        _hfpActive = false;
        _fallbackReason = string.Empty;
        _seq++;

        switch (scenario)
        {
            case DemoScenario.StreamingLdac:
                EnsureTwoDevices();
                _activeIndex = 0;
                _connState = ConnectionState.Streaming;
                _activeCodec = A2dpCodec.Ldac;
                _sampleRate = 48000;
                _sourceSampleRate = 48000;
                _targetBitrate = 660;
                _devices[0].AllowLdac = true;
                _devices[0].EnableAbr = true;
                break;

            case DemoScenario.StreamingNoAudio:
                EnsureTwoDevices();
                _activeIndex = 0;
                _connState = ConnectionState.Streaming;
                _activeCodec = A2dpCodec.None;
                _sampleRate = 48000;
                _targetBitrate = 0;
                break;

            case DemoScenario.AbrBitrateDrop:
                EnsureTwoDevices();
                _activeIndex = 0;
                _connState = ConnectionState.Streaming;
                _activeCodec = A2dpCodec.Ldac;
                _sampleRate = 48000;
                _targetBitrate = 330;
                _bitrateChanges++;
                // ABR bitrate swings must enqueue ZERO notifications.
                break;

            case DemoScenario.FallbackLdacToSbc:
                EnsureTwoDevices();
                _activeIndex = 0;
                _connState = ConnectionState.Streaming;
                _activeCodec = A2dpCodec.Sbc;
                _sampleRate = 48000;
                _targetBitrate = 357;
                _fallbackReason = "LDAC link unstable; switched to SBC";
                _notifications.Enqueue(new CodecSwitchNotification(
                    _sessionId, A2dpCodec.Ldac, A2dpCodec.Sbc, _devices[0].Name, _fallbackReason));
                break;

            case DemoScenario.ConnectedIdle:
                EnsureTwoDevices();
                _activeIndex = 0;
                _connState = ConnectionState.ConnectedIdle;
                _activeCodec = A2dpCodec.None;
                _sampleRate = 0;
                _targetBitrate = 0;
                _idleSuspended = true;
                break;

            case DemoScenario.PendingRenegotiation:
                EnsureTwoDevices();
                _activeIndex = 0;
                _connState = ConnectionState.Streaming;
                _devices[0].AllowLdac = true;
                _activeCodec = A2dpCodec.Sbc;
                _sampleRate = 48000;
                _targetBitrate = 357;
                _pendingRenegotiation = true;
                break;

            case DemoScenario.WindowsDefaultUnknown:
                EnsureTwoDevices();
                _activeIndex = 1;
                _connState = ConnectionState.ConnectedIdle;
                _activeCodec = A2dpCodec.None;
                _sampleRate = 0;
                _targetBitrate = 0;
                break;

            case DemoScenario.HfpCallActive:
                EnsureTwoDevices();
                _activeIndex = 0;
                _connState = ConnectionState.ConnectedIdle;
                _activeCodec = A2dpCodec.None;
                _targetBitrate = 0;
                _hfpActive = true;
                _monitoredEndpoint = "Headset (WH950NB Hands-Free AG Audio)";
                break;

            case DemoScenario.NoBluetoothDevice:
                _devices.Clear();
                _activeIndex = -1;
                _connState = ConnectionState.Disconnected;
                _activeCodec = A2dpCodec.None;
                _sampleRate = 0;
                _targetBitrate = 0;
                break;

            case DemoScenario.ServiceUnavailable:
                _serviceUnavailable = true;
                break;
        }
    }

    private void EnsureTwoDevices()
    {
        if (_devices.Count >= 2) return;
        _devices.Clear();
        _devices.Add(new DeviceState
        {
            Key = "dev_sim_wh950nb",
            Name = "EDIFIER WH950NB",
            Binding = DriverBindingKind.CustomDriver,
        });
        _devices.Add(new DeviceState
        {
            Key = "dev_sim_buds",
            Name = "Galaxy Buds3 FE",
            Binding = DriverBindingKind.MicrosoftInbox,
        });
    }

    public bool TryGetStatus(out ServiceStatusSnapshot? status, out IpcStatus ipcStatus)
    {
        status = null;
        if (_serviceUnavailable)
        {
            ipcStatus = IpcStatus.NotReady;
            return false;
        }

        ipcStatus = IpcStatus.Ok;
        var dev = _activeIndex >= 0 && _activeIndex < _devices.Count ? _devices[_activeIndex] : null;
        bool custom = dev?.Binding == DriverBindingKind.CustomDriver;
        var activeCodec = custom ? _activeCodec : A2dpCodec.None;
        var reqCodec = dev is not null && !dev.AllowLdac ? A2dpCodec.Sbc : A2dpCodec.Ldac;
        var flags = StatusFlags.Simulated | StatusFlags.AudioFeedActive;
        if (dev?.EnableAbr == true && activeCodec == A2dpCodec.Ldac) flags |= StatusFlags.AbrEnabled;
        if (_pendingRenegotiation) flags |= StatusFlags.PendingRenegotiation;
        if (_idleSuspended) flags |= StatusFlags.IdleSuspended;
        if (dev?.HasLastGood == true) flags |= StatusFlags.HasLastGood;
        if (_hfpActive) flags |= StatusFlags.HfpActive;
        if (_sampleRate != 0 && _sourceSampleRate != 0 && _sampleRate != _sourceSampleRate)
        {
            flags |= StatusFlags.Resampling;
        }

        status = new ServiceStatusSnapshot(
            SessionId: custom ? _sessionId : 0,
            SnapshotSeq: _seq,
            UptimeMs: 120_000,
            Flags: flags,
            State: dev is null ? ConnectionState.Disconnected : (custom ? _connState : ConnectionState.ConnectedIdle),
            Profile: dev?.Profile ?? ListeningProfile.HighQuality,
            RequestedCodec: reqCodec,
            ActiveCodec: activeCodec,
            BindingKind: dev?.Binding ?? DriverBindingKind.OtherOrUnknown,
            SourceFormat: PcmSampleFormat.F32Le,
            ActiveSbcBitpool: activeCodec == A2dpCodec.Sbc ? (dev?.SbcMaxBitpool ?? (byte)53) : (byte)0,
            ActiveSbcChannelMode: activeCodec == A2dpCodec.Sbc ? (dev?.SbcCmMask ?? A2dpMasks.SbcCmJoint) : (byte)0,
            ActiveLdacEqmid: activeCodec == A2dpCodec.Ldac ? (int)(dev?.LdacQuality ?? LdacQualityMode.Sq) : -1,
            SampleRate: custom ? _sampleRate : 0,
            SourceSampleRate: custom ? _sourceSampleRate : 0,
            TargetBitrateKbps: custom && activeCodec != A2dpCodec.None ? _targetBitrate : 0,
            PeerDiscovered: custom,
            PeerSupportsLdac: custom,
            PeerLdacFreqMask: custom ? (byte)(A2dpMasks.LdacFreq44100 | A2dpMasks.LdacFreq48000 | A2dpMasks.LdacFreq88200 | A2dpMasks.LdacFreq96000) : (byte)0,
            PeerLdacCmMask: custom ? (byte)0x07 : (byte)0,
            PeerSupportsSbc: custom,
            PeerSbcFreqMask: custom ? (byte)(A2dpMasks.SbcFreq44100 | A2dpMasks.SbcFreq48000) : (byte)0,
            PeerSbcCmMask: custom ? (byte)0x0F : (byte)0,
            PeerSbcMinBitpool: custom ? (byte)2 : (byte)0,
            PeerSbcMaxBitpool: custom ? (byte)53 : (byte)0,
            PeerSupportsAac: custom,
            PeerSupportsDelayReporting: custom,
            PeerDelay100Us: custom ? (ushort)1500 : (ushort)0,
            TxSubmitted: 480,
            TxCompleted: 479,
            TxFailed: 0,
            TxCancelled: 0,
            TxDropped: 0,
            BitrateChangeCount: _bitrateChanges,
            PcmUnderruns: 0,
            PcmOverruns: 0,
            PacerStallClamps: 0,
            DeviceKey: dev?.Key ?? string.Empty,
            DeviceName: dev?.Name ?? string.Empty,
            FallbackReason: _fallbackReason,
            MonitoredEndpoint: _monitoredEndpoint);
        return true;
    }

    public bool TryListDevices(out IReadOnlyList<DeviceEntry> devices, out int activeIndex, out IpcStatus ipcStatus)
    {
        if (_serviceUnavailable)
        {
            devices = Array.Empty<DeviceEntry>();
            activeIndex = -1;
            ipcStatus = IpcStatus.NotReady;
            return false;
        }
        ipcStatus = IpcStatus.Ok;
        activeIndex = _activeIndex;
        devices = _devices.Select((d, idx) => new DeviceEntry(
            d.Key, d.Name, d.Binding, d.Present, idx == _activeIndex, true, d.Profile,
            d.AllowLdac, d.EnableAbr, d.HasLastGood, d.LdacPrefRate, d.LdacQuality,
            d.SbcCmMask, d.SbcMaxBitpool)).ToList();
        return true;
    }

    public bool SelectDevice(string deviceKey, out IpcStatus ipcStatus)
    {
        if (_serviceUnavailable) { ipcStatus = IpcStatus.NotReady; return false; }
        int idx = _devices.FindIndex(d => d.Key == deviceKey);
        if (idx < 0) { ipcStatus = IpcStatus.NotFound; return false; }
        _activeIndex = idx;
        _seq++;
        ipcStatus = IpcStatus.Ok;
        return true;
    }

    public bool SetProfile(string deviceKey, ListeningProfile profile, out IpcStatus ipcStatus)
    {
        if (_serviceUnavailable) { ipcStatus = IpcStatus.NotReady; return false; }
        var dev = Find(deviceKey);
        if (dev is null) { ipcStatus = IpcStatus.NotFound; return false; }
        dev.Profile = profile;
        _seq++;
        ipcStatus = IpcStatus.Ok;
        return true;
    }

    public bool SetPreferences(PreferencesUpdateRequest request, out IpcStatus ipcStatus)
    {
        if (_serviceUnavailable) { ipcStatus = IpcStatus.NotReady; return false; }
        var dev = Find(request.DeviceKey);
        if (dev is null) { ipcStatus = IpcStatus.NotFound; return false; }

        if (!_pendingRenegotiation && _activeCodec != A2dpCodec.None && string.IsNullOrEmpty(_fallbackReason))
        {
            dev.HasLastGood = true;
            dev.LastGoodAllowLdac = dev.AllowLdac;
            dev.LastGoodRate = dev.LdacPrefRate;
            dev.LastGoodSbcCmMask = dev.SbcCmMask;
            dev.LastGoodSbcMaxBitpool = dev.SbcMaxBitpool;
        }

        dev.AllowLdac = request.AllowLdac;
        dev.EnableAbr = request.EnableAbr;
        dev.LdacQuality = request.LdacQuality;
        dev.LdacPrefRate = request.LdacPrefRate;
        dev.SbcCmMask = request.SbcCmMask;
        dev.SbcMaxBitpool = request.SbcMaxBitpool;
        _fallbackReason = string.Empty;

        var wantedCodec = request.AllowLdac ? A2dpCodec.Ldac : A2dpCodec.Sbc;
        if (request.RenegotiateNow)
        {
            var prev = _activeCodec;
            _activeCodec = wantedCodec;
            _sampleRate = request.AllowLdac ? (request.LdacPrefRate == 0 ? 48000u : request.LdacPrefRate) : 48000u;
            _targetBitrate = wantedCodec == A2dpCodec.Ldac
                ? (request.LdacQuality == LdacQualityMode.Hq ? 990u : request.LdacQuality == LdacQualityMode.Mq ? 330u : 660u)
                : (request.SbcCmMask == A2dpMasks.SbcCmDual ? 492u : 357u);
            _pendingRenegotiation = false;
            if (prev != A2dpCodec.None && prev != _activeCodec)
            {
                _notifications.Enqueue(new CodecSwitchNotification(_sessionId, prev, _activeCodec, dev.Name, string.Empty));
            }
        }
        else
        {
            _pendingRenegotiation = _activeCodec != A2dpCodec.None &&
                                    (_activeCodec != wantedCodec ||
                                     (wantedCodec == A2dpCodec.Ldac && request.LdacPrefRate != 0 && request.LdacPrefRate != _sampleRate));
        }

        _seq++;
        ipcStatus = IpcStatus.Ok;
        return true;
    }

    public bool SetLdacQuality(string deviceKey, LdacQualityMode quality, out IpcStatus ipcStatus)
    {
        if (_serviceUnavailable) { ipcStatus = IpcStatus.NotReady; return false; }
        var dev = Find(deviceKey);
        if (dev is null) { ipcStatus = IpcStatus.NotFound; return false; }
        dev.LdacQuality = quality;
        if (_activeCodec == A2dpCodec.Ldac && !dev.EnableAbr)
        {
            _targetBitrate = quality == LdacQualityMode.Hq ? 990u : quality == LdacQualityMode.Mq ? 330u : 660u;
            _bitrateChanges++;
        }
        _seq++;
        ipcStatus = IpcStatus.Ok;
        return true;
    }

    public bool Reconnect(string deviceKey, out IpcStatus ipcStatus)
    {
        if (_serviceUnavailable) { ipcStatus = IpcStatus.NotReady; return false; }
        var dev = Find(deviceKey);
        if (dev is null) { ipcStatus = IpcStatus.NotFound; return false; }
        var prev = _activeCodec;
        _activeCodec = dev.AllowLdac ? A2dpCodec.Ldac : A2dpCodec.Sbc;
        _sampleRate = dev.AllowLdac ? (dev.LdacPrefRate == 0 ? 48000u : dev.LdacPrefRate) : 48000u;
        _targetBitrate = _activeCodec == A2dpCodec.Ldac ? 660u : (dev.SbcCmMask == A2dpMasks.SbcCmDual ? 492u : 357u);
        _pendingRenegotiation = false;
        _fallbackReason = string.Empty;
        if (prev != A2dpCodec.None && prev != _activeCodec)
        {
            _notifications.Enqueue(new CodecSwitchNotification(_sessionId, prev, _activeCodec, dev.Name, string.Empty));
        }
        _seq++;
        ipcStatus = IpcStatus.Ok;
        return true;
    }

    public bool RollbackLastGood(string deviceKey, out IpcStatus ipcStatus)
    {
        if (_serviceUnavailable) { ipcStatus = IpcStatus.NotReady; return false; }
        var dev = Find(deviceKey);
        if (dev is null || !dev.HasLastGood) { ipcStatus = IpcStatus.NotFound; return false; }
        dev.AllowLdac = dev.LastGoodAllowLdac;
        dev.LdacPrefRate = dev.LastGoodRate;
        dev.SbcCmMask = dev.LastGoodSbcCmMask;
        dev.SbcMaxBitpool = dev.LastGoodSbcMaxBitpool;
        return Reconnect(deviceKey, out ipcStatus);
    }

    public bool TryPollNotification(out CodecSwitchNotification? notification, out IpcStatus ipcStatus)
    {
        notification = null;
        if (_serviceUnavailable) { ipcStatus = IpcStatus.NotReady; return false; }
        ipcStatus = IpcStatus.Ok;
        if (_notifications.Count > 0) notification = _notifications.Dequeue();
        return true;
    }

    public bool TryGetDiagnostics(out string diagnosticsText, out IpcStatus ipcStatus)
    {
        if (_serviceUnavailable)
        {
            diagnosticsText = string.Empty;
            ipcStatus = IpcStatus.NotReady;
            return false;
        }
        ipcStatus = IpcStatus.Ok;
        diagnosticsText =
            $"Windows Audio Control Diagnostics (Redacted)\n" +
            $"Device: Sink #{(_activeIndex >= 0 ? _activeIndex + 1 : 0)}\n" +
            $"Transport: DemoSimulation\n" +
            $"SessionId: {_sessionId} (seq {_seq})\n" +
            $"State: {_connState}\n" +
            $"Codec: active={_activeCodec}, rate={_sampleRate} Hz, target={_targetBitrate} kbps\n" +
            $"BitrateChanges: {_bitrateChanges}\n";
        return true;
    }

    private DeviceState? Find(string key)
    {
        if (string.IsNullOrEmpty(key))
        {
            return _activeIndex >= 0 && _activeIndex < _devices.Count ? _devices[_activeIndex] : null;
        }
        return _devices.FirstOrDefault(d => d.Key == key);
    }
}
