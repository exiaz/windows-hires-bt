# Windows Hi-res BT

Rencana pengembangan driver A2DP Source independen untuk Windows 11 x64. Tujuannya agar seluruh audio PC bisa memakai LDAC pada headset yang mendukungnya, dengan kontrol kualitas dan latency per perangkat.

**Status 29 Desember 2026 · P1 offline & P2.1 offline selesai, toolchain WDK + VirtualBox lab siap.** Adapter streaming [ldac_stream.h](src/ldac_stream.h) dan [sbc_stream.h](src/sbc_stream.h) serta resolver PnP per-instance [device_binding.h](src/device_binding.h) + CLI read-only [pnp_probe.cpp](tools/pnp_probe.cpp) lulus seluruh 5/5 suite CTest (`protocol`, `stream_tests`, `binding_tests`, `packets --strict-rtp` 0/32 selisih, dan `continuity` `>= 0,99992`). WDK `10.0.28000.2526` + VS WDK/Spectre lulus uji compile offline KMDF/ACX (`Inf2Cat` 0 error), dan `Oracle VirtualBox 7.2.24` (`D:\DevHome\vms`) + `WinDbg` sudah terpasang. Belum ada driver project yang dimuat ke host maupun guest VM.

| Dokumen | Kapan digunakan |
|---|---|
| [PRODUCT.md](PRODUCT.md) | Menentukan fitur, prioritas, perangkat dan batas versi pertama |
| [DESIGN.md](DESIGN.md) | Merancang tray dan settings Windows 11 Fluent dalam bahasa Inggris |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Menilai jalur PCM, AVDTP, encoder, keamanan dan kelayakan driver |
| [P0_BASELINE.md](P0_BASELINE.md) | Melihat baseline host Axioo, kesiapan WDK/lab dan matriks kolisi PnP `0x110B` |
| [P1_AUDIT.md](P1_AUDIT.md) | Melihat hasil REA, keputusan adaptasi per komponen dan cara mengulang tes |
| [ROADMAP.md](ROADMAP.md) | Menjalankan fase berikut, mencatat bukti dan menentukan kapan harus berhenti |

**Checkpoint 30 Desember 2026.** Windows 11 Enterprise LTSC Evaluation sudah mencapai desktop di `Win11-BT-Lab`. VirtualBox tertahan saat shutdown pertama. Lanjutkan dari [checkpoint lab P0](P0_BASELINE.md#4-item-p0-yang-masih-terbuka) sebelum pengujian P2. CLI read-only `pnp_probe --verify-baseline PATH` dapat memeriksa pemulihan binding. Fokus radio saat ini adalah MediaTek. USB UGREEN dilewati. Jangan memuat driver eksperimen di laptop utama Axioo.

Penggunaan awal bersifat pribadi. Open-source merupakan opsi yang akan dievaluasi. Belum ada keputusan lisensi atau publikasi. Repository ini tidak menyertakan installer, source atau aset milik Bluetooth Goodies.
