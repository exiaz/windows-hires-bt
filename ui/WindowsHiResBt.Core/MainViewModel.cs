using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Runtime.CompilerServices;

namespace WindowsHiResBt.Core;

public sealed record UiToastEvent(string Title, string Body);

// Shared reactive state for both TrayFlyoutWindow and SettingsWindow (DESIGN.md).
public sealed class MainViewModel : INotifyPropertyChanged
{
    private readonly IServiceBackend _backend;
    private (ulong SessionId, A2dpCodec Prev, A2dpCodec Next)? _lastNotification;

    private ServiceStatusSnapshot? _status;
    private bool _serviceAvailable = true;
    private string _selectedDeviceKey = string.Empty;
    private int _refreshGeneration;
    private bool _pollInFlight;

    // Editable draft fields in SettingsWindow (cancelled automatically if target device changes).
    private CodecChoice _draftCodec = CodecChoice.Ldac;
    private bool _draftAbrEnabled = true;
    private LdacQualityMode _draftLdacQuality = LdacQualityMode.Sq;
    private uint _draftSampleRate = 48000;
    private bool _hasUnsavedChanges;
    private string _actionFeedback = string.Empty;

    public event PropertyChangedEventHandler? PropertyChanged;
    public event Action<UiToastEvent>? ToastRequested;

    public MainViewModel(IServiceBackend backend)
    {
        _backend = backend;
    }

    public ObservableCollection<DeviceEntry> Devices { get; } = [];

    public bool ServiceAvailable => _serviceAvailable;
    public bool HasDevices => _serviceAvailable && Devices.Count > 0;
    public bool ShowEmptyState => _serviceAvailable && Devices.Count == 0;
    public bool ShowSimulationBanner => _serviceAvailable && (_status?.IsSimulated ?? false);
    // Without a device or a service, the header already shows the same text.
    public bool ShowPrimaryStatus => HeaderDeviceName != PrimaryStatusLine;
    public bool ShowHfpBanner => _serviceAvailable && (_status?.IsHfpActive ?? false);
    public bool IsCustomDriverBound => _serviceAvailable && _status?.BindingKind == DriverBindingKind.CustomDriver;
    public bool IsWindowsDefaultBound => _serviceAvailable && _status?.BindingKind == DriverBindingKind.MicrosoftInbox;
    public bool CanControlProfile => IsCustomDriverBound && !ShowEmptyState;
    public bool CanEditCodecPrefs => IsCustomDriverBound && !ShowEmptyState;
    public bool CanReconnectNow => IsCustomDriverBound && !ShowEmptyState;
    public bool CanRollbackLastGood => IsCustomDriverBound && (_status?.HasLastGood ?? false);
    public bool IsHighQualitySelected => (_status?.Profile ?? ListeningProfile.HighQuality) == ListeningProfile.HighQuality;
    public bool IsLowLatencySelected => (_status?.Profile ?? ListeningProfile.HighQuality) == ListeningProfile.LowLatency;
    public bool ShowPendingBanner => _serviceAvailable && (_status?.IsPendingRenegotiation ?? false);
    public bool ShowFallbackBanner => _serviceAvailable && !string.IsNullOrEmpty(_status?.FallbackReason);
    public bool HasUnsavedChanges => _hasUnsavedChanges;
    public string ActionFeedback => _actionFeedback;
    public string SelectedDeviceKey => _selectedDeviceKey;
    public ServiceStatusSnapshot? CurrentSnapshot => _status;

