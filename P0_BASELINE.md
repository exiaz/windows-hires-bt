# P0 · Baseline Host, Toolchain, dan Topologi PnP

**30 Desember 2026 · P0 parsial.** Audit PnP host bersifat read-only. Instalasi Windows dilakukan di guest VirtualBox. Identitas perangkat memakai alias lokal. Alamat Bluetooth, Instance ID mentah, Container GUID penuh dan baseline mentah tetap di luar repository.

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
| Hypervisor Lab | `Oracle VirtualBox 7.2.24r175303`, `D:\DevHome\vms\Win11-BT-Lab` (4 vCPU, 4096 MiB RAM, 80 GiB VDI dinamis, EFI, TPM 2.0, USB xHCI, shared folder read-only `lab-artifacts`). ISO Microsoft `Win11-24H2-LTSC-Eval-x64.iso` (5.112.850.432 byte, SHA-256 `67CEC5865EAA037A72DDC633A717A10A2BED50778862267223DDB9C60EF5DA68`) | `HypervisorPlatform` aktif, NEM teramati. Windows 11 Enterprise LTSC Evaluation x64 (image 1, build 26100) mencapai desktop dengan Guest Additions 7.2.24. |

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
- Modul [src/device_binding.h](src/device_binding.h), [tools/pnp_probe.cpp](tools/pnp_probe.cpp), dan [tests/p2_binding_tests.cpp](tests/p2_binding_tests.cpp) (`118 checks, 0 failures`) memeriksa resolusi per-instance/container, penolakan target ambigu/AVRCP `0x110E`, isolasi dan rencana rollback. Baseline hilang, ambigu, tidak lengkap, sudah memakai service custom atau berbeda container membatalkan rencana restore.
- Sebelum memindahkan radio, gunakan `pnp_probe --save-baseline PATH` dengan path lokal baru di luar repository dan shared folder. Setelah radio kembali, gunakan `pnp_probe --verify-baseline PATH` di mesin yang sama. Exit code 0 memerlukan set instance A2DP yang sama dan tidak kosong, dengan ContainerId, service dan INF yang sama. Nama tampilan dan status koneksi tidak dibandingkan. Pemeriksaan ini tidak membuktikan playback.

## 4. Verifikasi lab VirtualBox

- Windows 11 Enterprise LTSC Evaluation `26100.1742` aktif (90 hari saat pemeriksaan). DVD unattended dilepas, RTC memakai waktu lokal dan jaringan guest diputus kembali setelah aktivasi. Guest Control berhasil menjalankan `p2_binding_tests.exe` (97/97) dan `pnp_probe.exe` (0 sink sebelum pairing) dari shared folder read-only `lab-artifacts\p2-lab`.
- Dua shutdown awal mencapai `OFF` di log VirtualBox tetapi VM tertahan di `stopping`. Proses lab ditutup dengan UAC setelah VDI dilepas. Log kedua mencatat `VERR_TIMEOUT` pada `VUsbPeriodFrm`. Konfigurasi berikutnya memakai PS/2 Mouse dan xHCI saja. Restart guest sempat macet dan memerlukan reset VM.
- Snapshot offline `clean-os` dibuat sebelum test-signing dan staging driver. Uji restore mengembalikan RAM dari 4160 ke 4096 MiB, lalu guest berhasil boot dan login.
- Salinan MediaTek 1.1037.0.395 dari DriverStore host lulus `signtool verify /kp /c` untuk SYS dan INF. Paket di-stage hanya di guest sebagai `oem3.inf`. Belum ada driver A2DP eksperimen yang dimuat.
- Setelah reboot, `SystemStartOptions` guest memuat `TESTSIGNING`. Host tidak diubah. Uji passthrough manual MediaTek `0E8D:7961` selama 27 detik berhasil. Radio tidak lagi present di host dan muncul di guest dengan `CM_PROB_NONE`, `BTHUSB`, `oem3.inf` versi `1.1037.0.395` dan `bthserv` berjalan. Guest belum memiliki sink A2DP. Setelah detach, radio tidak lagi present di guest dan kembali `OK` di host dengan `oem7.inf` versi semula. `--verify-baseline` cocok 9/9, 0 perubahan.
- Saat memilih radio, cocokkan satu blok USB berdasarkan VID, PID, manufacturer dan UUID saat ini. Percobaan awal salah menargetkan kamera Sunplus karena pemisah baris. Tidak ada attach kamera di log VM. Setelah restart `VBoxSVC` saat VM mati, status kamera kembali ke `Busy` dan PnP host `OK`. Jangan gunakan status `Captured` saja sebagai bukti passthrough.
- Dua shutdown terakhir mencapai `PoweredOff` dan proses VM keluar normal. Uji cold boot di antaranya mengonfirmasi aktivasi, test-signing, akses shared folder, 97/97 checks dan 0 node kamera atau radio host di guest. VM ditinggalkan dalam keadaan mati tanpa filter USB otomatis.

### Baseline Microsoft sebelum pairing (30 Desember 2026)

- **Guest tanpa radio.** Windows `26100.1742`, test-signing aktif, Secure Boot dan HVCI nonaktif. `Audiosrv` dan `AudioEndpointBuilder` berjalan. Hanya speaker dan mikrofon High Definition Audio yang terdeteksi. MediaTek tetap di host dan `pnp_probe --summary` melaporkan 0 sink A2DP.
- **Driver guest.** File Microsoft `BthA2dp.sys` versi `10.0.26100.1591` dan `microsoft_bluetooth_a2dp_src.inf` dengan `DriverVer` `10.0.26100.1` tersedia. `BthA2dp`, `bthserv` dan `DeviceAssociationService` berstatus `Stopped` dengan start mode `Manual` saat diperiksa.
- **Host.** Entri PnP WH950NB dan CAMBRIAN memakai `BthA2dp`, provider Microsoft, `microsoft_bluetooth_a2dp_src.inf` versi `10.0.26100.1`. Kedua headset belum tersedia untuk pairing guest. Binding guest, codec aktif, playback, volume, reconnect dan latency belum terukur.

### P2.2 · Uji binding per-instance di guest

Build eksplisit dengan `cmake --build <build> --target p2_lab_binding`. Jalankan [p2_lab_binding.exe](tests/p2_lab_binding.cpp) tanpa argumen dari terminal Administrator di `Win11-BT-Lab`. Target ini tidak berjalan lewat CTest. Host menolak eksekusi dengan exit code 2.

Tiga siklus berturut-turut lulus. Dua software device sementara memiliki Hardware ID yang sama. `DiInstallDevice` mengganti INF target dari `bthoob.inf` ke `heat.inf` lalu mengembalikannya. Kontrol tetap memakai `bthoob.inf`. Log SetupAPI mencatat perubahan hanya pada target. Setelah cleanup, tidak ada entri `SWD\WHBTLAB` termasuk phantom. Kedua INF adalah model HID bawaan Windows dengan null service. Uji ini belum membuktikan binding Bluetooth atau loading driver kernel.

Untuk uji A2DP kelak, simpan baseline dengan `pnp_probe --summary --save-baseline PATH`. Setelah switch di lab, jalankan `pnp_probe --verify-switch PATH N oem42.inf` dengan indeks 1-based dari **baseline** dan nama INF terbitan yang sebenarnya. CLI memeriksa service `WindowsHiResBt`, INF target, identitas, isolasi dan keberadaan kontrol Microsoft di container lain. CLI hanya mencetak rencana restore. Setelah rollback, periksa `--verify-baseline PATH`. Status PnP present tidak membuktikan koneksi audio.

### P2.2 · Crash dump dan recovery guest (30 Desember 2026)

- Snapshot offline `p2-before-dump` menyimpan kondisi test-signing aktif dan driver MediaTek sudah di-stage. Jaringan guest terputus dan tidak ada USB passthrough. Automatic memory dump aktif (`CrashDumpEnabled=7`, pagefile aktif, `AutoReboot=1`).
- VirtualBox menolak NMI dengan `VERR_NOT_SUP_BY_NEM`. Satu [crash manual melalui keyboard PS/2 virtual](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/forcing-a-system-crash-from-the-keyboard) menghasilkan `0xE2` dan guest otomatis boot kembali. Log VirtualBox dan Event 1001 Windows cocok. Driver A2DP eksperimen belum dimuat.
- KD (WinDbg) membaca `0xE2` dari `C:\Windows\MEMORY.DMP` (Kernel Bitmap Dump, 344.191.445 byte) dan minidump (724.796 byte). DumpChk selesai dengan exit code 0 untuk keduanya. SHA-256 salinan dump utama cocok dengan file guest. Pemeriksaan offline terbatas pada identifikasi crash tanpa simbol lengkap. `volmgr` mencatat Event 161 (`BugCheckProgress=0x53`) dan 162 (berhasil) pada waktu yang sama. Penyebab Event 161 belum diketahui.
- Setelah restore `p2-before-dump` dan cold boot, `CrashOnCtrlScroll` serta dump uji sudah tidak ada. Guest Control berjalan, test-signing tetap aktif, 118/118 checks lulus, 0 node uji dan 0 sink A2DP. Guest shutdown normal. Salinan dump sementara di host dihapus. MediaTek host `OK`, baseline A2DP cocok 9/9.

