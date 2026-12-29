# Windows Hi-res BT · Desain interaksi

**Arah yang disetujui, 29 Desember 2026.** Windows 11 Fluent, tray ringkas, settings per perangkat dan seluruh UI dalam bahasa Inggris. Susunan, label dan ukuran di bawah adalah usulan awal. Contoh angka dan nama perangkat adalah data ilustrasi.

## Tray

Klik kiri membuka flyout pada monitor tempat tray berada. Klik kanan menyediakan `Open settings` dan `Exit tray`. Menutup tray tidak memutus audio. Gunakan ikon yang dapat dibaca pada ukuran kecil dan tooltip yang memuat perangkat serta status.

```text
EDIFIER WH950NB                         >
Streaming · LDAC
48 kHz · 660 kbps target · Auto

[ High quality ]    [ Low latency ]

Device settings                         >
```

Baris pertama membuka daftar perangkat. Tampilkan endpoint output Windows yang sedang dipantau. Memilih perangkat untuk diedit tidak mengubah default output. Jika pengguna ingin mengubah output, gunakan tindakan eksplisit `Open Windows sound settings`. Flyout tidak memuat grafik, installer atau daftar seluruh parameter.

## Device settings

Daftar perangkat berada di kiri pada jendela lebar. Gunakan navigasi satu kolom dengan tombol Back pada jendela sempit. Pertahankan posisi fokus saat daftar berubah. Konten utama mengikuti urutan berikut.

| Bagian UI | Informasi atau tindakan |
|---|---|
| Current status | Nama perangkat, status koneksi, driver terikat dan codec yang aktif. Tampilkan bitrate target terpisah dari throughput terukur. |
| Listening profile | High quality atau Low latency. Deskripsi singkat menjelaskan kompromi buffering. Nonaktifkan kontrol jika jalur Windows tidak mendukungnya. |
| Codec preferences | Pilihan yang kompatibel, Auto bitrate untuk LDAC dan sample rate. Tampilkan alasan jika kemampuan hilang karena mode koneksi atau status belum diketahui. |
| Driver | Windows default atau Windows Hi-res BT. Tindakan terpisah untuk Switch driver dan Restore Windows driver. Jelaskan potensi putus audio, target perubahan dan kebutuhan elevation. |
| Diagnostics | Format PCM, encoder rate, perubahan bitrate, underrun, waktu sesi dan alasan fallback jika diketahui. Copy diagnostics hanya setelah preview yang menyamarkan identitas. |

Simpan preferensi per identitas perangkat, bukan nama tampilan. Gunakan `Apply` hanya untuk perubahan yang tertunda. `Reconnect now` memerlukan tindakan pengguna jika akan memutus audio. Batalkan perubahan jika target berganti saat dialog terbuka. Perubahan profil yang bisa diterapkan langsung tidak perlu tombol kedua.

## Keadaan dan microcopy

| Kondisi | Contoh UI | Perilaku |
|---|---|---|
| Tidak ada output Bluetooth | `No Bluetooth audio device connected` | Tawarkan `Open Bluetooth settings`. Jangan tampilkan data sesi sebelumnya. |
| Terhubung tanpa audio | `Connected · Idle` | Pisahkan preferensi codec dari data streaming. |
| Driver Microsoft tanpa telemetri | `Windows default · Active codec unknown` | Jangan menyimpulkan AAC dari spesifikasi produk. |
| Menunggu renegosiasi | `LDAC requested · Reconnect required` | Codec lama tetap terlihat bila masih streaming. |
| Bitrate turun | `LDAC · 330 kbps target · Auto` | Perbarui flyout saja. |
| Codec berubah | `WH950NB switched from LDAC to SBC` | Kirim satu notifikasi setelah streaming baru terkonfirmasi. Tambahkan alasan jika terukur. |
| HFP aktif | `Hands-free audio active` | Jelaskan bahwa stereo bisa kembali setelah panggilan berakhir. |
| Service gagal | `Audio service unavailable` | Hentikan angka live yang kedaluwarsa. Tawarkan `Retry` dan akses pemulihan terpisah. |

Jangan memicu notifikasi saat koneksi pertama, saat pengguna berpindah perangkat, atau saat hanya bitrate yang berubah. Deduplicate berdasarkan transisi sesi. Hormati pengaturan notifikasi Windows. Jika notifikasi diblokir, perubahan tetap terbaca di Current status.

## Visual dan aksesibilitas

- Gunakan Segoe UI Variable, system accent, ikon Fluent dan control native. Utamakan nama perangkat dan codec. Gunakan angka tabular untuk metrik yang berubah.
- Ikuti Light, Dark, Contrast themes dan pengaturan transparency Windows. Gunakan surface solid jika efek material dimatikan. Jangan memakai warna sebagai satu-satunya pembeda status.
- Uji keyboard, Esc, Narrator, focus restore, DPI 100/150/200%, text scaling, monitor ganda, taskbar auto-hide dan restart Explorer. Hindari pengumuman screen reader setiap kali bitrate bergerak.
- Kandidat UI adalah WinUI 3 dengan interop tray Win32. Validasi deployment, keyboard focus dan posisi flyout pada prototipe sebelum menetapkan framework.

Rujukan desain memakai [Windows notification area](https://learn.microsoft.com/en-us/windows/desktop/uxguide/winenv-notification) dan [Windows accessibility checklist](https://learn.microsoft.com/en-us/windows/apps/design/accessibility/accessibility-checklist).