    public bool HasLiveMetrics => HasDevices && IsCustomDriverBound &&
        _status is { State: ConnectionState.Streaming, ActiveCodec: not A2dpCodec.None, IsHfpActive: false };
    public bool LiveLdac => HasLiveMetrics && _status!.ActiveCodec == A2dpCodec.Ldac;
    public bool LiveHiRes => LiveLdac && _status is { TargetBitrateKbps: 990, SampleRate: 96000,
        SourceSampleRate: >= 96000, SourceFormat: not PcmSampleFormat.S16Le, IsResampling: false };
    public string StatusLabel => HasLiveMetrics && !ShowPendingBanner ? "Streaming" : PrimaryStatusLine;
    public string CodecLabel => !HasLiveMetrics ? SecondaryMetricsLine : LiveLdac
        ? (_status!.IsAbrEnabled ? "Auto bitrate" : "Fixed bitrate")
        : _status!.ActiveSbcChannelMode == A2dpMasks.SbcCmDual ? "SBC · Dual Channel" : "SBC · Joint Stereo";
    public string Bitrate => HasLiveMetrics && _status!.TargetBitrateKbps > 0 ? _status.TargetBitrateKbps.ToString() : "—";
    public string SampleRate => HasLiveMetrics && _status!.SampleRate > 0 ? FormatRateKhz(_status.SampleRate).Replace(" kHz", "") : "—";
    public string Buffer => HasLiveMetrics ? (IsLowLatencySelected ? "20" : "40") : "—";

    public string HeaderDeviceName
    {
        get
        {
            if (!_serviceAvailable) return "Audio service unavailable";
            if (Devices.Count == 0) return "No Bluetooth audio device connected";
            return string.IsNullOrWhiteSpace(_status?.DeviceName) ? Devices[0].DisplayName : _status.DeviceName;
        }
    }

    // Exact microcopy from DESIGN.md state table.
    public string PrimaryStatusLine
    {
        get
        {
            if (!_serviceAvailable) return "Audio service unavailable";
            if (Devices.Count == 0) return "No Bluetooth audio device connected";
            var s = _status;
            if (s is null) return "Connected · Idle";
            if (s.IsHfpActive) return "Hands-free audio active";
            if (s.BindingKind == DriverBindingKind.MicrosoftInbox)
            {
                return "Windows default · Active codec unknown";
            }
            if (s.IsPendingRenegotiation)
            {
                string req = FormatCodec(s.RequestedCodec);
                string active = s.ActiveCodec != A2dpCodec.None ? $" (Active: {FormatCodec(s.ActiveCodec)})" : string.Empty;
                return $"{req} requested · Reconnect required{active}";
            }
            if (s.State == ConnectionState.Streaming && s.ActiveCodec != A2dpCodec.None)
            {
                return $"Streaming · {FormatCodec(s.ActiveCodec)}";
            }
            if (s.State == ConnectionState.Negotiating) return "Negotiating audio codec";
            // Streaming without an active codec: the link is open, but no audio was sent yet.
            if (s.State is ConnectionState.ConnectedIdle or ConnectionState.Streaming) return "Connected · Idle";
            return "Disconnected";
        }
    }

    public string SecondaryMetricsLine
    {
        get
        {
            if (!_serviceAvailable) return "Live metrics paused while audio service is offline.";
            if (Devices.Count == 0) return "Connect a Bluetooth headset in Windows Bluetooth settings.";
            var s = _status;
            if (s is null) return string.Empty;
            if (s.IsHfpActive) return "Stereo audio can return automatically after the call ends.";
            if (s.BindingKind == DriverBindingKind.MicrosoftInbox)
            {
                return "Managed by Microsoft inbox A2DP driver (codec telemetry unavailable).";
            }
            if (s.State == ConnectionState.Streaming && s.ActiveCodec != A2dpCodec.None)
            {
                string rate = FormatRateKhz(s.SampleRate);
                string bitrate = s.TargetBitrateKbps > 0 ? $"{s.TargetBitrateKbps} kbps target" : "Bitrate pending";
                string mode = s.ActiveCodec == A2dpCodec.Ldac
                    ? (s.IsAbrEnabled ? "Auto" : FormatLdacQuality(s.ActiveLdacEqmid))
                    : (s.ActiveSbcChannelMode == A2dpMasks.SbcCmDual ? "Dual Channel" : "Joint Stereo");
                return $"{rate} · {bitrate} · {mode}";
            }
            if (s.State is ConnectionState.ConnectedIdle or ConnectionState.Streaming)
            {
                return s.IsIdleSuspended ? "Idle suspended · Ready on next audio" : "Ready for audio playback";
            }
            return "Waiting for Bluetooth A2DP link";
        }
    }

