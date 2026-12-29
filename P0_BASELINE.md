# P0 · Baseline Host, Toolchain, dan Topologi PnP

**29 Desember 2026 · P0 parsial (read-only audit selesai).** Seluruh pemeriksaan di bawah dilakukan tanpa hak admin, tanpa mengubah driver, dan tanpa menyentuh konfigurasi host Axioo. Identitas perangkat memakai alias lokal; tidak ada alamat Bluetooth, Instance ID mentah, atau Container GUID penuh yang disimpan di repository.

## 1. Host, keamanan, dan radio

| Item | Hasil teramati | Status |
|---|---|---|
| Perangkat host | Axioo Mybook Hype 5 AMD X6 · AMD Ryzen 5 6600H | Primary PC (jangan muat driver eksperimen) |
| OS | Windows 11 Pro x64 · Build `26300.10253` | Memenuhi syarat ACX 1.1 (`>= 22621`) |
| Proteksi kernel | HVCI (Memory Integrity) `Running = True`; Secure Boot aktif (tercatat sebelumnya; `AccessDenied` tanpa elevation) | Pertahankan aktif |
| Radio Bluetooth utama | MediaTek Bluetooth Adapter (`USB\VID_0E8D&PID_7961&MI_00`) · `oem7.inf` · v`1.1037.0.395` · Mediatek Inc. | Aktif (`Status = OK`) |
| USB UGREEN hitam berantena | Dikeluarkan atas keputusan pemilik (30 Des 2026) | **SKIPPED** (fokus pada radio MediaTek `0E8D:7961`) |

## 2. Kesiapan toolchain dan target lab (P0.4)

| Komponen | Hasil teramati | Dampak fase |
|---|---|---|
| VS Build Tools 2026 & MSVC | `18.11.12328.437`, MSVC `19.51` x64 (`v145`/`v180`), Spectre x86/x64 libs terpasang, CMake/Ninja | Siap untuk user-mode & kernel-mode C/C++ |
| Windows SDK | `10.0.26100.0` dan `10.0.28000.3231` (`signtool.exe` tersedia) | Siap untuk user-mode, `cfgmgr32`, & driver |
| Windows Driver Kit (WDK) | `10.1.28000.2526` (`km\wdm.h`, `acx\km\1.1\acx.h`, `Inf2Cat.exe`) + komponen VS `Component.Microsoft.Windows.DriverKit.BuildTools` + NuGet `8.0.1` (`D:\DevHome\deps\windows-hires-bt\nuget-cache`) | **SIAP:** uji compile offline KMDF 1.31 + ACX 1.1 (`LdacA2dp.vcxproj`, `Release|x64`, `/W4 /WX`, Spectre ON) lulus penuh (`LdacA2dp.sys`, `LdacA2dp.inf`, `ldaca2dp.cat`, `Inf2Cat` 0 error / 0 warning; tanpa instalasi) |
| WinDbg | `Microsoft.WinDbg 1.2612.1001.0` | Siap untuk analisis crash dump (`*.dmp`) & kernel debugging VM |
| .NET SDK | `8.0.301` dan `11.0.100` tersedia | Siap untuk prototipe UI P5 (WinUI / Fluent) |
| Virtualization firmware | `VirtFirmware = True` (CPU mendukung virtualisasi) | Siap di tingkat hardware |
| Hypervisor Lab | `Oracle VirtualBox 7.2.24r175303`, `Default machine folder = D:\DevHome\vms`. VM `Win11-BT-Lab` sudah dibuat (`4 vCPU`, `4096 MB RAM`, `60 GB VDI`, `EFI`, `TPM 2.0`, `xHCI USB enabled`, shared folder read-only `lab-artifacts`) dengan ISO resmi Microsoft `Win11-24H2-LTSC-Eval-x64.iso` (`5.112.850.432` byte, SHA-256 `67CEC5865EAA037A72DDC633A717A10A2BED50778862267223DDB9C60EF5DA68`) | **VM siap install OS;** nyalakan Windows Feature `Windows Hypervisor Platform` (lalu restart host sekali), install OS guest, buat snapshot, lalu uji passthrough USB MediaTek `0E8D:7961` di dalam guest |

