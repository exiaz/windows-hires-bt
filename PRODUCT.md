# Windows Audio Control

Keputusan produk dari pemilik, 31 Desember 2026. Dokumen ini menggantikan arah 29 Desember 2026, saat driver Bluetooth LDAC masih menjadi produk utama dan namanya masih Windows Hi-res BT.

## Tujuan

Satu app kecil di tray untuk mengatur audio Windows. Pengguna mengganti output dan input dengan cepat, menyimpan kombinasinya sebagai preset per kegiatan (game, Discord, Zoom, OBS, musik), dan memberi tiap output EQ sendiri. Codec Bluetooth hi-res menjadi fitur tambahan.

Tiga janji yang tidak boleh dilanggar:

1. **Jalan di Windows 11 biasa.** Setup selalu meminta administrator, satu kali saat instalasi. Setelah itu app berjalan sebagai user biasa. Fitur inti tidak memerlukan driver, service, atau perubahan Secure Boot dan Memory Integrity.
2. **Tidak mengubah audio tanpa tindakan pengguna.** Tiap perubahan dari app bisa dibatalkan dengan `Undo`.
3. **Menampilkan keadaan yang sebenarnya.** Status dibaca kembali dari Windows setelah tiap perubahan, bukan ditebak dari tombol yang diklik.

## Kenapa arah berubah