### P2.2 · Runtime KMDF tanpa radio

Pada 30 Desember 2026, snapshot offline `p2-before-kmdf-runtime` dibuat sebelum uji di `Win11-BT-Lab`. Kabel jaringan guest terputus, USB kosong, dan shared folder read-only. Catalog hasil `Inf2Cat /os:10_GE_X64` ditandatangani dengan test certificate non-exportable di guest saja. SignTool memverifikasi SYS dan INF. DevCon memasang satu `Root\WhbtOfflineLab`. Hash SYS aktif di DriverStore cocok dengan build x64 KMDF 1.31.

- Build manual dengan `cmake --build <build> --target p2_lab_kmdf`. [Probe](tests/p2_lab_kmdf.cpp) mengembalikan exit 2 di host. Jalankan tanpa argumen di guest untuk memastikan read, write dan read/write ditolak, termasuk dari Administrator.
- Uji SCM memakai executable yang sama sebagai `WindowsHiResBtSvc` dengan proses tersendiri, akun `LocalService` dan startup manual. Berikan argumen start `deny` saat SID type `NONE`, lalu `allow` saat `UNRESTRICTED`. Tunggu status Stopped dan periksa kedua exit code bernilai 0. Probe memeriksa token dan hanya menerima satu interface lab. Saat gagal, service-specific code menunjukkan nomor baris atau 10000 ditambah error Win32 untuk query.
- Setelah perbaikan hak akses, `deny` lulus. Dua kali `allow` dan satu kali lagi setelah restart device lulus. Query, penolakan owner kedua, versi dan IOCTL salah, signaling tanpa channel, sesi lama setelah reopen dan pembatasan handle read-only diuji melalui `DeviceIoControl`. Pada tahap awal ini, pengujian hanya mencakup request synchronous.
- Setelah service dihapus dan node dilepas, driver tidak aktif. Restore snapshot dan cold boot mengonfirmasi tidak ada service, paket WhbtLab, device uji, folder instalasi atau test certificate. Probe menemukan 0 sink A2DP.
- Setelah restore, penutupan sesi Guest Control mengalami `VERR_TIMEOUT`. Log mencatat jeda heartbeat 63 dan 74 detik. Setelah permintaan shutdown ACPI dan pause/resume, VirtualBox mencatat `PoweredOff` dan VBoxHeadless keluar tanpa hard reset. Penyebab jeda belum diketahui. MediaTek host tetap `OK`, baseline 9/9 dengan 0 perubahan.

**Uji asynchronous pada 30 Desember 2026.** Snapshot `p2-before-async`, VM tanpa USB atau jaringan. Probe final menjalankan `deny` tanpa SID, lalu tiga siklus `disconnect` → `allow` dengan SID aktif dan satu `allow` setelah restart device. Mode `disconnect` memeriksa bahwa wait masih pending, melaporkan status Stopped ke SCM lalu keluar tanpa memanggil cancel atau menutup handle secara eksplisit. Sesi baru berhasil mengajukan wait dengan token 1 setiap kali.

Empat run `allow` lulus. Setiap run menguji completion normal, token lama, penolakan wait kedua, pembatalan via token, 32 pembatalan `CancelIoEx`, timeout dua detik, dan 16 percobaan cancel bersamaan dengan completion. Setelah handle terakhir ditutup, I/O completion port menerima `ERROR_OPERATION_ABORTED` untuk request yang sama dengan 0 byte. Restart PnP dilakukan setelah probe berhenti. Belum diuji removal saat request pending atau cancellation transfer radio.

Setelah uji async, pelepasan node dan restore `p2-before-async` berhasil. Cold boot mengonfirmasi paket, service dan certificate uji tidak tersisa. Guest Control keluar dengan kode 0. Saat shutdown, heartbeat guest sempat terputus sekitar 46 detik. Pause/resume memulihkan heartbeat dan VM mencapai `PoweredOff` tanpa hard reset. Baseline A2DP host cocok 9/9, 0 perubahan.

**Integrasi buffer transfer asynchronous L2CAP dan device removal saat request pending (30 Desember 2026).** Snapshot `p2-before-async-transfer` dibuat sebelum uji tanpa USB, jaringan, atau pairing. `WhbtLab.sys` kini mendukung `WHBT_LAB_TRANSFER` dengan payload RTP v1 (14–1024 byte), readback payload dari system buffer request pending saat `WHBT_LAB_COMPLETE`, serta penyelesaian `STATUS_DEVICE_REMOVED` saat `EvtDeviceSurpriseRemoval`. Build WDK Release|x64, Code Analysis (`/W4 /WX`), `InfVerif /w`, `Inf2Cat /os:10_GE_X64`, dan 143/143 checks `p2_kmdf_tests` lulus.

Di `Win11-BT-Lab`, `p2_lab_kmdf` menguji `deny` dan tiga siklus `disconnect` (keluar saat `WHBT_LAB_TRANSFER` LDAC masih pending) → `allow`. Setiap `allow` memverifikasi isolasi copy kernel, penolakan ukuran buffer (`ERROR_INVALID_USER_BUFFER`) tanpa menjatuhkan request pending, 16 race `CancelIoEx` vs `WHBT_LAB_COMPLETE` dengan payload RTP variabel, streaming L2CAP simulasi (`L2capLink` + `sim_sink`) melalui `WhbtLab.sys` + IOCP untuk LDAC 48 kHz SQ, fallback SBC 48 kHz, adaptasi LDAC ABR (`220` → `<220` byte/frame saat stall 100 ms), media timeout 250 ms (`WHBT_LAB_CANCEL`), timeout kernel 2 detik (`ERROR_SEM_TIMEOUT`), serta penutupan handle saat transfer pending.

Orkestrator [p2_lab_removal.cpp](tests/p2_lab_removal.cpp) menguji dua jalur PnP saat `WHBT_LAB_TRANSFER` LDAC masih pending:
- **Orderly removal (`orderly`):** `CM_Disable_DevNode` memicu `CM_NOTIFY_ACTION_DEVICEQUERYREMOVE`, service menutup handle tanpa `CancelIoEx`, kernel `LabCleanup` menyelesaikan transfer pending dengan `ERROR_OPERATION_ABORTED`, device berhenti tanpa veto/reboot, `CM_Enable_DevNode` + `allow` pulih normal, lalu `DiUninstallDevice` saat transfer pending melepas `Root\WhbtOfflineLab` tanpa reboot dan driver berhenti.
- **Surprise removal (`surprise`):** 3/3 siklus `SwDeviceCreate`/`SwDeviceClose` pada `SWD\WHBTLAB\Surprise` (`Root\WhbtOfflineLab`, akses Administrator tetap ditolak). Saat `SwDeviceClose` melepas device dengan handle service masih terbuka dan transfer pending, kernel `LabRemoved` (`EvtDeviceSurpriseRemoval`) menyelesaikan request pada IOCP dengan `ERROR_DEVICE_REMOVED` (1617); IOCTL lanjutan pada handle terbuka gagal bersih, `CloseHandle` membersihkan tanpa crash, node phantom terhapus tanpa reboot, dan `WhbtLab` berhenti.

Polling Guest Control berulang sempat memicu jeda heartbeat VirtualBox NEM (pulih dengan pause/resume); eksekusi dengan satu sesi waiter berjalan lancar hingga selesai. Setelah restore `p2-before-async-transfer` dan cold boot, tidak ada sisa driver, service, folder, certificate, atau node uji (`0` sink A2DP), VM shutdown normal ke `poweroff`, MediaTek host tetap `OK`, dan baseline A2DP host cocok 9/9 (0 perubahan). Transfer BthPort/BRB radio fisik dan pairing tetap ditunda.

