using WindowsHiResBt.Core;

// Only the explicit live tests change Windows audio.
static class AudioTests
{
    static string TempFolder() => Directory.CreateTempSubdirectory("whbt-ui-test-").FullName;

    static (DemoAudio Audio, DemoServiceBackend Service, AudioViewModel View) Create(string folder, EqualizerApo? apo = null)
    {
        var audio = new DemoAudio();
        var service = new DemoServiceBackend();
        var codec = new MainViewModel(service);
        codec.Refresh();
        return (audio, service, new AudioViewModel(audio, codec, folder, () => apo ?? new EqualizerApo(null, _ => false)));
    }

    public static async Task Run(Action<bool, string> check)
    {
        string folder = TempFolder();
        try
        {
            await Devices(check, folder);
            await SeparateCalls(check, Path.Combine(folder, "calls"));
            foreach (bool half in new[] { false, true }) await HeadsetConnects(check, Path.Combine(folder, $"headset-{half}"), half);
            await Presets(check, folder);
            await Apps(check, folder);
            await Equalizer(check, folder);
            Files(check, folder);
            Codecs(check);
        }
        finally { Directory.Delete(folder, true); }
    }

    static void Codecs(Action<bool, string> check)
    {
        check(CodecReader.Name(0, 0, 0) == "SBC" && CodecReader.Name(2, 0, 0) == "AAC" && CodecReader.Name(255, 0x4F, 1) == "aptX", "codec names");
        check(CodecReader.Name(255, 0x4F, 2) is null && CodecReader.Name(1, 0, 0) is null, "no name for another codec");
        check(AudioDevices.BluetoothAddress(@"{1}.BTHENUM\{0000110B-0000-1000-8000-00805F9B34FB}_LOCALMFG&0000\9&1&0&001122AABBCC_C00000000") == 0x001122AABBCC,
            "address of a Bluetooth output");
        check(AudioDevices.BluetoothAddress(@"{1}.USB\VID_0000&PID_0000&MI_00\9&1&0&0000") == 0 && AudioDevices.BluetoothAddress("") == 0, "no address for another output");
        new CodecReader(() => { }).Dispose(); // Works with and without the session.
    }

