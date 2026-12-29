# Windows Hi-res BT

Rencana pengembangan driver A2DP Source independen untuk Windows 11 x64. Tujuannya agar seluruh audio PC bisa memakai LDAC pada headset yang mendukungnya, dengan kontrol kualitas dan latency per perangkat.

**Status 29 Desember 2026 · PLANNED.** Repository ini berisi spesifikasi dan rencana uji. Belum ada executable, driver, installer atau hasil uji streaming. Nama folder lokal tetap `LDAC Codec`.

| Dokumen | Kapan digunakan |
|---|---|
| [PRODUCT.md](PRODUCT.md) | Menentukan fitur, prioritas, perangkat dan batas versi pertama |
| [DESIGN.md](DESIGN.md) | Merancang tray dan settings Windows 11 Fluent dalam bahasa Inggris |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Menilai jalur PCM, AVDTP, encoder, keamanan dan kelayakan driver |
| [ROADMAP.md](ROADMAP.md) | Menjalankan fase berikut, mencatat bukti dan menentukan kapan harus berhenti |

**Mulai dari P0.** Identifikasi USB UGREEN saat tersedia dan ukur audio dengan driver Microsoft. P1 dapat berjalan offline tanpa dongle. Laptop Axioo adalah komputer utama dan satu-satunya target fisik saat ini. Jangan gunakan laptop tersebut untuk memuat driver eksperimen yang belum tervalidasi.

Penggunaan awal bersifat pribadi. Open-source merupakan opsi yang akan dievaluasi. Belum ada keputusan lisensi atau publikasi. Repository ini tidak menyertakan installer, source atau aset milik Bluetooth Goodies.