    public string MonitoredEndpointLine
    {
        get
        {
            if (!_serviceAvailable || _status is null || string.IsNullOrWhiteSpace(_status.MonitoredEndpoint))
            {
                return "Output monitor: Not attached";
            }
            return $"Monitoring: {_status.MonitoredEndpoint}";
        }
    }

    public string TrayTooltip
    {
        get
        {
            if (!_serviceAvailable) return "Windows Audio Control — Audio service unavailable";
            if (Devices.Count == 0) return "Windows Audio Control — No Bluetooth audio device connected";
            string title = $"{HeaderDeviceName} — {PrimaryStatusLine}";
            return HasLiveMetrics ? $"{title}\n{SecondaryMetricsLine}" : title;
        }
    }

    public string BoundDriverLabel => _status?.BindingKind switch
    {
        DriverBindingKind.CustomDriver => "Windows Audio Control (per-instance opt-in)",
        DriverBindingKind.MicrosoftInbox => "Windows default (Microsoft BthA2dp)",
        _ => "Unknown driver",
    };

    public string PeerCapabilitiesSummary
    {
        get
        {
            var s = _status;
            if (!_serviceAvailable || s is null) return "Unavailable while audio service is offline.";
            if (s.BindingKind == DriverBindingKind.MicrosoftInbox)
            {
                return "Capabilities are hidden while using Windows default driver.";
            }
            if (!s.PeerDiscovered) return "Headset capabilities not discovered yet.";

            var parts = new List<string>();
            if (s.PeerSupportsLdac)
            {
                var rates = new List<string>();
                if ((s.PeerLdacFreqMask & A2dpMasks.LdacFreq44100) != 0) rates.Add("44.1");
                if ((s.PeerLdacFreqMask & A2dpMasks.LdacFreq48000) != 0) rates.Add("48");
                if ((s.PeerLdacFreqMask & A2dpMasks.LdacFreq88200) != 0) rates.Add("88.2");
                if ((s.PeerLdacFreqMask & A2dpMasks.LdacFreq96000) != 0) rates.Add("96");
                parts.Add($"LDAC ({string.Join("/", rates)} kHz)");
            }
            if (s.PeerSupportsSbc)
            {
                parts.Add($"SBC (bitpool {s.PeerSbcMinBitpool}-{s.PeerSbcMaxBitpool})");
            }
            if (s.PeerSupportsAac)
            {
                parts.Add("AAC (via Windows default driver)");
            }
            if (s.PeerSupportsDelayReporting && s.PeerDelay100Us > 0)
            {
                parts.Add($"Sink delay {s.PeerDelay100Us / 10.0:F1} ms");
            }
            return string.Join(" · ", parts);
        }
    }

    public string DiagnosticsSummaryLine
    {
        get
        {
            var s = _status;
            if (!_serviceAvailable || s is null) return "No live session telemetry.";
            string pcm = s.SourceSampleRate > 0 ? $"{FormatRateKhz(s.SourceSampleRate)} {s.SourceFormat}" : "Idle";
            string enc = s.SampleRate > 0 ? FormatRateKhz(s.SampleRate) : "—";
            string rs = s.IsResampling ? "Resampling" : "Direct";
            return $"PCM: {pcm} → Encoder: {enc} ({rs}) · Bitrate changes: {s.BitrateChangeCount} · Underruns: {s.PcmUnderruns} · Session #{s.SessionId}";
        }
    }

    public string FallbackReasonText => _status?.FallbackReason ?? string.Empty;

    public CodecChoice DraftCodec
    {
        get => _draftCodec;
        set
        {
            if (_draftCodec == value) return;
            _draftCodec = value;
            if (_draftCodec != CodecChoice.Ldac && _draftSampleRate > 48000)
            {
                _draftSampleRate = 48000;
                OnPropertyChanged(nameof(DraftSampleRate));
            }
            MarkDirty();
            OnPropertyChanged();
            OnPropertyChanged(nameof(IsDraftLdac));
            OnPropertyChanged(nameof(CanChooseHighRates));
        }
    }

