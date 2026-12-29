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

**Berikutnya.** Lengkapi P0 (baseline audio Microsoft dan identifikasi USB UGREEN) serta siapkan target lab terisolasi sebelum P2, atau mulai prototipe UI Fluent P5 dengan data simulasi. Laptop Axioo adalah komputer utama dan satu-satunya target fisik saat ini. Jangan gunakan laptop tersebut untuk memuat driver eksperimen yang belum tervalidasi.

Penggunaan awal bersifat pribadi. Open-source merupakan opsi yang akan dievaluasi. Belum ada keputusan lisensi atau publikasi. Repository ini tidak menyertakan installer, source atau aset milik Bluetooth Goodies.
