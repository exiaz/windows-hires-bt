# Windows Audio Control · Desain interaksi

**31 Desember 2026.** UI yang sudah dibuat tetap dipakai: tampilan glass, flyout, rail ikon, kartu, segment, gambar headset, light dan dark mode. Yang berubah adalah isinya, dari codec satu headset menjadi output, input dan preset seluruh Windows. Teks UI berbahasa Inggris. Nama perangkat di contoh hanya ilustrasi.

Mockup interaktif: [mockup/audio-control.html](mockup/audio-control.html). Disetujui 31 Desember 2026 dan sudah diterapkan ke UI WPF.

## Prinsip

1. **Tujuan pertama terlihat dulu.** Flyout menjawab "suara keluar di mana" dan "mic mana yang dipakai" tanpa membuka settings.
2. **Klik berarti berlaku.** Memilih perangkat di flyout langsung mengganti Windows. Ini kebalikan dari UI lama, yang hanya menampilkan perangkat tanpa mengubah output.
3. **Yang tampil adalah hasil baca dari Windows.** Selama menunggu, baris yang dipilih menampilkan `Switching…`.
4. **Fitur yang belum ada tidak ditampilkan.** Rail hanya berisi halaman yang sudah berfungsi di versi itu.

## Tray flyout

Lebar tetap 382 px. Klik kiri membuka flyout. Klik kanan membuka menu output yang tersambung, preset, `Open settings` dan `Exit tray`. Output dan preset yang aktif diberi tanda centang. Menutup app tidak menghentikan audio.

```text
≋ Windows Audio Control

┌──────────────────────────────────┐
│ ● Output                         │
│ Headphones (WH950NB)      ⌄  [🎧]│
│ ▬▬▬▬▬▬▬▬▬▬▬▬▬○────  64      🔊   │
└──────────────────────────────────┘
  Input   Microphone Array   ⌄   🎙
  Calls   Same as output     ⌄

  [ Game ][ Discord ][ Zoom ][ OBS ][ Music ]
  Zoom applied                       Undo

  Settings  ›
```