**Persiapan BthPort profile driver dan ServiceEngine (30 Desember 2026).** Kontrak ABI v1 diperluas dengan `WHBT_BTH_INTERFACE` dan lima IOCTL kontrol channel/event (`WHBT_OPEN_SIGNAL`, `WHBT_CLOSE_SIGNAL`, `WHBT_OPEN_MEDIA`, `WHBT_CLOSE_MEDIA`, `WHBT_WAIT_EVENT`). State machine pure-C [bth_channel_state.h](src/bth_channel_state.h) dikompilasi bersama driver KMDF 1.31 BthPort nyata [WhbtBth.c](driver/WhbtBth.c) (`BRB_L2CA_REGISTER_SERVER`, `BRB_L2CA_OPEN_CHANNEL`, `BRB_L2CA_OPEN_CHANNEL_RESPONSE`, `BRB_L2CA_ACL_TRANSFER`, `BRB_L2CA_CLOSE_CHANNEL`). [WhbtBth.inf](driver/WhbtBth.inf) hanya menargetkan ID opt-in `WhbtOptInA2dpSink` dengan DACL `NT SERVICE\WindowsHiResBtSvc` GR/GW saja (tanpa wildcard `0000110b`/`LOCALMFG`). Kedua driver (`WhbtLab.sys` dan `WhbtBth.sys`) lulus build WDK Release|x64, Code Analysis (`/W4 /WX`), `InfVerif /w`, dan `Inf2Cat /os:10_GE_X64` (0 error, 0 warning) secara offline tanpa instalasi di host.

Di user mode, [service_engine.h](src/service_engine.h) menyediakan `PcmRingBuffer` terbatas untuk profil `HighQuality`/`LowLatency`, `SessionSnapshot` + deduplikasi notifikasi codec (0 notifikasi saat koneksi awal atau perubahan bitrate ABR, tepat 1 notifikasi saat perpindahan codec aktif terkonfirmasi), serta adapter `WinDeviceDriver` (IOCP + `CM_Register_Notification`). Seluruh 13/13 CTest aktif lulus di host (`bth_state_tests` 328 checks, `service_engine_tests` 224 checks, `bth_acl` PASS). Uji regresi di `Win11-BT-Lab` (tanpa USB/jaringan/pairing) meluluskan `WhbtLab.sys` terbaru (termasuk penolakan `ERROR_NOT_READY`/`ERROR_ACCESS_DENIED` untuk IOCTL channel control baru), `p2_kmdf_tests` (143), `p2_bth_state_tests` (328), `p2_service_tests` (224), `disconnect`/`allow`, orderly removal, dan 3/3 surprise removal. Setelah restore snapshot `p2-before-async-transfer` dan shutdown ke `poweroff`, MediaTek host tetap `OK` dan baseline A2DP host cocok 9/9 (0 perubahan). Pairing headset fisik dan binding `WhbtBth.sys` tetap menunggu perangkat siap.

**Lifecycle Windows Service lewat Setup (30 Desember 2026).** [p6_lab_service.ps1](tests/p6_lab_service.ps1) berjalan di guest dari snapshot `p6-before-installer` (USB dan jaringan terputus, .NET 10.0.10 disalin dari host, 1 vCPU). Build 0.1.0 berasal dari source `bbc537f`. Build 0.1.1 (SHA256 `3f9efd51…`) berisi perbaikan di [ROADMAP.md](CODEC_ROADMAP.md). Hasil:

| Skenario | Hasil |
|---|---|
| Tanpa .NET 10 | 0.1.0 `/quiet` tertahan di dialog .NET. 0.1.1 dengan `DOTNET_DISABLE_GUI_ERRORS=1` langsung keluar dengan error. Sistem tidak berubah |
| Install baru | Service `Running`/`Automatic`, `LocalSystem`, IPC menjawab, Installed Apps dan shortcut lengkap |
| Install gagal karena service tidak bisa start | Exit 1, rollback bersih, hanya `baseline-preinstall.tsv` yang tersisa di folder data |
| Crash service | Restart otomatis setelah 5,6 dan 15,8 detik. Crash ketiga: SCM berhenti mencoba (sesuai konfigurasi), Setup ulang memulihkan |
| Upgrade 0.1.0 → 0.1.1 | Exit 0 dalam 2 detik, preferensi tetap |
| Upgrade dengan file terkunci | Exit 1, semua file kembali (hash sama), service 0.1.0 berjalan |
| Service menerima stop tetapi tidak selesai | Exit 1 dan file tidak berubah. Jika service berhenti dalam 20 detik, Setup menyalakannya lagi. Jika lebih lama, service tertinggal `Stopped` dan log meminta pemeriksaan |
| Service dibekukan total | SCM menandai `Stopped` setelah timeout 30 detik berulang, lalu upgrade selesai (123 detik, 46 detik pada putaran sebelumnya). Process beku tetap ada sampai bisa berjalan lagi |
| Restart Windows | Service berjalan otomatis, preferensi tetap, tray terbuka dari entri sign-in dan tetap hidup |
| Mode `Live` | Tetap `Live` setelah upgrade tanpa `/mode`. Wizard memilih `Live` secara default |
| Autostart tray (0.1.2) | Pilihan mati tetap mati setelah upgrade tanpa `/autostart`, dan wizard menampilkan pilihan itu. Instalasi baru menyalakannya |
| Shortcut Start Menu (0.1.3) | `/shortcuts=0` menghapus shortcut yang ada. Upgrade tanpa `/shortcuts` tidak membuatnya lagi, dan wizard menampilkan pilihan itu. Instalasi baru membuat empat shortcut |
| Pilihan service (0.1.4) | Setelah `/no-service`, upgrade tidak memasang service. `/service=1` memasangnya kembali. Service yang dihapus di luar Setup dipulihkan oleh install ulang |
| Uninstall dengan recovery record rusak | Exit 1, service dan file tetap |
| Uninstall | Tray ditutup. Service, registry, shortcut dan folder program langsung hilang. Preferensi tetap, kecuali dengan `/remove-data` |
| Install ulang tanpa restart | Exit 0. Setelah restart, `Uninstall.exe` baru tetap ada dan sisa `.whbt-*.removed` hilang |
| Driver guest | Package dan binding Bluetooth identik sebelum dan sesudah |

Semua fase lulus dengan 0.1.1: `install` 66, `stuck` 17, `frozen` 9, `afterboot` 44 dan `final` 18 (154 checks, 0 gagal). Di host, [p6_installer.ps1](tests/p6_installer.ps1) lulus dengan 0.1.1 dan menolak 0.1.0 karena tray crash. Mode `Live` hanya diuji tanpa driver.

Pada 31 Desember 2026, build 0.1.2 (SHA256 `8cfe656d…`) lulus `install` 75, `afterboot` 45 dan `final` 18 (138 checks, 0 gagal), serta uji sandbox di host. Build 0.1.3 (SHA256 `08e94b0b…`) lulus `install` 85, `afterboot` 46 dan `final` 18 (149 checks, 0 gagal), serta uji sandbox yang sama. Fase `stuck` dan `frozen` tidak diulang untuk 0.1.2 dan 0.1.3. Build 0.1.4 (SHA256 `c1ab33c8…`) lulus kelima fase: `install` 105, `stuck` 17, `frozen` 9, `afterboot` 46 dan `final` 18 (195 checks, 0 gagal), serta uji sandbox yang sama.

Dengan 4 vCPU, timer guest berhenti sampai 240 detik di VirtualBox NEM. Dengan 1 vCPU masalah itu tidak muncul. Setelah uji, snapshot `p6-before-installer` dipulihkan (4 vCPU, `poweroff`), adapter MediaTek host `OK`, tidak ada `WindowsHiResBtSvc` di host, dan baseline A2DP host cocok 9/9.

**Mode `Live` dengan Galaxy Buds3 FE asli (31 Desember 2026).** Radio MediaTek `0E8D:7961` dipindahkan sementara ke `Win11-BT-Lab`. Buds di-pair di guest, lalu instance A2DP-nya dialihkan ke `WhbtBth` yang ditandatangani dengan test certificate guest. Build 0.1.4 gagal total di uji ini. Hasil di bawah berasal dari 0.1.5:

