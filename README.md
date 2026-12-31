# Windows Audio Control

A tray app for Windows 11 x64 that puts your audio settings in one place. The goal is to change the output and input quickly, save them as presets for games, Discord, Zoom, OBS and music, and give each output its own equalizer. Setup always needs administrator rights. After installation, the main app will run as a standard user and will need no driver and no service.

> [!WARNING]
> **The project changed direction on 31 December 2026.** It was a Bluetooth LDAC driver named Windows Hi-res BT. The code of the new features is ready, but it passed only tests with simulated audio. It has not changed an audio device on a real Windows computer yet.

## Features

| You want to | What the app does | Planned release |
|---|---|---|
| Change the output or microphone quickly | Select the device in the tray. The app shows the result that it reads back from Windows | 0.2.0 |
| Prevent calls on the wrong device | Show the separate Windows default for calls, and let you change it | 0.2.0 |
| Prepare for a game, a call or a recording with one click | Presets for Game, Discord, Zoom, OBS and Music, with Undo | 0.3.0 |
| Set the volume or device of one app | Volume, mute and device for each app that plays sound | 0.4.0 |
| Correct the sound of each headphone or speaker | Parametric equalizer for each output. It needs [Equalizer APO](https://sourceforge.net/projects/equalizerapo/), a separate free program | 0.5.0 |
| Use LDAC or a tuned SBC on Bluetooth headphones | Optional add-on for test computers. Development is on hold | – |

**Not planned:** separate Game and Chat channels with ChatMix, a virtual microphone, and noise suppression. These need a driver or an audio component with a Microsoft signature.

See [ROADMAP.md](ROADMAP.md) for the phases and their acceptance criteria.

## Status

31 December 2026. The last test build is 0.1.9. There is no release with the new features yet.

| Part | State |
|---|---|
| Output and input switching, presets, app volume, equalizer | In the code. Tested only with simulated audio. The equalizer was not tested with the real Equalizer APO |
| Tray app and settings | Work in Simulation mode, and show the real devices of Windows |
| Codec of a Bluetooth headset without the add-on | Planned. The app shows `Codec unknown` |
| Installer | Install, upgrade, repair and uninstall passed in a Windows 11 VM with 0.1.8. The upgrade to 0.1.9, which has the new name, passed only the sandbox test |
| Downloads | No binary release yet. Build it from source |

### Bluetooth codec add-on

| Part | State |
|---|---|
| SBC on real headphones | Streamed to Galaxy Buds3 FE in a VM. Checked with packet counters, not by ear |
| LDAC | Encoder, negotiation and adaptive bitrate pass offline tests. Not tested on real headphones |
| Kernel driver | Not signed by Microsoft. Windows blocks it because of the [Windows Driver Policy](https://support.microsoft.com/en-us/windows/hardware/drivers/the-windows-driver-policy) |

Do not turn off Secure Boot or Memory Integrity to use the add-on. Test it in a virtual machine or on a spare PC. Without the add-on, your headphones use the codecs that Windows supplies.

## How it works

The planned main app sends commands to Windows. It does not process the audio, so it does not add latency.

```text
Tray app ─→ Windows Core Audio: devices, volume, app volume
         ─→ Windows audio policy: default device, device for each app
         ─→ Equalizer APO configuration file: equalizer for each output
```

The codec add-on has its own audio path:

```text
Windows apps → Windows audio engine → loopback capture → resampler and clock pacer
                                                                  ↓
Tray app ⇄ named pipe ⇄ Windows service (whbt_svc) → LDAC / SBC encoder → AVDTP session
                                                                  ↓
                                          WhbtBth.sys (L2CAP) → Bluetooth radio → headphones
```

| Folder | Content |
|---|---|
| [`ui/`](ui) | .NET 10 WPF tray app and its tests |
| [`installer/`](installer) | Setup and uninstaller |
| [`src/`](src) | Codec add-on: codec adapters, audio pipeline, A2DP session, service and device binding |
| [`tools/`](tools) | Codec add-on: `whbt_svc` (service), `whbt_ctl` (control), `whbt_driver_ctl` (driver switch and restore), `pnp_probe` (read-only device list) |
| [`driver/`](driver) | Codec add-on: KMDF profile driver `WhbtBth` and an offline lab driver |
| [`tests/`](tests) | Offline tests, and lab scripts for a VM |

Projects, programs and the service keep their earlier internal names, for example `WindowsHiResBt.exe` and `WindowsHiResBtSvc`.

## Build and test

These steps do not install a driver and do not change your Bluetooth devices.

You need:

- Windows 11 x64
- Visual Studio Build Tools 2026 with C++, CMake 3.28 or later, and Ninja
- Python 3.9 or later
- .NET 11 SDK and the .NET 10 Desktop Runtime
- Windows Driver Kit 10.0.28000, only for the kernel driver

Run these commands in an x64 Developer PowerShell. The first command downloads the pinned codec source and checks its SHA-256.

```powershell
cmake -S . -B build/cmake-x64 -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/cmake-x64 --parallel 4
ctest --test-dir build/cmake-x64 --output-on-failure
```

CTest reports two upstream suites (`avdtp_tests`, `service_tests`) as disabled. This is expected.

Run the UI tests. With the path to the service, they also test the connection between the app and the service:

```powershell
dotnet run --project ui/WindowsHiResBt.Tests -- (Resolve-Path build/cmake-x64/whbt_svc.exe).Path
```

### Try the user interface

This mode uses sample data and does not change your audio:

```powershell
dotnet run --project ui/WindowsHiResBt.App -- --demo --open-settings
```

### Try the codec add-on without Bluetooth

Start the service with a simulated headset, then read its status from a second terminal:

```powershell
build/cmake-x64/whbt_svc.exe --console --sim --audio sim --no-persist
```

```powershell
build/cmake-x64/whbt_ctl.exe status
```

### Build the installer

```powershell
.\scripts\build-installer.ps1 -SkipDriverBuild
```

The result is in `dist\`. Setup always needs administrator rights, so Windows shows a UAC prompt when it starts. Setup selects **Simulation** mode by default, which does not use your Bluetooth devices. For an unattended install, set `DOTNET_DISABLE_GUI_ERRORS=1` first. Without it, a PC that does not have the .NET 10 Desktop Runtime shows a dialog, also with `/quiet`.

## Documentation

These documents are in Indonesian.

| Document | Content |
|---|---|
| [PRODUCT.md](PRODUCT.md) | Goals, features and limits |
| [ROADMAP.md](ROADMAP.md) | Plan, phases and acceptance criteria |
| [DESIGN.md](DESIGN.md) | Tray and settings design |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Windows audio interfaces, presets, equalizer and security |
| [CODEC_ROADMAP.md](CODEC_ROADMAP.md) | Codec add-on: earlier phases and all results |
| [CODEC_ARCHITECTURE.md](CODEC_ARCHITECTURE.md) | Codec add-on: audio path, driver and signing |
| [P0_BASELINE.md](P0_BASELINE.md) | Codec add-on: lab setup and all VM test results |
| [P1_AUDIT.md](P1_AUDIT.md) | Codec add-on: audit of the upstream codec source |

## License

The code in this repository is under the [MIT License](LICENSE). You can use, change and share it, also commercially, if you keep the copyright and license text. It comes without a warranty.

The codec add-on build downloads other code that keeps its own license:

| Component | License | Use |
|---|---|---|
| [ldac-a2dp-windows](https://github.com/yariktop133/ldac-a2dp-windows) (commit `b616e01`) | Apache-2.0 | AVDTP core, build shims and test simulator |
| libldac, from the Android Open Source Project | Apache-2.0, © Sony Corporation | LDAC encoder |
| SBC encoder, from the Android Open Source Project | Apache-2.0, © Broadcom Corporation | SBC encoder |

These components are not copied into this repository, but a program that you build contains them. If you share that program, include their license and notices. See [THIRD_PARTY_NOTICES.txt](installer/THIRD_PARTY_NOTICES.txt).

The MIT License covers copyright only. It does not give you rights to codecs, patents or trademarks. Sony requires [certification](https://www.sony.net/Products/LDAC/aosp/) to use LDAC in products. LDAC is a trademark of Sony Corporation. Windows is a trademark of Microsoft Corporation. This project is independent and is not affiliated with or endorsed by Microsoft, Sony, Samsung, Bluetooth SIG, Discord, Zoom, OBS Project or Equalizer APO.