Sejak update keamanan April 2026, [Windows Driver Policy](https://support.microsoft.com/en-us/windows/hardware/drivers/the-windows-driver-policy) hanya memuat kernel driver yang ditandatangani lewat program WHCP Microsoft, ditambah daftar driver lama yang diizinkan. Tidak ada pengecualian per driver. `WhbtBth.sys` belum memenuhi syarat itu, jadi tidak bisa dipakai di laptop utama maupun dibagikan. Mengganti output, preset dan EQ tidak memerlukan kernel driver.

## Skenario yang harus berhasil

1. **Ganti output.** Klik ikon tray, pilih `WH950NB`. Audio pindah dan flyout menunjukkan output yang benar-benar aktif.
2. **Main game sambil Discord.** Pilih preset `Game`. Game dan suara teman masuk ke headphone, mic laptop tetap dipakai supaya headset Bluetooth tidak turun ke mode Hands-Free.
3. **Meeting Zoom.** Pilih preset `Zoom`. Output, input dan volume mic berubah sekaligus. Setelah meeting, `Undo` mengembalikan keadaan sebelumnya.
4. **Rekam atau stream dengan OBS.** Pilih preset `OBS`. Output yang direkam dan mic sudah benar sebelum rekaman dimulai.
5. **Dengar musik.** Pilih preset `Music`. Output pindah ke headphone dan EQ headphone itu ikut aktif.
6. **Perangkat preset tidak tersambung.** App menyebut perangkat yang hilang dan tidak mengubah apa pun.
7. **Call memakai perangkat yang salah.** Windows menyimpan default khusus panggilan secara terpisah. App menampilkannya, jadi pengguna bisa melihat dan memperbaikinya.

## Fitur dan versi

| Fitur | Versi | Cara kerja dan batas |
|---|---|---|
| Ganti output, input, dan perangkat call | 0.2.0 | Mengubah default Windows untuk semua app. Volume dan mute untuk perangkat aktif |
| Codec yang dipakai headset Bluetooth | 0.2.0 | Tampil di samping nama headset, tanpa add-on. Izinnya diberikan lewat Setup. Terbukti terbaca dari ETW saat headset tersambung. Pembacanya ada di 0.1.16 dan terbukti dengan WH950NB (SBC) |
| Gambar output dan input | 0.2.0 | Dicari dari nama model di iFixit, lalu Wikimedia Commons. Tidak semua model ada, jadi gambar bisa dipilih sendiri |
| Setup tanpa service dan driver | 0.2.0 | Wajib administrator. Instalasi default hanya berisi app. Add-on codec dipilih terpisah |
| Preset | 0.3.0 | Diterapkan dengan satu klik, bisa di-`Undo`. Pengguna bisa mengubah, menambah dan menghapus preset |
| Mixer per app | 0.4.0 | Volume dan mute tiap app yang sedang bersuara, dengan ikon asli app itu |
| Output dan input per app | 0.4.0 | Contoh: musik ke speaker, game ke headphone. Beberapa app baru pindah setelah dibuka ulang |
| PEQ per output | 0.5.0 | Tiap output punya profil EQ sendiri, atau satu profil untuk semua output. Memerlukan Equalizer APO yang dipasang pengguna |
| Codec Bluetooth hi-res (add-on) | Ditahan | LDAC dan SBC lewat driver sendiri. Hanya untuk lab sampai ada jalur signing |

Urutan kerja dan syarat lulus tiap versi ada di [ROADMAP.md](ROADMAP.md).

## Preset

Satu preset boleh berisi output, input, speaker dan mic call, volume, volume mic, mute mic dan profil EQ. Volume dan mute mic berlaku untuk input, bukan untuk mic call yang dipilih terpisah. Aturan per app belum bisa disimpan di preset. Tiap bagian boleh dibiarkan `Don't change`. Preset disimpan per perangkat Windows, bukan per nama, jadi dua headset dengan nama sama tidak tertukar.

App datang dengan lima preset kosong. Pengguna memilih perangkatnya sekali.

| Preset | Saran isi | Diatur sekali di app itu |
|---|---|---|
| `Game` | Output headphone, input mic laptop, EQ game | Biarkan output game di default Windows |
| `Discord` | Output dan perangkat call sama, volume mic tersimpan | Voice & Video: Input dan Output `Default` |
| `Zoom` | Output dan perangkat call sama, volume mic tersimpan, tanpa EQ | Audio: Speaker dan Microphone `Same as System` |
| `OBS` | Output yang ingin direkam, mic rekaman | Desktop Audio dan Mic/Aux `Default` |
| `Music` | Output headphone atau speaker, input tidak diubah, EQ musik | Tidak ada |

Preset mengatur Windows, bukan pengaturan di dalam app lain. Kalau Discord, Zoom atau OBS sudah dikunci ke satu perangkat, preset tidak berpengaruh pada app itu. Karena itu layar preset menampilkan langkah di kolom ketiga.

- **Discord.** Kontrol langsung lewat [Discord RPC](https://docs.discord.com/developers/topics/rpc) memerlukan persetujuan Discord, dan pengaturannya kembali seperti semula saat app pengontrol terputus. Tidak dipakai.
- **OBS.** [obs-websocket](https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md) bisa mengubah pengaturan sebuah input. Ini kandidat setelah 0.3.0, bukan bagian versi pertama.

Preset tidak aktif sendiri saat sebuah app dibuka. Itu kandidat setelah preset manual terbukti stabil.

## PEQ per output

**Bisa dikerjakan tanpa signed driver dari kita, dengan satu syarat.** Efek audio Windows (APO) berjalan di user mode, jadi tidak terkena Windows Driver Policy. Tetapi APO buatan sendiri tetap harus [ditandatangani Microsoft lewat Hardware Dev Center](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/deploying-audio-processing-objects). Kita tidak membuat APO.

App kita menjadi panel untuk [Equalizer APO](https://sourceforge.net/projects/equalizerapo/), program open-source yang dipasang terpisah oleh pengguna. App hanya menulis file konfigurasinya. Isi versi pertama: preamp, sampai 10 band (peak, low shelf, high shelf), grafik respons, bypass, dan profil per output.

Hal yang harus diketahui pengguna sebelum memasangnya:

- Installer Equalizer APO mematikan pemeriksaan signature untuk efek audio di Windows (`DisableProtectedAudioDG`). Secure Boot dan Memory Integrity tidak berubah. App yang memakai proteksi DRM mungkin berperilaku lain. App kita tidak pernah mengubah pengaturan ini.
- EQ berlaku per output, bukan per app. Audio exclusive mode dan ASIO melewatinya.
- Update Windows atau driver audio bisa melepas EQ dari perangkat. App harus mendeteksinya dan menampilkan cara memperbaikinya.

Fitur ini baru dibuat setelah lulus uji kelayakan di laptop pemilik. Kalau tidak lulus, sisa app tetap berjalan tanpa EQ.

## Codec Bluetooth hi-res sebagai add-on

Encoder LDAC dan SBC, service, driver dan UI codec yang sudah dibuat tetap disimpan. Halaman codec hanya muncul kalau add-on terpasang. Pekerjaan driver berhenti sampai ada jalur signing yang layak. Riwayat, daftar headset uji dan hasil lab ada di [CODEC_ROADMAP.md](CODEC_ROADMAP.md).

Tanpa add-on, headset Bluetooth tetap memakai codec bawaan Windows. USB transmitter dengan encoder LDAC sendiri muncul sebagai perangkat USB audio biasa, jadi bisa dipilih, dimasukkan ke preset dan diberi EQ seperti output lain.

## Tidak dikerjakan

| Fitur | Alasan |
|---|---|
| Channel terpisah Game, Chat, Media dengan EQ sendiri dan ChatMix seperti Sonar | Memerlukan perangkat audio virtual, yang berarti kernel driver dengan signature Microsoft |
| Virtual mic, noise suppression, streamer mix | Alasan yang sama |
| EQ berbeda per app pada output yang sama | Memerlukan perangkat audio virtual atau injeksi ke app lain |
| AAC atau aptX buatan sendiri, LE Audio | Sudah ditangani Windows dan driver radio |
| Pemutar musik, perekam, akun, cloud | Di luar tujuan |

## Batas

- Windows 11 x64. Laptop uji utama Axioo Mybook Hype 5 AMD X6. UI berbahasa Inggris.
- Windows tidak menyediakan API resmi untuk mengganti default device atau output per app. App memakai antarmuka internal Windows yang juga dipakai SoundSwitch dan sejenisnya. Update Windows bisa merusaknya, jadi app memeriksa hasil tiap perubahan dan menyediakan jalan ke Windows Settings.
- FiiO BR13 dikecualikan atas permintaan pemilik, termasuk sebagai alat ukur.
- Data app tersimpan lokal. Satu-satunya akses internet adalah pencarian gambar perangkat di iFixit dan Wikimedia Commons. App hanya mengirim nama model: model Bluetooth yang dikenali, atau nama produk dari perangkat USB. Nama yang diketik pengguna tidak dikirim. Pencarian bisa dimatikan di Settings.

## Keputusan yang masih terbuka

| Keputusan | Kapan diperlukan |
|---|---|
| Menerima syarat Equalizer APO di laptop utama | Sebelum uji kelayakan PEQ (M5) |
| Memeriksa nama "Windows Audio Control" terhadap pedoman merek Microsoft, karena diawali kata Windows | Sebelum binary dibagikan (M6) |
| Membuka lagi atau menutup jalur codec | Saat ada jalur signing WHCP yang layak |