| Skenario | Hasil |
|---|---|
| `switch` 0.1.4 | Gagal, error 259. Class INF `Bluetooth` tidak cocok dengan class sink (`MEDIA`), jadi Windows tidak menawarkan driver |
| `switch` saat Buds tersambung | Exit 6, Windows meminta restart (2 dari 2). Menghentikan service lebih dulu tidak membantu. Setelah restart, driver berjalan dan service tersambung sendiri |
| `switch` saat link Buds diputus | Exit 0 tanpa restart (1 dari 1) |
| Codec | Peer menawarkan SBC dan AAC, tanpa LDAC. SBC aktif 357 kbps, 48 kHz, delay report 202 ms |
| Streaming nada | 2.505 packet selesai, 0 gagal, `stall_clamps=0`. Pause dan resume lulus. Overrun PCM sekitar 1.200–1.450 frame (25–30 ms) sering muncul di awal stream. Koreksi: counter `underruns` di 0.1.5 tidak pernah bisa naik, jadi nilai 0-nya bukan bukti |
| Link putus | Service tetap `Disconnected` dan tidak memanggil Buds kembali |
| 10 × putus lalu `whbt_ctl reconnect` saat nada diputar | 10/10 kembali ke SBC dalam 0,5–2,3 detik. Satu packet gagal per putus. Handle service tetap 212 |
| Windows membuka Hands-Free setelah putus | A2DP terbuka otomatis (9,4 detik) |
| Restart service dan radio off/on saat nada diputar | Streaming pulih otomatis |
| 3 siklus install/restore | `restore-all --remove-package`, uninstall saat streaming (6 detik), lalu `restore-all` lagi. Setiap kali `BthA2dp` kembali, 0 perbedaan baseline guest, 0 package tersisa |
| Crash dump | 0 |

Batas uji: nada tidak dikonfirmasi lewat telinga, jadi bukti audio hanya counter packet. Nada memakai endpoint `Speakers` guest sebagai sumber loopback. LDAC, isolasi dua headset, volume, tombol dan mic belum diuji. Sleep/resume tidak bisa diuji karena firmware VM tidak mendukung S1–S4. Uji radio memakai build 0.1.5 SHA256 `ac71d5db…`. Build final hanya mengubah teks pesan di `whbt_driver_ctl` dan aplikasi settings.

Build final 0.1.5 (SHA256 `a4c5de1b…`) lulus kelima fase service di VM: `install` 105, `stuck` 17, `frozen` 9, `afterboot` 46 dan `final` 18 (195 checks, 0 gagal), 17/17 CTest dan uji sandbox di host. Setelah uji, snapshot `p6-before-installer` dipulihkan, adapter MediaTek host `OK`, tidak ada `WindowsHiResBtSvc` di host, dan baseline A2DP host cocok 9/9. Log uji ada di `D:\DevHome\deps\windows-hires-bt\p6-lab\logs\0.1.5` dan `0.1.5-buds-output`. Folder `0.1.5-buds` hanya berisi script uji.

Build 0.1.6 (SHA256 `8f0c3bde…`) lulus kelima fase yang sama (195 checks, 0 gagal), 17/17 CTest, 62 checks UI dan uji sandbox di host. Setelah uji, snapshot dipulihkan dan baseline A2DP host tetap cocok 9/9.

Di VM yang sama, service lama (0.1.5) dan baru membaca loopback asli bersamaan dengan sink LDAC simulasi (tiga putaran, nada 7 detik lalu diam 7 detik). Versi 0.1.5 membuang 1.061 frame PCM, build baru 0. `stall_clamps` turun dari ribuan menjadi 0–1, terutama karena counter itu kini hanya berjalan saat ada audio. Log ada di `logs\0.1.6` dan `logs\0.1.6-loopback`.

**0.1.6 dengan Galaxy Buds3 FE asli (31 Desember 2026).** Cara ujinya sama dengan uji 0.1.5 di atas, memakai paket final `8f0c3bde…`:

| Skenario | Hasil |
|---|---|
| `switch` saat Buds tersambung | Exit 0 tanpa restart, 3 dari 3 (sekali tanpa audio 4,2 detik, dua kali saat nada diputar 3,4 dan 5,3 detik). Service tersambung lagi paling lama 1,2 detik setelahnya. Dengan 0.1.5 hasilnya exit 6 |
| Pemutar yang sedang jalan saat `switch` | Pemutar uji (`SoundPlayer`) tidak pindah ke output baru, jadi tidak ada packet yang dikirim. Setelah Play ditekan lagi, audio mengalir. Aplikasi lain belum diuji |
| 5 × putar lalu berhenti | 1.242 packet selesai, 0 gagal, 0 underrun, 0 overrun, `stall_clamps=0` |
| Mic Hands-Free dibuka 6 detik saat nada diputar | Streaming A2DP tidak berhenti. Satu underrun saat mic dibuka |
| 10 × putus lalu `whbt_ctl reconnect` | 10/10 kembali ke SBC dalam 0,7–1,7 detik. Satu packet gagal per putus. Handle service tetap 218 |
| Restart service dan radio off/on saat nada diputar | Streaming pulih otomatis, 0 packet gagal setelahnya |
| `restore-all` (2 kali) dan uninstall saat streaming (6 detik) | `BthA2dp` kembali, 0 perbedaan baseline guest. Setelah uninstall tidak ada service, driver atau package tersisa |
| Deteksi endpoint | A2DP Buds `bt=1 hfp=0`, Hands-Free Buds `bt=1 hfp=1`, speaker `bt=0` |
| Crash dump | 0 |

Batas uji: bukti audio tetap hanya counter packet. Buds tidak pernah menghentikan stream sendiri selama uji, jadi Start ulang setelah Suspend dari headset masih hanya terbukti dengan sink simulasi. Setelah uji, snapshot dipulihkan, adapter MediaTek host `OK`, dan baseline A2DP host cocok 9/9. Log ada di `logs\0.1.6-buds`.

**Tray dan settings 0.1.7 (31 Desember 2026).** Paket Setup dipasang di `Win11-BT-Lab` dalam mode `Simulation`, tanpa radio. Klik dan tombol keyboard dikirim lewat input Windows, lalu jendela dibaca dengan UI Automation dan screenshot:

| Skenario | 0.1.6 | 0.1.7 |
|---|---|---|
| Klik kiri tray | Flyout tidak pernah terlihat | Klik membuka, klik lagi menutup. Esc dan klik di luar juga menutup |
| Klik kanan tray | Menu tetap terbuka setelah klik di luar | Menu tertutup. Panah dan Enter membuka settings di depan jendela lain |
| Start kedua dari Start Menu | 2 proses, 2 ikon | 1 proses, settings tampil di depan |
| Jeda UI saat service mati | Sampai 1.516 ms, 7 dari 50 sampel di atas 200 ms | Paling lama 69 ms dari 125 sampel, CPU 0,8% |
| Jeda UI saat service dibekukan | Tidak diukur | Paling lama 24 ms dari 166 sampel |
| Service mati, `Restore Windows driver` | Tombol tidak ada | Konfirmasi, UAC, `restore-all` selesai, pesan sukses |
| Explorer di-restart | Tidak diukur | Ikon kembali, flyout terbuka |
| Dark mode dan jendela 430 px | Card tanpa garis, tombol terpotong | Card terlihat, semua tombol dan pilihan utuh |
| High contrast, DPI 150% | Tidak diukur | Settings, flyout dan ikon tray terbaca. Flyout tetap di dekat tray |

Batas uji: tampilan aplikasi belum dilihat dengan headset asli. Explorer restart dan dark mode dicek pada build 0.1.7 sebelum build final, yang setelah itu hanya mengubah text wrapping dan satu teks pesan. Narrator, DPI 200% dan dua monitor diuji di 0.1.8 (di bawah). Text scaling belum diuji. Tombol restore diuji tanpa headset yang dialihkan, jadi tidak ada driver yang benar-benar berganti.

Build final 0.1.7 (SHA256 `75e3594c…`) lulus kelima fase service (195 checks, 0 gagal), 17/17 CTest, 74 checks UI dan uji sandbox di host. Setelah uji, snapshot dipulihkan, tidak ada `WindowsHiResBtSvc` di host, dan baseline A2DP host tetap cocok 9/9. Log ada di `logs\0.1.7`.

**Monitor, DPI dan Narrator 0.1.8 (31 Desember 2026).** VM memakai dua monitor virtual (2560x1600 dan 1920x1080) dengan DPI berbeda, dalam mode `Simulation`. Posisi jendela dibaca dalam pixel fisik lalu dibandingkan dengan work area monitor:

| Skenario | 0.1.7 | 0.1.8 |
|---|---|---|
| Monitor utama pindah dari 200% ke 100% | Flyout di 2992,1471, di luar monitor (0 sampai 1920) | Flyout tepat di atas ikon, juga setelah pindah balik |
| DPI 200% | Flyout dan settings utuh dan tajam | Sama |
| 1920x1080, DPI 150% | Settings 12 px lebih tinggi dari work area, tepi atas keluar layar | Settings muat |
| Taskbar auto-hide | Tidak diukur | Flyout di dekat ikon, di dalam layar |
| Nama headset untuk screen reader | `DeviceEntry { DeviceKey = dev_…` | `WH950NB (Simulated), Windows Hi-res BT driver` |
| Hasil `Apply`, `Reconnect now`, profil, copy | Tidak ada pengumuman | Satu pengumuman per aksi, 0 selama 5 detik polling |
| Focus setelah `Apply` | Hilang, Tab mulai lagi dari atas halaman | Pindah ke `Reconnect now` |
| Judul bagian settings | Teks biasa | Heading level 2 |