    static async Task Devices(Action<bool, string> check, string folder)
    {
        var (audio, service, vm) = Create(folder);
        await vm.RefreshAsync();
        check(vm.Output.Title == "EDIFIER WH950NB" && vm.Input.Title == "HyperX QuadCast S" && vm.Calls.Title == "Same as output", "current devices");
        check(vm is { Status: "Playing", StripLdac: true } && vm.StripText.Length > 0 && vm.StripRate == " · 48 kHz" && vm.CodecText == "LDAC · Codec add-on", "LDAC from the add-on");
        check(vm.TrayTooltip == "EDIFIER WH950NB · LDAC · 64%", $"tray tooltip '{vm.TrayTooltip}'");
        check(vm.Outputs[^1] is { Title: "Galaxy Buds3 FE", Connected: false, Detail: "Bluetooth · Not connected" }, "paired headset that is not connected");

        var speakers = vm.Outputs.First(o => o.Title == "Speakers");
        check(await vm.Select(speakers) && await vm.Select(speakers), "the tray menu gets the result");
        check(vm.Output == speakers && speakers.IsCurrent && vm.Message == "Output: Speakers", "switch the output");
        check(vm.State.CallOutput == DemoAudio.Speakers && vm.Calls.Title == "Same as output", "calls follow the output");
        check(vm is { StripWord: "", StripText: "Built-in", CodecText: "Not used", StripLdac: false } && vm.Volume == 40, "no codec for a wired output");

        await vm.SelectCalls(vm.CallOutputs.First(o => o.Id == DemoAudio.Headset));
        await vm.Select(vm.Outputs.First(o => o.Id == DemoAudio.Monitor));
        check(vm.Calls.Id == DemoAudio.Headset && vm.State.Output == DemoAudio.Monitor, "a separate device for calls stays");
        await vm.SelectCalls(vm.CallOutputs[0]);
        check(vm.State.CallOutput == DemoAudio.Monitor && vm.State.CallInput == vm.State.Input, "calls back to the same devices");

        audio.FailOn = DemoAudio.Cable;
        check(!await vm.Select(vm.Outputs.First(o => o.Id == DemoAudio.Cable)), "the tray menu gets a failure");
        check(vm.Message == "Windows did not switch the output. Still using Monitor." && vm.MessageActions.Count == 2, "refused output");
        await vm.Select(vm.Outputs.First(o => o.Id == DemoAudio.Buds));
        check(vm.Message == "Galaxy Buds3 FE is not connected." && vm.Output.Title == "Monitor", "output that is not connected");

        await vm.Select(vm.Outputs.First(o => o.Id == DemoAudio.Headset));
        await vm.Select(vm.Inputs.First(i => i.Id == DemoAudio.HeadsetMic));
        check(vm.Message.StartsWith("Using this headset's mic lowers music quality"), "warning for the headset microphone");
        audio.Record(DemoAudio.HeadsetMic);
        await vm.RefreshAsync();
        check(vm is { Status: "Call quality", StripWord: "Hands-free", StripLdac: false }, "call quality while the headset microphone is in use");
        audio.Record(null);
        audio.Connect(DemoAudio.Headset, false);
        await vm.RefreshAsync();
        check(vm.Message == "EDIFIER WH950NB disconnected. Now using Speakers.", $"disconnected output: '{vm.Message}'");

        vm.Volume = 31;
        vm.Volume = 32;
        await WaitFor(() => audio.GetVolume(DemoAudio.Speakers) == 32);
        check(audio.GetVolume(DemoAudio.Speakers) == 32, "volume");
        await vm.ToggleMute();
        check(vm.Muted && vm.TrayTooltip == "Speakers · Muted", "mute");

        service.ApplyScenario(DemoScenario.ServiceUnavailable);
        vm.Codec.Refresh();
        audio.Connect(DemoAudio.Headset, true);
        await vm.RefreshAsync();
        await vm.Select(vm.Outputs.First(o => o.Id == DemoAudio.Headset));
        check(vm is { StripText: "Codec unknown", CodecText: "Unknown" }, "unknown codec without the add-on");
        audio.Apply(DemoScenario.ConnectedIdle);
        audio.Connect(DemoAudio.Buds, true);
        await vm.RefreshAsync();
        await vm.Select(vm.Outputs.First(o => o.Id == DemoAudio.Buds));
        check(vm is { Status: "Ready", StripWord: "AAC", StripText: "Bluetooth stereo", CodecText: "AAC" }, $"codec from Windows before audio plays: '{vm.CodecText}'");
        await vm.Select(vm.Outputs.First(o => o.Id == DemoAudio.Headset));
        string text = vm.GetDiagnostics("1.2.3");
        check(text.Contains("Output: Bluetooth") && !text.Contains("WH950NB") && !text.Contains("HyperX"), "no device names in diagnostics");
    }

