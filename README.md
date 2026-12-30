# Windows Hi-res BT

Rencana pengembangan driver A2DP Source independen untuk Windows 11 x64. Tujuannya agar seluruh audio PC bisa memakai LDAC pada headset yang mendukungnya, dengan kontrol kualitas dan latency per perangkat.

**Status 30 Desember 2026 · P1 offline selesai, P2 berjalan.** [Session A2DP](src/a2dp_session.h) menghubungkan negosiasi AVDTP ke encoder [LDAC](src/ldac_stream.h) dan [SBC](src/sbc_stream.h) di user mode. [Resolver PnP per-instance](src/device_binding.h) dan [CLI read-only](tools/pnp_probe.cpp) tersedia untuk verifikasi binding. Seluruh 13 suite CTest aktif di Windows lulus (`protocol`, `stream_tests`, `session_tests`, `binding_tests`, `l2cap_tests`, `ioctl_tests`, `kmdf_lifecycle` 143 checks, `kmdf_acl`, `bth_state_tests` 328 checks, `bth_acl`, `service_engine_tests` 224 checks, `packets --strict-rtp` 0/32 selisih, dan `continuity` `>= 0,99992`). WDK `10.0.28000.2526` + VS WDK/Spectre lulus build offline & Code Analysis untuk [WhbtLab.sys](driver/WhbtLab.c) dan profil BthPort KMDF 1.31 [WhbtBth.sys](driver/WhbtBth.c) (`InfVerif /w` & `Inf2Cat` 0 error), dan `Oracle VirtualBox 7.2.24` (`D:\DevHome\vms`) + `WinDbg` sudah terpasang. [ServiceEngine](src/service_engine.h) menyatukan bounded PCM ring, [transport L2CAP offline](src/l2cap_link.h), snapshot sesi, deduplikasi notifikasi codec, dan adapter Win32 IOCP. Uji runtime `WhbtLab.sys`, ACL service, transfer buffer asynchronous terintegrasi simulasi L2CAP (LDAC/SBC/ABR), cancellation, timeout, cleanup saat service keluar, serta orderly dan surprise device removal saat transfer pending lulus di [VM tanpa radio](P0_BASELINE.md#p22--runtime-kmdf-tanpa-radio). Driver tidak dimuat di host.

| Dokumen | Kapan digunakan |
|---|---|
| [PRODUCT.md](PRODUCT.md) | Menentukan fitur, prioritas, perangkat dan batas versi pertama |
| [DESIGN.md](DESIGN.md) | Merancang tray dan settings Windows 11 Fluent dalam bahasa Inggris |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Menilai jalur PCM, AVDTP, encoder, keamanan dan kelayakan driver |
| [P0_BASELINE.md](P0_BASELINE.md) | Melihat baseline host Axioo, kesiapan WDK/lab dan matriks kolisi PnP `0x110B` |
| [P1_AUDIT.md](P1_AUDIT.md) | Melihat hasil REA, keputusan adaptasi per komponen dan cara mengulang tes |
| [ROADMAP.md](ROADMAP.md) | Menjalankan fase berikut, mencatat bukti dan menentukan kapan harus berhenti |

**Checkpoint 30 Desember 2026.** Di [lab VirtualBox](P0_BASELINE.md#4-verifikasi-lab-virtualbox), restore snapshot `clean-os`, test-signing guest dan passthrough MediaTek berhasil. P2.2 lulus tiga siklus switch/restore pada dua software device dengan Hardware ID identik dan dua restart guest. Setelah satu BSOD manual, guest boot otomatis dan KD membaca `0xE2` dari kedua dump. Baseline A2DP host tetap cocok 9/9. Berikutnya, ambil baseline Microsoft dengan headset fisik. Jangan memuat driver eksperimen di laptop utama Axioo.

Penggunaan awal bersifat pribadi. Open-source merupakan opsi yang akan dievaluasi. Belum ada keputusan lisensi atau publikasi. Repository ini tidak menyertakan installer, source atau aset milik Bluetooth Goodies.