Batas uji: Narrator berjalan dan kotak fokusnya mengikuti flyout dan settings, tetapi ucapannya tidak didengar. Nama, heading dan event dibaca lewat UI Automation, yaitu sumber data Narrator. Monitor fisik, text scaling dan tampilan dengan headset asli belum diuji.

Build final 0.1.8 (SHA256 `dc599bd0…`) lulus kelima fase service (195 checks, 0 gagal), 17/17 CTest, 75 checks UI dan uji sandbox di host. Setelah uji, snapshot dipulihkan, tidak ada `WindowsHiResBtSvc` di host, dan baseline A2DP host tetap cocok 9/9. Log ada di `logs\0.1.8`.

### M1 · Switching di Win11-BT-Lab (31 Desember 2026)

Guest offline, 1 vCPU, semua controller USB nonaktif. Sebelum instalasi ada 1 output dan 1 input aktif. Setelah instalasi sementara VB-CABLE Pack 46 x64 dan reboot, Core Audio melaporkan 3 output dan 2 input aktif. Audio fisik host tidak diubah.

Di desktop guest (session 1, Medium integrity), `WindowsHiResBt.Tests.exe --live-audio` lulus 345/345 checks. Tiap jalur (output, input, call output, call input) berhasil 20 putaran pergi dan kembali. Semua 160 hasil baca cocok, notifikasi diterima dan enam default akhir sama dengan awal. Saat memakai `dotnet.exe` dari shared folder, switching juga berhasil tetapi check path proses gagal. Jalankan executable lokal guest dengan `DOTNET_ROOT` menunjuk runtime lab.

App tanpa `--demo` mengikuti klik di Windows Settings (System > Sound). Stopwatch guest sampai nama OutputPicker berubah lewat UI Automation mencatat 509 ms dari Speakers ke CABLE Input dan 300 ms untuk arah balik. Ini mengukur respons UI, bukan latency audio. Home dan tray flyout berhasil mengganti output. Volume, mute, menu klik kanan tray, preset Game dan Undo diuji. Apps membaca kembali CABLE Input untuk sesi Windows PowerShell dengan WAV senyap. Reset all mengembalikan Default output dan volume app 100%. Pengujian ini tidak membuktikan perpindahan stream yang sedang berbunyi atau perilaku headset fisik.

### M1 · Playback aktif di Microsoft Edge (31 Desember 2026)

Uji lanjutan berjalan di Win11-BT-Lab pada desktop session 1, Medium integrity, 1 vCPU, tanpa jaringan atau USB. Setelah instalasi sementara VB-CABLE dan reboot, Windows melaporkan tiga output dan dua input aktif. Edge 122.0.2365.106 menjalankan Web Audio dari HTML lokal dengan sinyal sinus 440 Hz dan gain 0,03. Backend audio VirtualBox `null` menjaga sinyal tetap di guest.

Jalankan `WindowsHiResBt.Tests.exe --live-playback msedge.exe` di guest saat hanya app target yang memutar sinyal kontinu pada default output tanpa override. Perintah ini mengubah default output console dan multimedia ke output aktif lain, lalu mengembalikannya di `finally`. Satu pemanggilan menguji satu putaran. Setiap tahap memerlukan tiga sampel berturut-turut dengan jeda 100 ms dalam jendela lima detik. Test memeriksa default Windows, sesi aktif app pada output yang benar, tidak ada sumber aktif lain di output itu, dan peak di atas 0,0001.

Edge lulus 20/20 putaran (60/60 checks) tanpa restart browser. Peak yang tercatat pada sampel terakhir tiap tahap berkisar 0,02977–0,03000. Dua kontrol negatif berhenti sebelum switching dengan exit code 1, yaitu Edge tanpa playback dan target `powershell.exe` saat hanya Edge berbunyi. Pengukuran ini tidak membuktikan playback tanpa jeda, latency, atau suara di headset fisik.

Game, Discord, Zoom dan OBS tidak ditemukan saat inventarisasi guest. Setelah shutdown, snapshot awal uji `m1-before-playback-01a2cb89` dipulihkan. VM kembali `poweroff`, 4 vCPU, audio backend `default`, kabel jaringan lepas, OHCI dan EHCI nonaktif, xHCI aktif tanpa USB filter.

### Setup 0.1.9 · Win11-BT-Lab (31 Desember 2026)

Setelah M1, `tests/p6_lab_service.ps1` menguji upgrade 0.1.0 ke 0.1.9 (SHA256 Setup baru `9e95274c45e0524797de3d835d69660a8f23a959ff56bfce0f98f01378cbeb86`). Percobaan awal berhenti karena folder runtime tidak ada di samping script. Setelah menyalin subfolder `dotnet` lab (Desktop Runtime 10.0.10), pengujian diulang dari awal. Hasilnya 198 checks tanpa kegagalan, terdiri dari `install` 108, `stuck` 17, `frozen` 9, restart, `afterboot` 46, restart, dan `final` 18. Tray saat sign-in, pemulihan service, uninstall dan reinstall lulus. Paket driver dan binding Bluetooth tetap sama dengan awal uji Setup, saat VB-CABLE sudah terpasang.

Setelah shutdown, snapshot `p6-before-installer` dipulihkan. Kondisi akhir sesuai awal, yaitu `poweroff`, 4 vCPU, kabel jaringan lepas, OHCI dan EHCI nonaktif, xHCI aktif tanpa USB filter. Instalasi sementara VB-CABLE tidak dipertahankan.

### M2 · Setup 0.1.10 tanpa add-on (31 Desember 2026)

Build lokal x64 dengan `scripts/build-installer.ps1` dan Visual Studio 18 BuildTools. SHA-256 Setup `b328a189fe03dcf5dc805ba5ba56e34373bec71d5c3518d73de53d6d1e379000`. Paket belum ditandatangani dengan Authenticode. Setup memerlukan administrator dan .NET 10 Desktop Runtime x64. Paket berisi komponen lab opsional. Instalasi baru dengan pilihan default memasang `WindowsHiResBt.exe`, `Uninstall.exe`, manifest, README dan pemberitahuan lisensi.

- Sandbox `tests/p6_installer.ps1` lulus, termasuk repair, manifest yang diubah, rollback saat file terkunci, upgrade nama lama dan retensi file pengguna. Uji tambahan memastikan `/no-service` pada instalasi baru tidak menyalin komponen codec, uninstall aplikasi saja tidak menghapus preferensi codec lama dengan `/remove-data`, dan `/service=1` menambahkan komponen codec pada repair.
- Di Win11-BT-Lab, `tests/p6_lab_service.ps1 -Phase app` lulus 46/46 checks. Wizard membiarkan add-on nonaktif. Instalasi dan repair membuat tiga shortcut tanpa service, tool, driver atau data codec. Tray berjalan dan uninstall membersihkan registrasi. Upgrade dari 0.1.8 mempertahankan mode Simulation, IPC dan empat shortcut dengan nama baru. Daftar paket driver dan binding Bluetooth sama sebelum dan sesudah tiap siklus. Suite 198 checks versi 0.1.9 tidak diulang untuk build ini.
- Uji wizard terpisah tanpa shortcut membuka tray di desktop session 1 dengan `TokenElevation=0`. Home menampilkan Speakers. Saat Windows Audio dihentikan, Home menampilkan perangkat tidak tersedia. Setelah service aktif lagi, proses yang sama merespons dan menampilkan Speakers serta Microphone. Tidak ada banner service codec atau halaman Codec.
- Sesudah reboot, dua pemeriksaan awal belum menemukan tray. Explorer mulai 21.23.07 dan satu proses tray mulai otomatis 21.24.39 di session 1. Proses merespons tanpa service codec. Selisih 92 detik itu hanya hasil guest 1 vCPU. Setelah shutdown, snapshot `m2-before-setup-01a2cb89` dipulihkan. VM kembali `poweroff`, 4 vCPU, audio backend `default`, kabel jaringan lepas, xHCI aktif tanpa USB filter.
- Pemeriksaan sebelum instalasi menemukan Windows 11 x64 build 26300 dan .NET Desktop Runtime x64 10.0.10 serta 10.0.15. Tidak ditemukan registrasi aplikasi lama atau service codec.

### M1 dan M2 · Laptop utama, 0.1.10 (31 Desember 2026)