    static async Task SeparateCalls(Action<bool, string> check, string folder)
    {
        var (audio, _, vm) = Create(folder);
        audio.SetDefault(DemoAudio.Cable, true);
        audio.SetDefault(DemoAudio.Microphone, true);
        await vm.RefreshAsync();
        await vm.Select(vm.Outputs.First(d => d.Id == DemoAudio.Cable));
        await vm.Select(vm.Inputs.First(d => d.Id == DemoAudio.Microphone));
        await vm.RefreshAsync();
        check(vm.Calls.Id == DemoAudio.Cable, "overlap does not select Same as output");
        await vm.Select(vm.Outputs.First(d => d.Id == DemoAudio.Headset));
        await vm.Select(vm.Inputs.First(d => d.Id == DemoAudio.UsbMic));
        check(vm.State.CallOutput == DemoAudio.Cable, "round trip keeps the separate call speaker");
        check(vm.State.CallInput == DemoAudio.Microphone, "round trip keeps the separate call mic");

        audio.SetDefault(DemoAudio.Cable, true);
        audio.SetDefault(DemoAudio.Microphone, true);
        await vm.RefreshAsync();
        audio.SetDefault(DemoAudio.Cable, false);
        audio.SetDefault(DemoAudio.Microphone, false);
        await vm.RefreshAsync();
        var (next, _, fresh) = Create(folder);
        next.SetDefault(DemoAudio.Cable, false);
        next.SetDefault(DemoAudio.Cable, true);
        next.SetDefault(DemoAudio.Microphone, false);
        next.SetDefault(DemoAudio.Microphone, true);
        await fresh.RefreshAsync();
        check(fresh.Calls.Id == DemoAudio.Cable, "restart during overlap keeps the separate call speaker");
        var move = new PresetItem(new Preset("Move") { Output = new(DemoAudio.Speakers, "Speakers"), Input = new(DemoAudio.UsbMic, "USB") });
        check(await fresh.Apply(move) && fresh.State is { CallOutput: DemoAudio.Cable, CallInput: DemoAudio.Microphone },
            "preset without Calls preserves both separate devices");
        fresh.MessageActions[0].Run();
        await WaitFor(() => fresh.Message.StartsWith("Your"));
        check(fresh.Calls.Id == DemoAudio.Cable, "Undo restores the separate choice during overlap");
        var linked = new PresetItem(move.Preset with { Calls = DeviceRef.Same });
        check(await fresh.Apply(linked) && fresh.Calls.Id == "" && fresh.State.CallInput == DemoAudio.UsbMic,
            "preset can explicitly link both call devices");
        fresh.MessageActions[0].Run();
        await WaitFor(() => fresh.Message.StartsWith("Your"));
        check(fresh.Calls.Id == DemoAudio.Cable && await fresh.Apply(move) && fresh.State.CallInput == DemoAudio.Microphone,
            "Undo restores both separate choices after linking");
        fresh.MessageActions[0].Run();
        await WaitFor(() => fresh.Message.StartsWith("Your"));
        await fresh.SelectCalls(fresh.CallOutputs[0]);
        check(await fresh.Apply(move) && fresh.State is { CallOutput: DemoAudio.Speakers, CallInput: DemoAudio.UsbMic },
            "explicit Same as output resumes following for both roles");
        await fresh.SelectCalls(fresh.CallOutputs.First(d => d.Id == DemoAudio.Speakers));
        await fresh.Select(fresh.Outputs.First(d => d.Id == DemoAudio.Monitor));
        check(fresh.State.CallOutput == DemoAudio.Speakers, "choosing the current output explicitly keeps it for calls");

        next.SetDefault(DemoAudio.Monitor, true);
        next.SetDefault(DemoAudio.Microphone, true);
        await fresh.RefreshAsync();
        fresh.Edit(fresh.Presets[0]);
        fresh.UseCurrentSetup();
        check(fresh.Presets[0].Preset is { Calls.Id: "same", CallMic.Id: DemoAudio.Microphone }, "capture a linked call speaker and a separate call mic");
        await fresh.SelectCalls(fresh.CallOutputs[0]);
        check(fresh.State.CallInput == DemoAudio.UsbMic && await fresh.Apply(fresh.Presets[0]) &&
            fresh.State is { CallOutput: DemoAudio.Monitor, CallInput: DemoAudio.Microphone }, "a preset brings back the separate call mic");
        await fresh.Select(fresh.Inputs.First(d => d.Id == DemoAudio.HeadsetMic));
        check(fresh.State.CallInput == DemoAudio.Microphone, "the call mic of a preset stays separate");
        check(await fresh.Apply(new(new("Mic") { CallMic = DeviceRef.SameInput })) && fresh.State is { CallInput: DemoAudio.HeadsetMic, CallOutput: DemoAudio.Monitor },
            "a preset can link only the call mic");
        next.Connect(DemoAudio.Microphone, false);
        await fresh.RefreshAsync();
        check(!await fresh.Apply(fresh.Presets[0]) && fresh.Message.Contains("which is not connected") && fresh.State.CallInput == DemoAudio.HeadsetMic,
            "a missing call mic stops the preset");
    }