## 3. Matriks kolisi PnP A2DP Sink (`0x110B`)

Diverifikasi secara read-only melalui `pnp_probe.exe --summary --check-collisions` (`CfgMgr32`, tanpa elevation). Total **9 instance** `0x110B`, seluruhnya pada `BthA2dp` (`microsoft_bluetooth_a2dp_src.inf`), masing-masing dengan `ContainerId` unik:

| Alias perangkat | Driver terikat | Bentuk Hardware IDs `0x110B` | Catatan |
|---|---|---|---|
| Edifier WH950NB | `BthA2dp` | `LOCALMFG` | Kandidat LDAC #1; kolisi `LOCALMFG` |
| ROSE CAMBRIAN | `BthA2dp` | `LOCALMFG` | Kandidat LDAC #2; kolisi `LOCALMFG` |
| Galaxy Buds2 | `BthA2dp` | `VID:00010075/PID:A013`, `LOCALMFG` | Perangkat kontrol AAC; berbagi VID/PID dengan Buds3 FE |
| Galaxy Buds3 FE | `BthA2dp` | `VID:00010075/PID:A013`, `LOCALMFG` | Perangkat kontrol AAC; berbagi VID/PID dengan Buds2 |
| Terra 3 Mini S | `BthA2dp` | `VID:000103E0/PID:2835`, `LOCALMFG` | Codec belum diuji |
| BLS-B21 | `BthA2dp` | `VID:000105D6/PID:000A`, `LOCALMFG` | Berbagi VID/PID dengan ASHLEY |
| ASHLEY | `BthA2dp` | `VID:000105D6/PID:000A`, `LOCALMFG` | Berbagi VID/PID dengan BLS-B21 |
| Entri generik `Bluetooth` | `BthA2dp` | `VID:000204E8/PID:A100`, `LOCALMFG` | Perlu dicocokkan ke unit fisik |
| FIIO BR13 | `BthA2dp` | `LOCALMFG` | Dikecualikan dari pengujian per [PRODUCT.md](PRODUCT.md) |

**Kesimpulan teknis P2.1:**
- `LOCALMFG` dipakai bersama oleh **9/9** instance, `VID:00010075/PID:A013` oleh **2** instance, dan `VID:000105D6/PID:000A` oleh **2** instance.
- Matching INF berbasis Hardware ID + `pnputil /install` seperti upstream dilarang karena blast radius mencakup hingga seluruh 9 perangkat.
- Modul [src/device_binding.h](src/device_binding.h), [tools/pnp_probe.cpp](tools/pnp_probe.cpp), dan [tests/p2_binding_tests.cpp](tests/p2_binding_tests.cpp) (`77 checks, 0 failures`) sudah memverifikasi resolusi unik per-instance/container, penolakan target ambigu/AVRCP `0x110E`, verifikasi isolasi pasca-operasi, dan rencana rollback independen.

## 4. Item P0 yang masih terbuka

1. Nyalakan fitur Windows `Windows Hypervisor Platform` (`optionalfeatures.exe`) lalu restart host sekali agar VirtualBox 7.2 NEM berjalan mulus berdampingan dengan HVCI/WSL2.
2. Boot `Win11-BT-Lab` di VirtualBox, selesaikan instalasi Windows 11 24H2 LTSC Eval, ambil snapshot awal (`clean-os`), aktifkan `bcdedit /set testsigning on` hanya di dalam guest, lalu uji passthrough USB MediaTek (`0E8D:7961`) lewat menu `Devices → USB`.
3. Ambil baseline playback/volume/reconnect/latency driver Microsoft pada headset fisik (WH950NB, CAMBRIAN, Galaxy Buds2, Galaxy Buds3 FE, dll.).
4. USB UGREEN diskip atas keputusan pemilik (30 Desember 2026).