    public bool IsDraftLdac => _draftCodec == CodecChoice.Ldac;
    public bool CanChooseHighRates => _draftCodec == CodecChoice.Ldac && CanEditCodecPrefs;

    public bool DraftAbrEnabled
    {
        get => _draftAbrEnabled;
        set
        {
            if (_draftAbrEnabled == value) return;
            _draftAbrEnabled = value;
            MarkDirty();
            OnPropertyChanged();
            OnPropertyChanged(nameof(CanChooseManualLdacQuality));
        }
    }

    public bool CanChooseManualLdacQuality => IsDraftLdac && !_draftAbrEnabled && CanEditCodecPrefs;

    public LdacQualityMode DraftLdacQuality
    {
        get => _draftLdacQuality;
        set
        {
            if (_draftLdacQuality == value) return;
            _draftLdacQuality = value;
            MarkDirty();
            OnPropertyChanged();
        }
    }

    public uint DraftSampleRate
    {
        get => _draftSampleRate;
        set
        {
            if (_draftSampleRate == value) return;
            _draftSampleRate = value;
            MarkDirty();
            OnPropertyChanged();
        }
    }

    private sealed record PollResult(
        ServiceStatusSnapshot? Status,
        IReadOnlyList<DeviceEntry> Devices,
        List<CodecSwitchNotification> Notifications);

    public bool Refresh()
    {
        _refreshGeneration++;
        return Apply(Poll());
    }

    // Periodic path: a stopped or stuck service must not block the UI thread.
    public async Task RefreshAsync()
    {
        if (_pollInFlight) return;
        _pollInFlight = true;
        try
        {
            int generation = _refreshGeneration;
            var result = await Task.Run(Poll);
            if (generation == _refreshGeneration)
            {
                Apply(result, background: true);
            }
            else
            {
                // A user action refreshed the state during this poll. Its result is newer.
                RaiseNotifications(result.Notifications);
            }
        }
        finally
        {
            _pollInFlight = false;
        }
    }

    private PollResult Poll()
    {
        if (!_backend.TryGetStatus(out var snapshot, out _) || snapshot is null ||
            !_backend.TryListDevices(out var devices, out _, out _))
        {
            return new PollResult(null, [], []);
        }

        // Drain deduplicated codec-switch notifications from service.
        var notifications = new List<CodecSwitchNotification>();
        while (_backend.TryPollNotification(out var notif, out _) && notif is not null) notifications.Add(notif);
        return new PollResult(snapshot, devices, notifications);
    }

    private bool Apply(PollResult result, bool background = false)
    {
        if (result.Status is not { } snapshot)
        {
            bool changed = _serviceAvailable || _status is not null;
            _serviceAvailable = false;
            _status = null; // Never display stale live metrics when service is offline (DESIGN.md).
            _lastNotification = null;
            _hasUnsavedChanges = false;
            if (Devices.Count > 0) Devices.Clear();
            if (changed) NotifyAll();
            return false;
        }

        // Do not invalidate every WPF binding when only packet counters advance.
        bool sameDisplay = _status is { } old && old == snapshot with
        {
            SnapshotSeq = old.SnapshotSeq, UptimeMs = old.UptimeMs, TxSubmitted = old.TxSubmitted,
            TxCompleted = old.TxCompleted, TxFailed = old.TxFailed, TxCancelled = old.TxCancelled,
            TxDropped = old.TxDropped, PcmOverruns = old.PcmOverruns, PacerStallClamps = old.PacerStallClamps
        } && Devices.SequenceEqual(result.Devices);
        bool deviceChanged = !string.Equals(_selectedDeviceKey, snapshot.DeviceKey, StringComparison.Ordinal);
        _serviceAvailable = true;
        _status = snapshot;
        _selectedDeviceKey = snapshot.DeviceKey;

        if (sameDisplay && background && result.Notifications.Count == 0) return true;
        SyncDeviceList(result.Devices);

        // Cancel pending edits if target device changed while Settings was open (DESIGN.md).
        if (deviceChanged || !_hasUnsavedChanges)
        {
            SyncDraftFromSelectedDevice();
        }

        if (deviceChanged || snapshot.ActiveCodec == A2dpCodec.None) _lastNotification = null;
        RaiseNotifications(result.Notifications);

        NotifyAll();
        return true;
    }