    // Windows moves the output and both call devices to a headset that connects, and back when it disconnects.
    // With "half", the app also reads the state between these steps.
    static async Task HeadsetConnects(Action<bool, string> check, string folder, bool half)
    {
        string when = half ? " (read between the steps)" : "";
        async Task Connect(DemoAudio audio, AudioViewModel vm)
        {
            audio.Connect(DemoAudio.Headset, true);
            audio.SetDefault(DemoAudio.Headset, false);
            if (half) await vm.RefreshAsync();
            audio.SetDefault(DemoAudio.Headset, true);
            audio.Connect(DemoAudio.HeadsetMic, true);
            if (half) await vm.RefreshAsync();
            audio.SetDefault(DemoAudio.HeadsetMic, true);
            await vm.RefreshAsync();
            await vm.RefreshAsync();
        }
        async Task Disconnect(DemoAudio audio, AudioViewModel vm, string callOutput, string callInput)
        {
            audio.Connect(DemoAudio.Headset, false);
            audio.SetDefault(callOutput, true);
            await vm.RefreshAsync();
            audio.Connect(DemoAudio.HeadsetMic, false);
            audio.SetDefault(callInput, true);
            await vm.RefreshAsync();
        }

        var (audio, _, vm) = Create(Path.Combine(folder, "separate"));
        await Disconnect(audio, vm, DemoAudio.Cable, DemoAudio.Microphone);
        await Connect(audio, vm);
        check(vm.Calls is { Id: DemoAudio.Headset, IsCurrent: true }, "separate calls on a headset that connects are not Same as output" + when);
        await vm.Select(vm.Outputs.First(d => d.Id == DemoAudio.Speakers));
        check(vm.State is { Output: DemoAudio.Speakers, CallOutput: DemoAudio.Headset }, "a new output does not move separate calls" + when);
        await vm.Select(vm.Outputs.First(d => d.Id == DemoAudio.Headset));
        await Disconnect(audio, vm, DemoAudio.Cable, DemoAudio.Microphone);
        check(vm.Message == "EDIFIER WH950NB disconnected. Now using Speakers.", $"the call mic that follows keeps the message{when}: '{vm.Message}'");
        await vm.Select(vm.Outputs.First(d => d.Id == DemoAudio.Monitor));
        await vm.Select(vm.Inputs.First(d => d.Id == DemoAudio.Microphone));
        await vm.Select(vm.Inputs.First(d => d.Id == DemoAudio.UsbMic));
        check(vm.State is { CallOutput: DemoAudio.Cable, CallInput: DemoAudio.Microphone }, "separate calls stay after the headset disconnects" + when);

        (audio, _, vm) = Create(Path.Combine(folder, "same"));
        await Disconnect(audio, vm, DemoAudio.Speakers, DemoAudio.UsbMic);
        await Connect(audio, vm);
        check(vm.Calls.Id == "", "Same as output stays when a headset connects" + when);
        await vm.Select(vm.Outputs.First(d => d.Id == DemoAudio.Speakers));
        check(vm.State.CallOutput == DemoAudio.Speakers, "Same as output still follows with a headset" + when);
        await vm.Select(vm.Outputs.First(d => d.Id == DemoAudio.Headset));
        await Disconnect(audio, vm, DemoAudio.Speakers, DemoAudio.UsbMic);
        await vm.Select(vm.Outputs.First(d => d.Id == DemoAudio.Monitor));
        await vm.Select(vm.Inputs.First(d => d.Id == DemoAudio.Microphone));
        check(vm.State is { CallOutput: DemoAudio.Monitor, CallInput: DemoAudio.Microphone }, "Same as output follows after the headset disconnects" + when);
    }

