# Windows Hi-res BT

Rencana pengembangan driver A2DP Source independen untuk Windows 11 x64. Tujuannya agar seluruh audio PC bisa memakai LDAC pada headset yang mendukungnya, dengan kontrol kualitas dan latency per perangkat.

**Status 29 Desember 2026 · P1 offline.** Audit dan dua build user mode kandidat selesai. Tes lokal tersedia di `tests/`. Pemeriksaan strict RTP masih gagal pada 88,2 dan 96 kHz. Belum ada driver project yang dimuat atau hasil uji streaming Bluetooth.

| Dokumen | Kapan digunakan |
|---|---|
| [PRODUCT.md](PRODUCT.md) | Menentukan fitur, prioritas, perangkat dan batas versi pertama |
| [DESIGN.md](DESIGN.md) | Merancang tray dan settings Windows 11 Fluent dalam bahasa Inggris |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Menilai jalur PCM, AVDTP, encoder, keamanan dan kelayakan driver |
| [P1_AUDIT.md](P1_AUDIT.md) | Melihat hasil REA, keputusan adaptasi per komponen dan cara mengulang tes |
| [ROADMAP.md](ROADMAP.md) | Menjalankan fase berikut, mencatat bukti dan menentukan kapan harus berhenti |

**Berikutnya di P1b.** Uji clock RTP berbasis sample rate dan kontinuitas saat pengaturan berubah. Baseline audio Microsoft dan identifikasi USB UGREEN di P0 tetap terbuka. Laptop Axioo adalah komputer utama dan satu-satunya target fisik saat ini. Jangan gunakan laptop tersebut untuk memuat driver eksperimen yang belum tervalidasi.

Penggunaan awal bersifat pribadi. Open-source merupakan opsi yang akan dievaluasi. Belum ada keputusan lisensi atau publikasi. Repository ini tidak menyertakan installer, source atau aset milik Bluetooth Goodies.