    private void RaiseNotifications(List<CodecSwitchNotification> notifications)
    {
        foreach (var notif in notifications)
        {
            var dedupKey = (notif.SessionId, notif.PreviousCodec, notif.NewCodec);
            if (notif.PreviousCodec != A2dpCodec.None &&
                notif.NewCodec != A2dpCodec.None &&
                notif.PreviousCodec != notif.NewCodec &&
                _lastNotification != dedupKey)
            {
                _lastNotification = dedupKey;
                string title = $"{notif.DeviceName} switched from {FormatCodec(notif.PreviousCodec)} to {FormatCodec(notif.NewCodec)}";
                string body = string.IsNullOrWhiteSpace(notif.Reason)
                    ? "Active Bluetooth codec updated."
                    : notif.Reason;
                ToastRequested?.Invoke(new UiToastEvent(title, body));
            }
        }
    }

    public bool SelectDevice(string deviceKey)
    {
        if (string.IsNullOrWhiteSpace(deviceKey)) return false;
        if (deviceKey == _selectedDeviceKey) return true;
        // Cancel any unsaved codec edits when switching target device (DESIGN.md).
        _hasUnsavedChanges = false;
        _actionFeedback = string.Empty;
        if (!_backend.SelectDevice(deviceKey, out _))
        {
            Refresh();
            return false;
        }
        return Refresh();
    }

    public bool SetProfileImmediate(ListeningProfile profile)
    {
        if (!CanControlProfile) return false;
        if (!_backend.SetProfile(_selectedDeviceKey, profile, out _))
        {
            _actionFeedback = "Failed updating listening profile.";
            OnPropertyChanged(nameof(ActionFeedback));
            return false;
        }
        _actionFeedback = profile == ListeningProfile.LowLatency
            ? "Low latency profile applied."
            : "High quality profile applied.";
        return Refresh();
    }

    public bool ApplyCodecPreferences(bool renegotiateNow)
    {
        if (!CanEditCodecPrefs) return false;
        bool allowLdac = _draftCodec == CodecChoice.Ldac;
        byte sbcCm = _draftCodec == CodecChoice.SbcDualChannel
            ? A2dpMasks.SbcCmDual
            : (byte)(A2dpMasks.SbcCmJoint | A2dpMasks.SbcCmStereo);
        byte sbcBp = _draftCodec == CodecChoice.SbcDualChannel ? (byte)38 : (byte)53;
        uint sbcRate = _draftSampleRate == 44100 ? 44100u : 48000u;

        var req = new PreferencesUpdateRequest(
            DeviceKey: _selectedDeviceKey,
            AllowLdac: allowLdac,
            LdacQuality: _draftLdacQuality,
            LdacAbrMaxQuality: LdacQualityMode.Hq,
            EnableAbr: allowLdac && _draftAbrEnabled,
            LdacSampleFormat: PcmSampleFormat.F32Le,
            SbcCmMask: sbcCm,
            SbcMaxBitpool: sbcBp,
            RenegotiateNow: renegotiateNow,
            LdacPrefRate: _draftSampleRate,
            SbcPrefRate: sbcRate,
            IdleSuspendMs: 5000);

        if (!_backend.SetPreferences(req, out _))
        {
            _actionFeedback = "Failed saving codec preferences.";
            OnPropertyChanged(nameof(ActionFeedback));
            return false;
        }

        _hasUnsavedChanges = false;
        _actionFeedback = renegotiateNow
            ? "Codec preferences applied and reconnect requested."
            : "Codec preferences saved. Reconnect when ready.";
        return Refresh();
    }