    static async Task Presets(Action<bool, string> check, string folder)
    {
        var (audio, _, vm) = Create(folder);
        await vm.RefreshAsync();
        string? opened = null;
        vm.OpenRequested += page => opened = page;
        check(vm.Presets.Select(p => p.Name).SequenceEqual(["Game", "Discord", "Zoom", "OBS", "Music"]) && vm.Presets.All(p => p.Preset.IsEmpty), "five empty presets");
        var zoom = vm.Presets[2];
        check(!await vm.Apply(zoom) && opened == "presets" && vm.Edited == zoom, "an empty preset opens the editor");

        Choose(vm, "Output", "Speakers");
        Choose(vm, "Input", "Microphone Array");
        check(vm.Rows.First(r => r.Label == "Call mic").Current.IsUnset, "the call mic can stay as it is");
        Choose(vm, "Calls", "Same as output");
        check(vm.Rows.First(r => r.Label == "Call mic") is { Current.Title: "Same as input" } mic && mic.Choices.All(c => !c.IsUnset), "the editor shows that Same as output moves the call mic");
        Choose(vm, "Volume", "55%");
        Choose(vm, "Mic volume", "35%");
        Choose(vm, "Microphone", "Muted");
        check(await vm.Apply(zoom) && zoom.IsApplied && vm.Message == "Zoom applied", "apply a preset");
        check(vm.State is { Output: DemoAudio.Speakers, CallOutput: DemoAudio.Speakers, Input: DemoAudio.Microphone, CallInput: DemoAudio.Microphone, Volume: 55, InputVolume: 35, InputMuted: true },
            "all parts of the preset");
        vm.MessageActions[0].Run();
        await WaitFor(() => vm.Message.StartsWith("Your"));
        check(vm.State is { Output: DemoAudio.Headset, CallOutput: DemoAudio.Headset, Input: DemoAudio.UsbMic, Volume: 64 } && audio.GetVolume(DemoAudio.Speakers) == 40 &&
            audio.GetVolume(DemoAudio.Microphone) == 80 &&
            audio.GetMuted(DemoAudio.Microphone) == false, "undo");

        audio.FailOn = DemoAudio.Microphone;
        check(!await vm.Apply(zoom) && vm.Message == "\"Zoom\" was not applied. Your previous setup is back.", "a preset that fails");
        check(vm.State is { Output: DemoAudio.Headset, CallOutput: DemoAudio.Headset, Input: DemoAudio.UsbMic }, "rollback after a failure");
        check(vm.GetDiagnostics("1").Contains("Preset stopped at: input"), "the step that failed is in diagnostics");
        audio.FailOn = null;

        var music = vm.Presets[4];
        vm.Edit(music);
        vm.UseCurrentSetup();
        check(music.Preset is { Output.Id: DemoAudio.Headset, Volume: 64, MicVolume: 80, MicMuted: false, Equalizer: null, Calls.Id: "same", CallMic.Name: "Same as input" }, "use the current setup");
        audio.Connect(DemoAudio.Headset, false);
        await vm.RefreshAsync();
        check(!await vm.Apply(music) && vm.Message == "\"Music\" needs EDIFIER WH950NB, which is not connected. Nothing was changed.", "missing device");
        check(vm.State.Output == DemoAudio.Speakers && vm.State.Input == DemoAudio.UsbMic, "nothing changed");

        vm.Rename("Concert");
        vm.Rename("");
        check(music.Name == "Concert", "rename");
        vm.AddPreset();
        check(vm.Edited?.Name == "New preset", "new preset");
        vm.DeleteEdited();
        vm.DeleteEdited();
        vm.MessageActions[0].Run();
        var (_, _, again) = Create(folder);
        check(again.Presets.Select(p => p.Name).SequenceEqual(["Game", "Discord", "Zoom", "OBS", "Concert"]) && again.Presets[2].Preset == zoom.Preset, "presets after a restart");
    }

