# P0 · Baseline Host, Toolchain, dan Topologi PnP

**29 Desember 2026 · P0 parsial (read-only audit selesai).** Seluruh pemeriksaan di bawah dilakukan tanpa hak admin, tanpa mengubah driver, dan tanpa menyentuh konfigurasi host Axioo. Identitas perangkat memakai alias lokal; tidak ada alamat Bluetooth, Instance ID mentah, atau Container GUID penuh yang disimpan di repository.

## 1. Host, keamanan, dan radio

| Item | Hasil teramati | Status |
|---|---|---|
| Perangkat host | Axioo Mybook Hype 5 AMD X6 · AMD Ryzen 5 6600H | Primary PC (jangan muat driver eksperimen) |
| OS | Windows 11 Pro x64 · Build `26300.10253` | Memenuhi syarat ACX 1.1 (`>= 22621`) |
| Proteksi kernel | HVCI (Memory Integrity) `Running = True`; Secure Boot aktif (tercatat sebelumnya; `AccessDenied` tanpa elevation) | Pertahankan aktif |
| Radio Bluetooth utama | MediaTek Bluetooth Adapter (`USB\VID_0E8D&PID_7961&MI_00`) · `oem7.inf` · v`1.1037.0.395` · Mediatek Inc. | Aktif (`Status = OK`) |
| USB UGREEN hitam berantena | Tidak terpasang saat inspeksi | **NOT RUN** (perlu pembandingan PnP sebelum/sesudah dipasang) |

## 2. Kesiapan toolchain dan target lab (P0.4)

| Komponen | Hasil teramati | Dampak fase |
|---|---|---|
| VS Build Tools 2026 & MSVC | `18.11.12328.437`, MSVC `19.51` x64, CMake/Ninja | Siap untuk user-mode C/C++ |
| Windows SDK | `10.0.26100.0`, `signtool.exe` tersedia | Siap untuk user-mode & `cfgmgr32` |
| **Windows Driver Kit (WDK)** | `km\wdm.h = NONE`, `wdf\acx = NONE`, `inf2cat.exe = NONE` | **BLOCKER P2:** perlu pasang WDK untuk build offline driver KMDF/ACX |
| .NET SDK | `8.0.301` dan `11.0.100` tersedia | Siap untuk prototipe UI P5 (WinUI / Fluent) |
| Virtualization firmware | `VirtFirmware = True` (CPU mendukung virtualisasi) | Siap di tingkat hardware |
| **Hypervisor / Lab VM** | Hyper-V (`vmms`) tidak terpasang; VirtualBox `NONE`; VMware `NONE` | **BLOCKER P2 fisik:** perlu VM dengan USB passthrough eksklusif (mis. VirtualBox/VMware + dongle USB BT) atau PC lab terpisah |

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

1. Pasang dan bandingkan PnP USB UGREEN (cek apakah muncul sebagai Bluetooth radio atau USB Audio transmitter).
2. Ambil baseline playback/volume/reconnect/latency driver Microsoft pada headset fisik (WH950NB, CAMBRIAN, Galaxy Buds2, Galaxy Buds3 FE, dll.).
3. Putuskan instalasi WDK (untuk P2 build driver offline) dan penyediaan target lab terisolasi sebelum pengujian load driver P2.