    public bool ReconnectNow()
    {
        if (!CanReconnectNow) return false;
        if (_hasUnsavedChanges)
        {
            return ApplyCodecPreferences(renegotiateNow: true);
        }
        if (!_backend.Reconnect(_selectedDeviceKey, out _))
        {
            _actionFeedback = "Reconnect could not be started.";
            OnPropertyChanged(nameof(ActionFeedback));
            return false;
        }
        _actionFeedback = "Reconnect requested.";
        return Refresh();
    }

    public bool RollbackLastGood()
    {
        if (!CanRollbackLastGood) return false;
        _hasUnsavedChanges = false;
        if (!_backend.RollbackLastGood(_selectedDeviceKey, out _))
        {
            _actionFeedback = "No previous working configuration available.";
            OnPropertyChanged(nameof(ActionFeedback));
            return false;
        }
        _actionFeedback = "Restored last working codec configuration.";
        return Refresh();
    }

    public string GetRedactedDiagnosticsPreview()
    {
        if (_backend.TryGetDiagnostics(out var text, out _) && !string.IsNullOrWhiteSpace(text))
        {
            return text;
        }
        return "Windows Audio Control Diagnostics (Redacted)\nServiceStatus: Audio service unavailable\n";
    }

    private void SyncDeviceList(IReadOnlyList<DeviceEntry> incoming)
    {
        // Update in place where keys match so ListBox keyboard focus is preserved (DESIGN.md).
        if (Devices.Count == incoming.Count)
        {
            bool sameKeys = true;
            for (int i = 0; i < incoming.Count; i++)
            {
                if (Devices[i].DeviceKey != incoming[i].DeviceKey)
                {
                    sameKeys = false;
                    break;
                }
            }
            if (sameKeys)
            {
                for (int i = 0; i < incoming.Count; i++)
                {
                    if (Devices[i] != incoming[i]) Devices[i] = incoming[i];
                }
                return;
            }
        }

        Devices.Clear();
        foreach (var d in incoming) Devices.Add(d);
    }

    private void SyncDraftFromSelectedDevice()
    {
        var active = Devices.FirstOrDefault(d => d.DeviceKey == _selectedDeviceKey);
        if (active is null)
        {
            _hasUnsavedChanges = false;
            return;
        }
        _draftCodec = active.AllowLdac
            ? CodecChoice.Ldac
            : (active.SbcCmMask == A2dpMasks.SbcCmDual ? CodecChoice.SbcDualChannel : CodecChoice.Sbc);
        _draftAbrEnabled = active.EnableAbr;
        _draftLdacQuality = active.LdacQuality;
        _draftSampleRate = active.LdacPrefRate == 0 ? 48000u : active.LdacPrefRate;
        _hasUnsavedChanges = false;
    }

    private void MarkDirty()
    {
        _hasUnsavedChanges = true;
        OnPropertyChanged(nameof(HasUnsavedChanges));
    }

    private void NotifyAll()
    {
        OnPropertyChanged(string.Empty);
    }

    private void OnPropertyChanged([CallerMemberName] string? name = null)
    {
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
    }

    public static string FormatCodec(A2dpCodec codec) => codec switch
    {
        A2dpCodec.Ldac => "LDAC",
        A2dpCodec.Sbc => "SBC",
        _ => "Unknown",
    };

    public static string FormatRateKhz(uint rateHz) => rateHz switch
    {
        44100 => "44.1 kHz",
        48000 => "48 kHz",
        88200 => "88.2 kHz",
        96000 => "96 kHz",
        0 => "—",
        _ => $"{rateHz / 1000.0:0.#} kHz",
    };

    public static string FormatLdacQuality(int eqmid) => eqmid switch
    {
        0 => "HQ",
        1 => "SQ",
        2 => "MQ",
        _ => "Fixed",
    };
}