    static async Task Apps(Action<bool, string> check, string folder)
    {
        var (audio, _, vm) = Create(folder);
        await vm.RefreshAsync();
        check(vm.Apps.Select(a => a.Name).SequenceEqual(["Discord", "Google Chrome", "OBS Studio", "Spotify", "System sounds"]) && !vm.Apps[^1].CanChooseOutput, "apps in order");
        check(vm.Apps[0].OutputTitle == "Speakers" && vm.Apps[1].OutputTitle == "Default output", "output of an app");
        await vm.SelectAppOutput(vm.Apps[1], DemoAudio.Monitor);
        check(vm.Apps[1].OutputTitle == "Monitor" && vm.Message == "Google Chrome: Monitor", "own output for an app");
        vm.Apps[1].Volume = 30;
        await WaitFor(() => audio.Read().Sessions.Any(s => s.Volume == 30));
        await vm.ToggleAppMute(vm.Apps[1]);
        check(vm.Apps[1] is { Muted: true, Volume: 30 }, "volume and mute of an app");
        await vm.ResetApps();
        check(vm.State.Sessions.All(s => s is { Volume: 100, Muted: false } && string.IsNullOrEmpty(s.Rule)), "reset the apps");
    }

    static async Task Equalizer(Action<bool, string> check, string folder)
    {
        EqBand bass = new(EqType.Peak, 1000, 6, 1), shelf = new(EqType.LowShelf, 100, -5, .7);
        check(Math.Abs(EqResponse.Gain([bass], 1000) - 6) < .01 && Math.Abs(EqResponse.Gain([bass], 20)) < .1, "peak response");
        check(Math.Abs(EqResponse.Gain([shelf], 20) + 5) < .4 && Math.Abs(EqResponse.Gain([shelf], 10000)) < .1, "shelf response");
        check(EqResponse.Preamp([bass]) is <= -5.9 and >= -6.1 && EqResponse.Preamp([shelf]) == 0, "preamp prevents clipping");
        string text = EqualizerApo.Text([(DemoAudio.Headset, [bass, shelf]), ("not a device", [bass])]);
        check(text.Contains("Device: {11111111-0000-0000-0000-000000000001}\r\n") && text.Contains("Filter 1: ON PK Fc 1000 Hz Gain 6.0 dB Q 1.00\r\n") &&
            text.Contains("Filter 2: ON LSC Fc 100 Hz Gain -5.0 dB Q 0.70\r\n") && !text.Contains("not a device") && text.EndsWith("Device: all\r\n"), $"Equalizer APO text: {text}");

        string config = Path.Combine(folder, "apo");
        Directory.CreateDirectory(config);
        File.WriteAllText(Path.Combine(config, "config.txt"), "Preamp: -3 dB");
        var apo = new EqualizerApo(config, id => id == DemoAudio.Headset);
        var (_, _, vm) = Create(folder, apo);
        await vm.RefreshAsync();
        var eq = vm.Equalizer;
        check(eq is { Installed: true, NeedsConsent: true, On: false } && !File.Exists(apo.OwnPath), "no files before the user agrees");
        check(eq.SetUp() && eq.On && File.ReadAllText(Path.Combine(config, "config.txt")) == "Preamp: -3 dB\r\nInclude: WindowsAudioControl.txt\r\n" &&
            Directory.GetFiles(config, "*.bak").Length == 1, "one line in config.txt and a backup");
        check(eq.SetUp() && File.ReadLines(Path.Combine(config, "config.txt")).Count() == 2, "the line is added once");
        check(eq.Choose(DemoAudio.Headset, "Warm") && vm.OutputProfile == "Warm" && File.ReadAllText(apo.OwnPath).Contains("Fc 90 Hz Gain 4.0 dB"), "profile of an output");
        eq.Bands[0].Gain = 40;
        eq.Bands[0].Frequency = double.NaN;
        eq.Flush();
        check(eq.Bands[0] is { Gain: 12, Frequency: 90 } && File.ReadAllText(apo.OwnPath).Contains("Fc 90 Hz Gain 12.0 dB"), "band limits");
        vm.TurnEqualizer(false);
        check(!eq.On && !File.ReadAllText(apo.OwnPath).Contains("Filter"), "bypass");
        vm.TurnEqualizer(true);
        check(eq.On && File.ReadAllText(apo.OwnPath).Contains("Filter"), "equalizer on again");
        eq.Output = vm.Outputs.First(o => o.Id == DemoAudio.Speakers);
        check(eq is { ShowNotActive: true, Profile: "Flat" }, "output without Equalizer APO");

        var game = vm.Presets[0];
        vm.Edit(game);
        Choose(vm, "Equalizer", "Footsteps");
        check(await vm.Apply(game) && vm.OutputProfile == "Footsteps" && game.IsApplied, "equalizer profile in a preset");
        eq.Output = vm.Output;
        eq.Selected = 2;
        var band = eq.Band;
        vm.ChooseProfile(vm.Output, "Flat");
        check(vm.OutputProfile == "Flat" && !game.IsApplied, "another profile ends the preset");
        check(eq.Band == band && band is { Number: 3, Gain: 0 }, "the selected band stays after a profile change");
        vm.MessageActions[0].Run();
        await WaitFor(() => vm.OutputProfile == "Warm");
        check(vm.OutputProfile == "Warm", "undo of the equalizer profile");
    }