Setup dengan SHA-256 di atas dijalankan melalui UAC dengan `/install /quiet /no-service /no-launch` dan keluar dengan kode 0. Lima file instalasi dan tiga shortcut terverifikasi. Autostart terdaftar. Manifest mencatat `codecAddon=false` dan `registerService=false`. Hash daftar binding Bluetooth dan media serta paket OEM sama sebelum dan sesudah instalasi. App dibuka dari Program Files di desktop session 1, Medium integrity. Home mengenali Speakers, Microphone Array dan Calls terpisah. Halaman Codec dan banner service tidak muncul.

- `WindowsHiResBt.Tests.exe --live-audio` lulus 345/345 checks. Output, input, call output dan call input masing-masing berhasil 20 putaran pergi dan kembali. Tidak ada playback atau rekaman aktif saat uji dimulai.
- `--live-playback msedge.exe` lulus 3/3 checks dalam satu putaran Edge dengan sinyal lokal 440 Hz. Peak pada sampel akhir tiap tahap 0,00100. Uji mengukur sinyal endpoint, bukan kualitas suara atau durasi jeda.
- Perubahan default dari proses terpisah terbaca di Home dalam 114 ms ke CABLE Input dan 109 ms kembali ke Speakers. Calls tetap terpisah. Ini waktu respons UI dari proses uji, bukan klik Windows Settings.
- Saat UI Automation memilih output melalui Home, perpindahan ke CABLE Input dan kembali ke Speakers terkonfirmasi dalam 198 ms dan 195 ms. Saat kembali, Calls ikut ke Speakers. `AudioViewModel.Select` menganggap kedua output yang sama sebagai pilihan untuk mengikuti output utama. Pengujian memulihkan call output ke CABLE Input secara terpisah. Keenam default, volume dan mute semua endpoint aktif cocok dengan keadaan awal.
- Belum diuji di laptop ini: reboot untuk autostart, sleep/resume, headset Bluetooth fisik, ETW, game, Discord, Zoom dan OBS.

### M1 dan M2 · Calls di laptop utama, 0.1.11 (31 Desember 2026)

Pada 0.1.10, uji Home mengonfirmasi bug yang sama pada mic. Saat Input berpindah dari Microphone Array ke CABLE Output dan kembali, call input ikut kembali ke Microphone Array. Uji memulihkan CABLE Output. Versi 0.1.11 menyimpan pilihan terpisah untuk speaker dan mic di `call-devices.json` per user. Aplikasi membaca kembali keadaan Windows saat dibuka.

- Setup x64 lokal, belum ditandatangani. SHA-256 `2f9e210ade990de72c2f96b9f3cb73d8247db8b4abef4227fdda4578c9218622`. SHA-256 app `72d737b861d2c1a480b402770d23661126832d469423b024921379f42656eae1`.
- Offline 190/190 termasuk preset, Undo dan memuat ulang pilihan. `tests/p6_installer.ps1` dan upgrade app-only 0.1.10 ke 0.1.11 lalu uninstall lulus di sandbox.
- Upgrade melalui UAC dengan `/install /quiet /no-service /no-launch` keluar dengan kode 0. Lima file, tiga shortcut dan autostart terverifikasi. Manifest mencatat `codecAddon=false` dan `registerService=false`. Service dan driver codec tidak ada. Hash 80 binding Bluetooth/media dan 117 paket OEM tetap sama.
- Home dari Program Files lulus uji UI Automation. Output dan Input dipindah ke CABLE Input dan CABLE Output, lalu kembali ke Speakers dan Microphone Array. Speaker dan mic Calls tetap di CABLE. Memilih `Same as output` membuat keduanya mengikuti perangkat utama. Kedua kombinasi campuran juga lulus. Uji terpisah dengan Core Audio asli memuat ulang `AudioViewModel` saat perangkat berimpit dan mempertahankan kedua pilihan.
- `--live-audio` lulus 356/356 termasuk pemeriksaan offline. Output, input, call output dan call input masing-masing lulus 20 putaran pergi dan kembali. Keenam default, volume dan mute sama dengan keadaan awal. Uji ini memeriksa routing. Kualitas rekaman mic, panggilan nyata, headset Bluetooth dan sleep/resume belum diuji. Uji Edge dan VM tidak diulang untuk 0.1.11.

### M1 dan M2 · Uji lanjutan 0.1.11 di laptop utama (31 Desember 2026–1 Januari 2027)

Instalasi sebelumnya tetap dipakai tanpa add-on. App berjalan sebagai user biasa. Tidak ada perubahan pada installer atau driver. Uji dimulai dan berakhir dengan Speakers, Microphone Array, CABLE Input untuk call output dan CABLE Output untuk call input.

| Uji | Hasil dan batas pemeriksaan |
|---|---|
| Windows Settings → Home | Dari permintaan klik radio button sampai UI Automation membaca label baru di Home, output ke CABLE Input 220 ms dan kembali 208 ms. Input ke CABLE Output 213 ms dan kembali 181 ms. Satu sampel per arah, polling tiap 15 ms. Default console dan multimedia cocok, Calls tetap terpisah. Ini waktu respons UI, bukan latency audio. |
| Flyout | Enam perubahan terkonfirmasi di UI dan Core Audio. Output, input dan call output masing-masing pergi dan kembali. Mute output dan mic aktif lalu nonaktif. Volume 60% → 55% → 60%. Target dua klik gagal bila dihitung mulai dari ikon tray. Perlu tiga tindakan, di luar membuka area ikon tersembunyi. |
| Edge | `--live-playback msedge.exe` lulus 3/3 dengan sinyal lokal 440 Hz. Peak akhir 0,00100 pada ketiga tahap. |
| OBS Studio 33.0.1 | Mode portable dengan scene uji dan Desktop Audio default. Log WASAPI mengonfirmasi 3/3 putaran Speakers → CABLE Input → Speakers, tanpa restart, streaming atau perekaman. Tidak mengukur jeda atau isi rekaman. |
| Zoom Workplace 7.1.9 | Di panel Audio, speaker `Same as system` dan sesi render ikut ke CABLE Input dan kembali. Mic yang dipilih tetap Microphone Array saat input Windows berganti. Level mic berubah dari 65,88% ke 64,31% selama panel terbuka dan dipulihkan sesudahnya. |
| Discord 1.0.9275 | Dengan `Windows Default`, sesi render Mic Test mengikuti call output dari CABLE Input ke Speakers dan kembali. Setelah Mic Test dihentikan, capture di Voice & Video mengikuti call input dari CABLE Output ke Microphone Array dan kembali. Output dan input utama tetap. Tidak ada panggilan atau meeting untuk uji Zoom dan Discord. |
| XAudio2 | Probe lokal `AudioCategory_GameEffects` dengan sinyal 440 Hz lulus 3/3 checks playback, peak akhir 0,00098. Uji game nyata tetap terbuka. |

Setelah uji, tidak ada playback atau capture aktif. Keenam default, volume, mute, 80 binding Bluetooth/media dan 117 paket OEM sesuai baseline. Tray tetap responsif. Tidak ada headset aktif. Query `logman` untuk `Microsoft-Windows-BthA2DP` tidak menemukan provider pada sesi ini. Pembacaan codec belum terbukti. Reconnect dan peringatan mic headset belum diuji.

### M2 · Recovery di laptop utama, 0.1.11 (1 Januari 2027)

- Restart `Audiosrv` melalui UAC selesai dengan exit code 0. PID layanan berubah dari 4072 ke 13168 dan status kembali Running. PID tray tetap 35996. Home berhasil mengganti speaker dan mic ke kedua perangkat CABLE lalu kembali, dengan kedua pilihan Calls tetap terpisah.
- Pemilik melakukan sleep/wake manual. Windows mencatat Kernel-Power 42 dan 107 serta Power-Troubleshooter 1. Tray dengan PID yang sama tetap responsif. Uji Home yang sama lulus setelah wake. Perubahan lewat proses Core Audio lain terlihat di Home dalam 115 dan 95 ms untuk output, 45 dan 48 ms untuk input.
- Setelah kedua uji recovery, `--live-audio` lulus 356/356 checks termasuk 20 putaran per role. Keenam default, volume, mute, binding driver dan paket OEM sama dengan awal. Tidak ada codec add-on, service atau driver codec. Satu siklus per skenario, tanpa panggilan atau playback aktif saat restart dan sleep.

### M2 · Ganti output dari menu klik kanan tray (1 Januari 2027)

Build lokal setelah 0.1.11, belum dipasang. App dijalankan dengan `--demo`, jadi audio Windows tidak berubah. Callback klik kanan dikirim ke jendela tray, lalu item menu dipilih lewat UI Automation. EDIFIER WH950NB → Speakers → EDIFIER WH950NB berhasil dan menu yang dibuka ulang menampilkan perangkat aktif yang benar. Tanda centang diperiksa dari screenshot. Offline 192/192 checks. Klik mouse asli dan audio Windows diuji sesudahnya dengan 0.1.12.