- Tombol `⌄` membuka daftar perangkat di dalam flyout, dengan tanda centang di perangkat aktif.
- `Calls` menampilkan nama perangkat kalau berbeda dari output atau input. Ini satu-satunya petunjuk bahwa panggilan memakai perangkat lain.
- Baris `Undo` muncul setelah preset diterapkan dan hilang saat pengguna mengganti perangkat sendiri.
- Kalau preset lebih dari lima, sisanya ada di menu klik kanan dan halaman Presets.
- Output Bluetooth selalu menampilkan codec yang sedang dipakai, dengan atau tanpa add-on. Output kabel, USB dan HDMI tidak menampilkan codec. Lihat [Codec di kartu output](#codec-di-kartu-output).

## Settings

Ukuran 922×612, minimum lebar 430 px. Rail kiri 82 px berisi ikon dengan tooltip.

| Halaman | Isi | Versi |
|---|---|---|
| Home | Kartu output aktif, lalu kartu Input dan Calls, lalu semua perangkat dengan status `Active`, `Available`, `Not connected` atau `Disabled` | 0.2.0 |
| Presets | Daftar preset, editor, dan langkah sekali-saja untuk app terkait | 0.3.0 |
| Apps | Tiap app yang bersuara: ikon asli app itu, nama, volume, mute, pilihan perangkat | 0.4.0 |
| Equalizer | Output yang diedit, grafik respons, band, preamp, bypass | 0.5.0 |
| Codec | Halaman codec yang sekarang, hanya kalau add-on terpasang | Sudah ada |
| Diagnostics | Perangkat dan role, hasil perintah terakhir, versi. `Copy diagnostics` tetap lewat preview yang disamarkan | 0.2.0 |
| Settings | Buka saat login, tampilkan codec Bluetooth, pencarian gambar, gambar untuk output dan input, tombol Windows Sound settings. Bagian driver hanya kalau add-on terpasang | 0.2.0 |

### Pemakaian ulang UI yang ada

| Komponen sekarang | Menjadi |
|---|---|
| Kartu hero dengan nama dan gambar headset (`Hero`, `Artwork`, `Ripples`) | Kartu output aktif, dengan slider volume dan mute |
| Label status (`StatusPill`) | Status perangkat |
| Daftar headset di flyout dan `DevicesPage` (`DeviceRow`) | Daftar output dan input. Baris kedua berisi status, bukan nama driver |
| Segment `High quality` / `Low latency` (`Segment`) | Tombol preset. Segment lama pindah ke halaman Codec |
| Tiga kartu metrik: bitrate, sample rate, buffer | Pindah ke halaman Codec. Di Home diganti kartu Input dan Calls |
| Kartu codec (`CodecCard`) | Tetap di halaman Codec. Bentuknya dipakai juga untuk kartu preset |
| Banner service mati (`Offline`) | Hanya untuk add-on codec |
| `Apply`, `Reconnect now`, `Restore last working` | Tetap di halaman Codec |
| Pencarian gambar headset | Tetap, untuk output dan input yang modelnya dikenali. Perangkat lain memakai ikon speaker, headphone atau mic, atau gambar yang dipilih pengguna |

Yang benar-benar baru hanya slider volume, editor preset dan editor EQ.

### Jarak teks

Jarak minimum, diukur dari teks yang terlihat dan diperiksa otomatis oleh `mockup/check.cjs`:

| Tempat | Minimum |
|---|---|
| Dua baris teks yang bertumpuk | 4 px |
| Teks ke garis pemisah | 8 px |
| Teks ke sisi kiri dan kanan kotak atau tombol | 10 px |

### Ikon app

Preset dan halaman Apps memakai ikon asli dari app yang terpasang, bukan gambar buatan sendiri. App Store dan app biasa sama-sama didukung. App tanpa ikon yang bisa dibaca memakai simbol umum, dan `System sounds` memakai simbol lonceng.

### Presets

Editor memuat satu baris per bagian: Output, Volume, Input, Mic volume, Microphone (mute), Equalizer, Calls dan Call mic. Apps menyusul setelah versinya ada. Nilai awal tiap baris adalah `Don't change`. Kalau Calls berisi `Same as output`, Call mic menjadi `Same as input`, kecuali pengguna memilih mic lain. `Use current setup` mengisi preset dari keadaan Windows sekarang, jadi pengguna tidak perlu memilih satu per satu.

Preset Discord, Zoom dan OBS menampilkan satu kartu petunjuk, misalnya `In Zoom, open Settings › Audio and set Speaker and Microphone to "Same as System".`

### Equalizer

- Pilih output di atas, lalu profilnya. Profil bisa dipakai oleh lebih dari satu output.
- Tiap band berisi tipe, frekuensi, gain dan Q sebagai angka yang bisa diketik. Grafik memperlihatkan hasil gabungan. Titik di grafik bisa ditarik, tetapi semua fungsi harus bisa dicapai tanpa menariknya.
- `Bypass` selalu terlihat untuk membandingkan dengan suara asli.
- Preamp otomatis secara default dan menampilkan nilainya.

## Keadaan dan microcopy

### Inti app

| Kondisi | Teks UI | Perilaku |
|---|---|---|
| Berhasil ganti | `Output: WH950NB` | Tampil di flyout. Tanpa notifikasi Windows |
| Gagal ganti | `Windows did not switch the output. Still using Speakers.` | Tawarkan `Try again` dan `Open Windows sound settings` |
| Perangkat aktif hilang | `WH950NB disconnected. Now using Speakers.` | Tampilkan pilihan Windows, jangan memindahkan lagi |
| Tidak ada output | `No audio output found` | Tawarkan `Open Windows sound settings` |
| Perangkat preset tidak ada | `"Game" needs WH950NB, which is not connected. Nothing was changed.` | Tawarkan `Edit preset` |
| ID perangkat berubah | `Choose WH950NB again for this preset.` | Buka editor di baris itu |
| Preset gagal di tengah | `"Zoom" was not applied. Your previous setup is back.` | Sebut langkah yang gagal di Diagnostics |
| Mic headset Bluetooth dipilih bersama output-nya | `Using this headset's mic lowers music quality until the mic is closed.` | Peringatan saja, tidak menghalangi |
| App perlu dibuka ulang | `Restart Chrome to use this device.` | Di baris app itu |
| Equalizer APO belum ada | `The equalizer needs Equalizer APO, a separate free program.` | Jelaskan syaratnya, lalu tautan ke situsnya |
| EQ terlepas dari perangkat | `Equalizer is not active on this output.` | Tampilkan langkah memasangnya lagi |

Notifikasi Windows hanya untuk output atau preset yang dipilih dari menu klik kanan lalu gagal, karena saat itu flyout tidak terlihat.

### Codec di kartu output

Berlaku di flyout, Home, daftar perangkat dan tooltip tray.

| Kondisi | Teks UI |
|---|---|
| Codec terbaca dari Windows | `AAC`, `aptX` atau `SBC`, lalu `Bluetooth stereo`. Tanpa bitrate. Windows melaporkan angka untuk SBC, tetapi angkanya tampaknya termasuk overhead paket |
| LDAC lewat add-on | Logo LDAC dan bitrate. Logo Hi-Res hanya pada 96 kHz dan 990 kbps |
| Mic headset sedang dipakai | `Hands-free`, `Headset mic in use`, label `Call quality` |
| Add-on terpasang, belum ada audio | `Codec appears when audio plays` |
| Codec belum terbaca atau tidak dikenal. Misalnya app dibuka saat headset sudah tersambung: codec muncul setelah audio berhenti atau headset disambungkan lagi | `Codec unknown`, tanpa tombol |

Codec tidak pernah ditebak dari model headset. Windows hanya memberikannya ke proses administrator. Karena itu Setup mendaftarkan satu sesi ETW yang boleh dibaca, tetapi tidak boleh diubah, oleh user yang sedang masuk. App tidak meminta izin lagi. Lihat M1 di [ROADMAP.md](ROADMAP.md).

### Add-on codec

Teks ini dipakai UI dan test yang ada sekarang. Tidak berubah.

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

Notifikasi codec tidak muncul saat koneksi pertama, saat pengguna berpindah perangkat, atau saat hanya bitrate yang berubah. Preferensi codec disimpan per identitas perangkat, bukan nama. `Apply` hanya untuk perubahan yang tertunda, dan `Reconnect now` memerlukan klik pengguna karena memutus audio.

## Visual dan aksesibilitas

- Font Segoe UI Variable, ikon Segoe Fluent Icons, angka tabular untuk nilai yang berubah. Gaya bersama ada di [Glass.xaml](ui/WindowsHiResBt.App/Glass.xaml).
- Ikuti Light, Dark, Contrast themes dan pengaturan transparency Windows. Pakai surface solid kalau transparency mati. Jangan memakai warna sebagai satu-satunya pembeda status.
- Semua fungsi bisa dipakai dengan keyboard. Slider volume bergerak 2% per tombol panah. `Esc` menutup flyout dan mengembalikan fokus.
- Narrator membaca nama perangkat dan perannya, misalnya "WH950NB, output, active". Hasil ganti perangkat diumumkan sekali. Volume, bitrate dan grafik yang bergerak tidak diumumkan.
- Uji DPI 100/150/200%, text scaling, monitor ganda, taskbar auto-hide dan restart Explorer. Hasil sampai 0.1.8 ada di [CODEC_ROADMAP.md](CODEC_ROADMAP.md#p5--tray-dan-settings).

Rujukan: [Windows notification area](https://learn.microsoft.com/en-us/windows/desktop/uxguide/winenv-notification) dan [Windows accessibility checklist](https://learn.microsoft.com/en-us/windows/apps/design/accessibility/accessibility-checklist).