    static void Files(Action<bool, string> check, string folder)
    {
        string path = Path.Combine(folder, "presets.json");
        foreach (string bad in new[] { "{", "null", """{"version":2,"presets":[]}""", """{"version":1,"presets":[{"name":""}]}""", """{"version":1,"presets":[null]}""",
            """{"version":1,"presets":[{"name":"A","volume":101}]}""", """{"version":1,"presets":[{"name":"A","micVolume":-1}]}""", """{"version":1,"presets":[{"name":"A","callMic":{"id":""}}]}""", """{"version":1,"presets":[{"name":"A","output":{"name":"B"}}]}""" })
        {
            File.WriteAllText(path, bad);
            var store = PresetFile.In(folder);
            check(store.Load() is null && store.Damaged && File.ReadAllText(path) == bad, $"reject {bad}");
        }
        var file = PresetFile.In(folder);
        file.Load();
        check(file.Save(new PresetFile(1, [new Preset("A")])) && Directory.GetFiles(folder, "presets.json.*.invalid").Length == 1 && file.Load()?.Presets.Count == 1,
            "keep a copy of the file that is not valid");
        File.WriteAllText(Path.Combine(folder, "equalizer.json"), """{"version":1,"on":true,"profiles":[{"name":"A","bands":[{"type":"Peak","frequency":1,"gain":0,"q":1}]}],"outputs":{}}""");
        check(EqFile.In(folder).Load() is null, "reject an equalizer band out of range");
    }

    /// <summary>
    /// Changes the real Windows default devices for a moment and puts them back: --live-audio.
    /// Use it in a virtual machine first (ROADMAP.md M1).
    /// </summary>
    public static void LiveSwitch(Action<bool, string> check)
    {
        using var audio = new WindowsAudio();
        var start = audio.Read();
        static string[] Defaults(AudioState state) => [state.Output, state.Input, state.CallOutput, state.CallInput];
        string[] initial = Defaults(start);
        string[] names = ["output", "input", "call output", "call input"];
        string[] alternate = new string[4];
        for (int i = 0; i < initial.Length; i++)
        {
            var ids = start.Devices.Where(d => d.Active && d.IsInput == (i % 2 == 1)).Select(d => d.Id).Distinct().ToArray();
            if (ids.Length < 2 || !ids.Contains(initial[i]))
            {
                check(false, $"live {names[i]} needs two active endpoints and an active default (found {ids.Length})");
                return;
            }
            alternate[i] = ids.First(id => id != initial[i]);
        }
        if (!audio.ConsoleMatches(start))
        {
            check(false, "Console and multimedia defaults differ. Switching would overwrite the console setting.");
            return;
        }

        int changes = 0;
        audio.Changed += () => Interlocked.Increment(ref changes);
        try
        {
            for (int i = 0; i < initial.Length; i++)
            {
                for (int round = 1; round <= 20; round++)
                {
                    foreach (string id in new[] { alternate[i], initial[i] })
                    {
                        string step = $"{names[i]} round {round} {(id == initial[i] ? "return" : "switch")}";
                        if (!audio.SetDefault(id, i >= 2, out string error))
                        {
                            check(false, $"{step}: {error}");
                            return;
                        }
                        var now = audio.Read();
                        string[] expected = [.. initial];
                        expected[i] = id;
                        bool match = Defaults(now).SequenceEqual(expected) && audio.ConsoleMatches(now);
                        check(match, $"{step}: default role mismatch");
                        if (!match) return;
                    }
                }
                Console.WriteLine($"{names[i]}: 20 round trips verified");
            }
        }
        finally
        {
            for (int i = 0; i < initial.Length; i++)
            {
                try
                {
                    bool ok = audio.SetDefault(initial[i], i >= 2, out string error);
                    check(ok, $"restore {names[i]}: {error}");
                }
                catch (Exception ex)
                {
                    check(false, $"restore {names[i]}: HRESULT 0x{ex.HResult:X8}");
                }
            }
            var end = audio.Read();
            check(Defaults(end).SequenceEqual(initial) && audio.ConsoleMatches(end), "live switch: first setup is back");
        }
        check(changes > 0, "live switch: Windows sent notifications");
    }