### M2 · Setup 0.1.12 dan menu klik kanan di laptop utama (1 Januari 2027)

- Setup x64 lokal, belum ditandatangani. SHA-256 `3abaa80052fc11174c4193f9fc39fae1686dfffdcc1dee15abbf3da113c94881`. SHA-256 app `62686853adb3d4c4d7271b2ba1fa3b510099a02585b48fc3f16898796fb23143`.
- `tests/p6_installer.ps1` lulus. Upgrade app-only 0.1.11 ke 0.1.12 lalu uninstall lulus di sandbox. Test dengan IPC service C++ 209/209.
- Upgrade melalui UAC dengan `/install /quiet /no-service /no-launch` keluar dengan kode 0. Lima file, tiga shortcut dan autostart terverifikasi. Manifest mencatat `codecAddon=false` dan `registerService=false`.
- Empat perpindahan Speakers ↔ CABLE Input dengan klik mouse asli lulus 4/4, yaitu klik kanan ikon tray lalu klik perangkat. Output baru terbaca dari Core Audio dalam waktu kurang dari 300 ms sejak perintah klik. Input dan kedua perangkat Calls tidak berubah. Menu yang dibuka berikutnya menandai perangkat aktif yang benar, dan flyout menampilkan Speakers setelah perpindahan terakhir. Ikon ada di area tersembunyi, jadi uji membuka area itu lebih dulu. Klik tersebut tidak dihitung.
- Default, volume dan mute semua endpoint aktif sama dengan awal, begitu juga 80 binding Bluetooth/media dan 117 paket OEM. Tidak ada playback atau rekaman aktif saat uji dimulai.
- Belum diuji: notifikasi saat Windows menolak perpindahan, dan headset Bluetooth fisik. `--live-audio` tidak diulang karena kode Core Audio tidak berubah sejak 0.1.11.

### UI · Setup 0.1.13, outline dan focus ring (1 Januari 2027)

- Setup x64 lokal, belum ditandatangani. Dipasang di laptop utama sebagai app-only dari 0.1.12: exit 0, hash app cocok, tray berjalan, tanpa service. SHA-256 `384abae33e574d106419078d19d98356ea0f364322106a44e5424988c38e4938`. SHA-256 app `2f50aa17377c45d75c28f521d48363992b0b94d5c82fe05e6fb59163f8eaf8f1`.
- Outline Output, Input dan Calls tidak lagi memotong teks. Focus ring hanya untuk keyboard. Semua halaman dirender dengan data demo di state hover dan focus, mode gelap.
- `tests/p6_installer.ps1` lulus. Upgrade app-only 0.1.12 ke 0.1.13 lalu uninstall lulus di sandbox. Test dengan IPC service C++ 209/209.
- Belum diuji: Light mode dan high contrast.

### UI dan installer · Setup 0.1.14 (1 Januari 2027)

- Nama file Setup berubah dari `WindowsHiResBtSetup-*` ke `WindowsAudioControlSetup-*`. Dua teks di Setup tidak lagi memakai nama service internal.
- Klik mouse asli di 0.1.13: tidak ada outline yang memotong teks di Home dan flyout, dan tidak ada yang tertinggal di Home setelah daftar ditutup. Uji ini menemukan dua cacat lain, dan keduanya diperbaiki di 0.1.14: scrollbar menimpa baris terpilih, dan daftar perangkat menutup teks tombolnya.
- Render dengan data demo: scrollbar terpisah dari konten, dan 9 daftar (masing-masing dua tinggi) berada sekitar 6 px di bawah tombolnya. Test dengan IPC service C++ 209/209.
- SHA-256 `04250b1542c7b81f5cf1be96fdd3354681058ae0fe9f78cf64da7e467ee0839d`. SHA-256 app `210b4c1682c95ebac3b970b0e5e42939e716d3e8b8f857c0ba43c9331eaedbc0`. `tests/p6_installer.ps1` lulus. Dipasang di laptop utama sebagai app-only dari 0.1.13: exit 0, hash app cocok, tanpa service. Klik mouse asli di Home dan flyout memastikan kedua perbaikan.

### M2 · Headset Bluetooth fisik, 0.1.14 di laptop utama (1 Januari 2027)

Headset: EDIFIER WH950NB, driver Microsoft, tanpa add-on. Putus dan sambung memakai permintaan one-shot Bluetooth audio Windows dari PC. Headset tidak dimatikan atau dijauhkan secara fisik.

- **Ganti output.** Klik mouse asli dari menu tray, headset ↔ Speakers: 18 dari 19 lulus. Satu perpindahan ke Speakers tidak terjadi dalam 5 detik, di putaran pertama. Tidak muncul lagi dalam 16 perpindahan berikutnya. Penyebabnya belum diketahui. Notifikasi Windows sedang dalam mode Do not disturb, jadi pesan app saat itu tidak tercatat.
- **Putus dan sambung.** Tiga siklus lulus tanpa crash dan dengan PID yang sama. Flyout menampilkan Speakers kurang dari satu detik setelah Windows berpindah. Headset hilang dari daftar output menu tray saat putus dan muncul lagi saat tersambung. Windows sendiri memilih headset sebagai output dan perangkat Calls saat tersambung.
- **Mic headset.** Peringatan tampil di daftar Input dan setelah mic headset dipilih. Saat merekam 4 detik (hanya di memori), flyout menampilkan `Call quality` dan `Hands-free · Headset mic in use`, lalu kembali ke `Ready` setelah rekaman ditutup.
- **Cacat 1, diperbaiki di kode setelah 0.1.14.** Pilihan Calls yang terpisah hilang saat headset tersambung, karena Windows memindahkan output dan Calls ke headset bersamaan dan app membacanya sebagai `Same as output`. Kalau output lalu diganti lewat app, Calls ikut berpindah dan tetap di Speakers setelah headset putus. Tanpa penggantian lewat app, Windows mengembalikan Calls ke CABLE.
- **Cacat 2, diperbaiki di kode setelah 0.1.14.** Pesan `… disconnected. Now using Speakers.` hilang setelah sekitar 1,9 detik, karena perubahan mic Calls yang menyusul menghapusnya.
- **Codec.** UI menampilkan `Codec unknown`. `BthA2dp.sys` di laptop ini memuat provider TraceLogging `Microsoft.Windows.Bluetooth.BthA2dp` dengan GUID `8776ad1e-5022-4451-a566-f47e708b9075`, event `A2dpStreaming`, dan field `A2dpStandardCodecId` serta `A2dpVendorCodecId`. Provider TraceLogging tidak terdaftar di `logman`. Event belum direkam karena perlu administrator.
- Default, volume, mute, 80 binding Bluetooth/media dan 117 paket OEM sama dengan awal uji.
- Belum diuji: headset dimatikan secara fisik, keluar jangkauan, dan dua headset sekaligus.

### M2 · Perbaikan Calls dan pesan headset putus (1 Januari 2027)

Kode setelah 0.1.14, dipasang dengan Setup 0.1.15.

- App tidak lagi mengubah pilihan Calls saat Windows memindahkan perangkat ke headset yang baru tersambung (jeda 3 detik). Calls yang terpisah tetap terpisah, dan `Same as output` tetap mengikuti output. Daftar Calls menampilkan perangkat yang benar-benar dipakai Windows.
- Pesan `… disconnected. Now using Speakers.` tetap tampil saat mic Calls ikut berpindah.
- 14 checks baru, 6 di antaranya gagal di kode lama. Offline 206/206, dengan IPC service C++ 223/223.
- WH950NB asli dengan `AudioViewModel` baru dalam program uji terpisah: Calls terpisah tidak ikut pindah ke Speakers dan kembali ke CABLE setelah headset putus. `Same as output` tetap mengikuti output. Pesan masih tampil setelah 4 detik. Default dengan dan tanpa headset sama dengan awal uji.
- Setelah output diganti ke Speakers saat headset tersambung, Windows bisa tetap memakai Speakers pada penyambungan berikutnya dan hanya memindahkan Calls. App menampilkan keadaan itu apa adanya.

### M2 · Setup 0.1.15 di laptop utama (1 Januari 2027)

