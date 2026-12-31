using System.Runtime.InteropServices;

namespace WindowsHiResBt.Core;

/// <summary>
/// The only file with undocumented Windows interfaces (ARCHITECTURE.md). A Windows update can change them.
/// S_OK is not proof of a change: the caller must read the state again.
/// </summary>
internal static class UnofficialAudio
{
    public static bool SetDefaultDevice(string id, int role)
    {
        try { return ((IPolicyConfig)new PolicyConfigClient()).SetDefaultEndpoint(id, role) == 0; }
        catch (Exception ex) when (ex is COMException or InvalidCastException) { return false; }
    }

    // Empty: the app uses the default output. Null: Windows does not support the setting.
    public static string? GetAppOutput(uint pid)
    {
        if (AppConfig.Value is not { } config || config.GetPersistedDefaultAudioEndpoint(pid, CoreAudio.Render, 1, out IntPtr text) != 0) return null;
        string path = Marshal.PtrToStringUni(WindowsGetStringRawBuffer(text, out int length), length);
        WindowsDeleteString(text);
        // \\?\SWD#MMDEVAPI#{device ID}#{interface class}
        return path.StartsWith(Prefix, StringComparison.OrdinalIgnoreCase) && path.LastIndexOf('#') is var end && end > Prefix.Length
            ? path[Prefix.Length..end] : "";
    }

    public static bool SetAppOutput(uint pid, string id)
    {
        if (AppConfig.Value is not { } config) return false;
        IntPtr text = IntPtr.Zero; // An empty string removes the rule.
        string path = id.Length > 0 ? $"{Prefix}{id}{RenderSuffix}" : "";
        if (path.Length > 0 && WindowsCreateString(path, path.Length, out text) != 0) return false;
        try
        {
            return config.SetPersistedDefaultAudioEndpoint(pid, CoreAudio.Render, 0, text) == 0 &&
                config.SetPersistedDefaultAudioEndpoint(pid, CoreAudio.Render, 1, text) == 0;
        }
        finally { WindowsDeleteString(text); }
    }

    private const string Prefix = @"\\?\SWD#MMDEVAPI#";
    private const string RenderSuffix = "#{e6327cad-dcec-4949-ae8a-991e976a79d2}";

    private static readonly Lazy<IAudioPolicyConfig?> AppConfig = new(() =>
    {
        const string name = "Windows.Media.Internal.AudioPolicyConfig";
        if (WindowsCreateString(name, name.Length, out IntPtr text) != 0) return null;
        try
        {
            Guid id = typeof(IAudioPolicyConfig).GUID;
            return RoGetActivationFactory(text, ref id, out object? factory) == 0 ? factory as IAudioPolicyConfig : null;
        }
        catch (Exception ex) when (ex is COMException or InvalidCastException) { return null; }
        finally { WindowsDeleteString(text); }
    });

    [ComImport, Guid("870AF99C-171D-4F9E-AF0D-E63DF40C2BC9")] private class PolicyConfigClient;

    [ComImport, Guid("F8679F50-850A-41CF-9C72-430F290290C8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IPolicyConfig
    {
        void GetMixFormat();
        void GetDeviceFormat();
        void ResetDeviceFormat();
        void SetDeviceFormat();
        void GetProcessingPeriod();
        void SetProcessingPeriod();
        void GetShareMode();
        void SetShareMode();
        void GetPropertyValue();
        void SetPropertyValue();
        [PreserveSig] int SetDefaultEndpoint([MarshalAs(UnmanagedType.LPWStr)] string id, int role);
    }

    // .NET cannot marshal IInspectable or HSTRING, so the first three methods and the strings are declared here.
    [ComImport, Guid("AB3D4648-E242-459F-B02F-541C70306324"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IAudioPolicyConfig
    {
        void GetIids();
        void GetRuntimeClassName();
        void GetTrustLevel();
        void AddContextVolumeChange();
        void RemoveContextVolumeChange();
        void AddRingerVibrateStateChange();
        void RemoveRingerVibrateStateChange();
        void SetVolumeGroupGain();
        void GetVolumeGroupGain();
        void GetActiveVolumeGroup();
        void GetVolumeGroups();
        void GetCurrentVolumeContext();
        void SetVolumeGroupMute();
        void GetVolumeGroupMute();
        void SetRingerVibrateState();
        void GetRingerVibrateState();
        void SetPreferredChatApplication();
        void ResetPreferredChatApplication();
        void GetPreferredChatApplication();
        void GetCurrentChatApplications();
        void AddChatContextChange();
        void RemoveChatContextChange();
        [PreserveSig] int SetPersistedDefaultAudioEndpoint(uint pid, int flow, int role, IntPtr device);
        [PreserveSig] int GetPersistedDefaultAudioEndpoint(uint pid, int flow, int role, out IntPtr device);
    }

    [DllImport("combase.dll")]
    private static extern int RoGetActivationFactory(IntPtr name, ref Guid id, [MarshalAs(UnmanagedType.IUnknown)] out object? factory);
    [DllImport("combase.dll", CharSet = CharSet.Unicode)]
    private static extern int WindowsCreateString(string text, int length, out IntPtr result);
    [DllImport("combase.dll")] private static extern int WindowsDeleteString(IntPtr text);
    [DllImport("combase.dll")] private static extern IntPtr WindowsGetStringRawBuffer(IntPtr text, out int length);
}