    // The meter belongs to the endpoint. Require the target app to be its only active source.
    public static void LivePlayback(string exe, Action<bool, string> check)
    {
        using var audio = new WindowsAudio();
        var start = audio.Read();
        var other = start.Devices.FirstOrDefault(d => d.Active && !d.IsInput && d.Id != start.Output);
        if (other is null || start.Device(start.Output) is not { Active: true } || !audio.ConsoleMatches(start))
        {
            check(false, "Playback needs two active outputs and matching console and multimedia defaults");
            return;
        }

        bool Observe(string id, string step)
        {
            int consecutive = 0;
            var timer = System.Diagnostics.Stopwatch.StartNew();
            string detail = "";
            do
            {
                var now = audio.Read();
                var playing = now.Sessions.Where(s => s.Playing).ToArray();
                bool Target(AudioSession s) => Path.GetFileName(s.App.Path).Equals(exe, StringComparison.OrdinalIgnoreCase);
                var target = playing.Where(Target).ToArray();
                bool routed = target.Length > 0 && target.All(s => s.Device == id && s.Rule == "" && !s.Muted);
                bool isolated = !playing.Any(s => s.Device == id && !Target(s));
                double peak = audio.ReadLevel(id);
                bool defaults = now.Output == id && now.Input == start.Input && now.CallOutput == start.CallOutput &&
                    now.CallInput == start.CallInput && audio.ConsoleMatches(now);
                detail = $"{step}: defaults={defaults}, sessions={target.Length}, routed={routed}, isolated={isolated}, peak={peak:F5}";
                consecutive = defaults && routed && isolated && peak > 0.0001 ? consecutive + 1 : 0;
                if (consecutive == 3)
                {
                    Console.WriteLine(detail);
                    return true;
                }
                Thread.Sleep(100);
            } while (timer.ElapsedMilliseconds < 5000);
            Console.Error.WriteLine(detail);
            return false;
        }

        if (!Observe(start.Output, "initial"))
        {
            check(false, "Play a continuous signal on the default output without an app override");
            return;
        }
        try
        {
            bool changed = audio.SetDefault(other.Id, false, out string error);
            check(changed && Observe(other.Id, "switch"), $"Playback did not follow the new default. {error}");
        }
        finally
        {
            bool restored = audio.SetDefault(start.Output, false, out string error);
            check(restored, $"Restore original output: {error}");
            if (restored) check(Observe(start.Output, "return"), "Playback or defaults did not return");
        }
    }

    static void Choose(AudioViewModel vm, string row, string title)
    {
        var part = vm.Rows.First(r => r.Label == row);
        part.Choose(part.Choices.First(c => c.Title == title));
    }

    static async Task WaitFor(Func<bool> done)
    {
        for (int i = 0; i < 100 && !done(); i++) await Task.Delay(20);
    }
}