- Setup x64 lokal, belum ditandatangani. SHA-256 `12d6309f3b6316ba02dcb3b0376cd8be7c033381c22a691a0d591540a48a5105`. SHA-256 app `9bc012aed57bb582afd70e8af97241c9d31b46c9928d6b8f30459fe93e1995b7`.
- `tests/p6_installer.ps1` lulus. Upgrade app-only 0.1.14 ke 0.1.15 lalu uninstall lulus di sandbox. Test dengan IPC service C++ 223/223.
- Upgrade melalui UAC keluar dengan kode 0. Hash app cocok, tanpa add-on, service atau driver codec.
- App terpasang dengan WH950NB dan klik mouse asli: Calls tetap di headset saat Speakers dipilih, kembali ke CABLE setelah headset putus, dan pesan headset putus masih tampil di flyout. Dua pemutusan dan satu penyambungan lulus.
- Uji terhenti sebelum penyambungan terakhir. Setelah headset tersambung lagi sore harinya, default, volume dan mute sama dengan sebelum pemasangan. Driver tidak berubah dan app tidak crash.
- Headset dimatikan dari tombolnya: belum diuji. Satu percobaan tidak merekam pemutusan apa pun, lalu uji dilewati atas keputusan pemilik.

### M1 · Codec headset dari ETW, tanpa add-on (1 Januari 2027)

- Satu sesi `logman` dengan hak administrator merekam provider `8776ad1e-5022-4451-a566-f47e708b9075` saat nada 440 Hz selama 4 detik diputar ke EDIFIER WH950NB dengan driver Microsoft. 0 event hilang.
- `A2dpStreaming` berisi `A2dpStandardCodecId=0`, `A2dpVendorId=0` dan `A2dpVendorCodecId=0`, yaitu SBC. Jadi codec bisa dibaca dari Windows tanpa add-on.
- **Batas waktu.** `A2dpStreaming` baru dikirim saat audio berhenti (`DurationInMilliseconds=4214`). `A2dpStreamingStart` tidak membawa codec.
- **Saat headset tersambung.** Rekaman kedua mencakup satu pemutusan dan penyambungan dari PC. `AvdtpSetConfigInfo` muncul sekitar 0,4 detik setelah permintaan sambung dan 2,6 detik sebelum Windows memindahkan output ke headset. Isinya SBC, 44100 Hz, 2 channel, `ResultCode=0`. `A2dpStreaming` sesudahnya melaporkan codec yang sama. 0 event hilang.
- `A2dpAvailableRemoteCodec` berisi codec yang ditawarkan headset: SBC (`0`) dan vendor `301`/`170` (`0x012D`/`0x00AA`, yaitu LDAC). AAC tidak ditawarkan dalam sambungan ini.
- `A2dpSetSbcBitrate` melaporkan 341714 bit/s dengan bitpool 52 dan frame 117 byte. Hitungan dari frame saja adalah 322 kbps, jadi angka driver tampaknya termasuk overhead paket.
- Pembaca yang mulai setelah headset tersambung tidak melihat `AvdtpSetConfigInfo`. Codec baru terbaca dari `A2dpStreaming` saat audio berhenti, atau setelah headset disambungkan lagi.
- Event berisi alamat Bluetooth. Pembaca codec tidak boleh menulisnya ke log. Rekaman uji dihapus setelah dibaca.
- Setelah uji, sesi ETW tidak tersisa dan default, volume serta mute sama dengan sebelumnya. Codec selain SBC dan perubahan codec di tengah sambungan belum diuji.

### M1 · Pembaca codec, Setup 0.1.16 (1 Januari 2027)

- Setup mendaftarkan sesi ETW `WindowsAudioControl-Codec` (AutoLogger, real time, hanya keyword event codec). User yang sedang masuk boleh membaca sesi ini, tetapi tidak boleh mengubahnya. `CodecReader` di app membacanya tanpa hak administrator. Tidak ada service atau scheduled task baru.
- Setup x64 lokal, belum ditandatangani. SHA-256 `1a4786d8e19b9fe5dcbed2206f2cd0b6a802597f378dc58fab91ea73973b1ee9`. SHA-256 app `aa7b1fa34dd85a3aceb4a80c5a06c6b9152ba309bf34e676e76c43fad8e4966f`.
- `tests/p6_installer.ps1` lulus. Test offline 211/211, dengan IPC service C++ 228/228.
- Win11-BT-Lab, event tiruan dengan GUID provider yang sama: proses biasa membaca AAC, SBC dan aptX. Event gagal (`ResultCode=1`) dan event sink diabaikan. Query diizinkan. Update, flush dan stop ditolak dengan error 5. Tanpa sesi, pembaca berhenti tanpa error.
- Setelah restart VM, sesi jalan lagi. Event yang dikirim sebelum ada pembaca tetap terbaca saat pembaca mulai. App terpasang tetap berjalan dengan sesi aktif. Uninstall menghapus sesi, registry key dan hak aksesnya.
- `tests/p6_lab_service.ps1 -Phase app` di VM lulus 50/50 checks: install, repair, uninstall, lalu upgrade dari 0.1.8 dengan komponen codec. Sesi ada setelah install dan hilang setelah uninstall. Phase lain tidak diulang.
- Alamat headset dari properti endpoint terbaca tanpa hak administrator di laptop utama. Alamat tidak ditulis ke log.
- **Laptop utama dengan WH950NB, driver Microsoft.** Upgrade 0.1.15 ke 0.1.16 lewat UAC keluar dengan kode 0. Hash app cocok, sesi langsung jalan, driver sama, tanpa service.
- App dibuka sebagai user biasa saat headset sudah tersambung: `Codec unknown`. Setelah satu pemutusan dan penyambungan, flyout menampilkan `SBC`, `Bluetooth stereo` tanpa audio diputar.
- App dibuka ulang dengan headset tetap tersambung: `Codec unknown`, lalu `SBC` setelah nada 4 detik berhenti. 0 buffer hilang dan app tidak crash. Default, volume dan mute sama dengan sebelum pemasangan.
- Belum diuji: AAC dan aptX dari headset asli, perubahan codec di tengah sambungan, dan sesi setelah laptop utama direstart (di VM lulus).

## 5. Item P0 yang masih terbuka

1. Dua restart langsung dari Windows guest lulus pada uji P2.2. Setelah restart kedua, Guest Control aktif, `TESTSIGNING` tetap ada, 118/118 checks lulus dan jumlah node uji tetap nol. Jam guest tertinggal sekitar tiga menit terhadap host saat pemeriksaan. Gunakan referensi fisik terkalibrasi untuk latency.
2. Ambil baseline playback/volume/reconnect/latency driver Microsoft pada headset fisik (WH950NB, CAMBRIAN, Galaxy Buds2, Galaxy Buds3 FE, dll.). Pairing guest, install/restore driver dan streaming SBC sudah diuji dengan Galaxy Buds3 FE. LDAC, isolasi dua sink dan baseline playback driver Microsoft belum. Uji LDAC ditunda atas keputusan pemilik (31 Desember 2026). Aplikasi dimatangkan lebih dulu.
3. USB UGREEN diskip atas keputusan pemilik (30 Desember 2026).

### M3 · Mic di preset, Setup 0.1.17 (1 Januari 2027)

- **Build.** Setup SHA256 `f18430969820c7ccff6bc9c1a3bd538aae61826841f6b36496a13bf24bb61ad0`, belum ditandatangani. Offline dengan IPC service C++ 236/236 dan `tests/p6_installer.ps1` PASS. Uji VM tidak diulang.
- **Cacat yang ditemukan.** Saat CPU sibuk, Windows kadang melaporkan volume lama pada pembacaan pertama setelah volume diubah. App menganggap perubahan gagal, jadi preset bisa dibatalkan tanpa sebab. Pada mic WH950NB, kode lama salah menilai 8 dari 40.818 perubahan. Setelah pembacaan volume dan mute diulang sampai cocok (paling lama sekitar satu detik), hasilnya 0 dari 45.390. Mic lain tidak diuji dengan beban.
- **Tingkat volume mic.** Microphone Array dan CABLE Output tepat di semua 101 tingkat. Mic WH950NB tepat di 100 tingkat. Satu hasil salah di 0% muncul saat build berjalan, tidak berulang, dan cocok dengan cacat di atas.
- **Laptop utama.** Upgrade 0.1.16 ke 0.1.17 lewat UAC keluar dengan kode 0. `Use current setup` mencatat volume mic 66% dan mic Calls headset. Dua preset sementara diterapkan lewat UI Automation masing-masing 8 kali: Microphone Array 35% dengan mic Calls terpisah, dan mic WH950NB 0% dengan mute dan `Same as input`. Semua 16 penerapan benar dan semua 16 `Undo` mengembalikan keadaan yang sama persis.
- Default, volume, mute, pilihan Calls dan driver sama dengan sebelum pemasangan. App tidak crash.
- Belum diuji: preset saat Discord atau Zoom sedang memakai mic, dan profil EQ di preset dengan Equalizer APO asli.
