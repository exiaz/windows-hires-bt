# Windows Hi-res BT

[![Build](https://github.com/exiaz/windows-hires-bt/actions/workflows/build.yml/badge.svg?branch=master)](https://github.com/exiaz/windows-hires-bt/actions/workflows/build.yml)

A Bluetooth audio driver, service and tray app for Windows 11 x64. The goal is to play all PC audio on your headphones over LDAC or a tuned SBC, with quality and latency settings for each device.

> [!WARNING]
> **This is a development preview, not a daily driver.** The kernel driver is not signed by Microsoft, so Windows blocks it while Secure Boot is on. Do not turn off Secure Boot or Memory Integrity to use it. Test it in a virtual machine or on a spare PC. LDAC has not been tested with real headphones yet.

## Use cases

| You want to | What the project does | Today |
|---|---|---|
| Listen to music on LDAC headphones | Encodes PC audio to LDAC at up to 990 kbps and shows the codec that is really active | Works with a simulated headset only |
| Watch films or play games | Low latency profile with shorter buffers, selected from the tray | Works in Simulation. Real latency is not measured yet |
| Keep the music playing when the signal is weak | Lowers the LDAC bitrate first, then raises it again when the link is stable | Works with a simulated headset only |
| Use a better SBC on headphones without LDAC | SBC with higher bitpool and dual channel options | Standard SBC streamed to Galaxy Buds3 FE in a VM. SBC-XQ is tested offline only |
| Change one headset and leave the others alone | The driver is opt-in for one device at a time. Settings are saved per device | Tested in a VM. Two headsets at the same time are not tested |
| Go back to the Windows driver | Restore from the app, or from a command-line tool that works when the app and service are stopped | Tested in a VM |
| Learn how A2DP works on Windows | Readable KMDF driver, AVDTP session and codec code, with tests that need no Bluetooth hardware | Ready to use |

**Not included:** AAC and aptX encoding, LE Audio, equalizer, better microphone quality in calls, and any LDAC or Hi-Res Audio certification. Headphones that work best with AAC should stay on the Windows driver.

## Status

Version 0.1.8, 31 December 2026.

| Part | State |
|---|---|
| Tray app and settings | Works in Simulation mode. A new UI is in progress |
| Windows service and command-line tool | Works in Simulation mode, also after a crash or a hang |
| Installer | Install, upgrade, repair, uninstall and service recovery passed in a Windows 11 VM (195 checks) |
| SBC on real headphones | Streamed to Galaxy Buds3 FE in the VM. Checked with packet counters, not by ear |
| LDAC | Encoder, negotiation and adaptive bitrate pass offline tests. Not tested on real headphones |
| Driver signing | Not signed by Microsoft |
| Downloads | No binary release yet. Build it from source |

## How it works

```text
Windows apps → Windows audio engine → loopback capture → resampler and clock pacer
                                                                  ↓
Tray app ⇄ named pipe ⇄ Windows service (whbt_svc) → LDAC / SBC encoder → AVDTP session
                                                                  ↓
                                          WhbtBth.sys (L2CAP) → Bluetooth radio → headphones
```

| Folder | Content |
|---|---|
| [`driver/`](driver) | KMDF profile driver `WhbtBth` and an offline lab driver |
| [`src/`](src) | Codec adapters, audio pipeline, A2DP session, service and device binding |
| [`tools/`](tools) | `whbt_svc` (service), `whbt_ctl` (control), `whbt_driver_ctl` (driver switch and restore), `pnp_probe` (read-only device list) |
| [`ui/`](ui) | .NET 10 WPF tray app and its tests |
| [`installer/`](installer) | Setup and uninstaller |
| [`tests/`](tests) | Offline tests, and lab scripts for a VM |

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

### Try it without Bluetooth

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

The result is in `dist\`. Setup selects **Simulation** mode by default, which does not use your Bluetooth devices. For an unattended install, set `DOTNET_DISABLE_GUI_ERRORS=1` first. Without it, a PC that does not have the .NET 10 Desktop Runtime shows a dialog, also with `/quiet`.

### Public build

[GitHub Actions](https://github.com/exiaz/windows-hires-bt/actions/workflows/build.yml) builds every push from this source: the service, the tray app, the kernel driver and the installer. It also runs the native and UI tests, checks the driver INF with InfVerif and scans the code with CodeQL. The driver is compiled only. It is never installed there.

The build does not publish a program to download. Its summary lists the SHA-256 of each file.

If you do not have the Windows Driver Kit, get it from NuGet as the public build does. Then run the installer script without `-SkipDriverBuild`:

```powershell
nuget restore driver/packages.config -PackagesDirectory driver/packages
```

## Documentation

These documents are in Indonesian.

| Document | Content |
|---|---|
| [PRODUCT.md](PRODUCT.md) | Goals, features and limits |
| [DESIGN.md](DESIGN.md) | Tray and settings design |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Audio path, driver, security and signing |
| [ROADMAP.md](ROADMAP.md) | Phases, results and open work |
| [P0_BASELINE.md](P0_BASELINE.md) | Lab setup and all VM test results |
| [P1_AUDIT.md](P1_AUDIT.md) | Audit of the upstream codec source |

## License

The code in this repository is under the [MIT License](LICENSE). You can use, change and share it, also commercially, if you keep the copyright and license text. It comes without a warranty.

The build downloads other code that keeps its own license:

| Component | License | Use |
|---|---|---|
| [ldac-a2dp-windows](https://github.com/yariktop133/ldac-a2dp-windows) (commit `b616e01`) | Apache-2.0 | AVDTP core, build shims and test simulator |
| libldac, from the Android Open Source Project | Apache-2.0, © Sony Corporation | LDAC encoder |
| SBC encoder, from the Android Open Source Project | Apache-2.0, © Broadcom Corporation | SBC encoder |

These components are not copied into this repository, but a program that you build contains them. If you share that program, include their license and notices. See [THIRD_PARTY_NOTICES.txt](installer/THIRD_PARTY_NOTICES.txt).

The MIT License covers copyright only. It does not give you rights to codecs, patents or trademarks. Sony requires [certification](https://www.sony.net/Products/LDAC/aosp/) to use LDAC in products. LDAC is a trademark of Sony Corporation. Windows is a trademark of Microsoft Corporation. This project is independent and is not affiliated with or endorsed by Sony, Microsoft, Samsung or Bluetooth SIG.
