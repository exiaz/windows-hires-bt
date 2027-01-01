# Windows Audio Control · Grand plan

**1 Januari 2027.** Rencana untuk arah baru di [PRODUCT.md](PRODUCT.md). Rencana lama untuk driver LDAC (P0–P6) dan semua hasil ujinya pindah ke [CODEC_ROADMAP.md](CODEC_ROADMAP.md).

## Posisi sekarang

| Bagian | Keadaan |
|---|---|
| UI tray, flyout dan settings | Mockup yang disetujui sudah diterapkan. Home mempertahankan speaker dan mic Calls yang dipilih terpisah saat perangkat utama sempat sama |
| Setup, upgrade, uninstall | Upgrade sampai 0.1.16 lulus di laptop utama tanpa add-on, service atau driver codec. Setup meminta administrator, tray berjalan sebagai user biasa. Instalasi, repair, upgrade dari 0.1.8 dan uninstall 0.1.10 lulus 46/46 checks di VM |
| Baca daftar perangkat audio | Ada dan tersambung ke UI. Hasil baca di laptop pemilik benar |
| Gambar perangkat dan ikon asli app | Ada dan tersambung ke UI untuk output, input dan app |
| Ganti output, input, call dan perangkat per app | `--live-audio` lulus di Win11-BT-Lab dan laptop utama. Routing PowerShell dan Reset all diuji di VM. Pilihan Calls di Home diuji di laptop utama |
| Preset, mixer, PEQ | Code ada dan lulus test dengan audio tiruan. PEQ belum diuji dengan Equalizer APO asli, jadi gerbang M5 masih berlaku. Preset menyimpan volume mic dan mic Calls sejak commit setelah 0.1.16. Ini baru diuji dengan audio tiruan. Aturan per app belum bisa disimpan di preset |
| Codec headset tanpa add-on | Terbukti bisa dibaca dari ETW saat headset tersambung (SBC pada WH950NB). Pembacanya ada di 0.1.16. SBC terbukti tampil di app dengan WH950NB. AAC dan aptX baru diuji dengan event tiruan di VM |
| Driver LDAC | Ditahan. Tidak bisa dimuat di Windows biasa tanpa signature Microsoft |

## Urutan

UI dan code M2 sampai M5 ditulis sekaligus pada 31 Desember 2026 supaya seluruh mockup tersambung. Sebagian syarat M2 sudah diuji di VM. Tahap M2 sampai M5 belum lulus sepenuhnya.

Tiap tahap menghasilkan versi yang bisa dipakai sendiri. Tahap berikutnya tidak dimulai sebelum syarat lulusnya terpenuhi.

| Tahap | Hasil | Versi |
|---|---|---|
| M1 | Bukti bahwa mengganti perangkat bisa dilakukan dan dikembalikan | – |
| M2 | Switcher output, input dan call. Setup tanpa service dan driver | 0.2.0 |
| M3 | Preset Game, Discord, Zoom, OBS, Music | 0.3.0 |
| M4 | Mixer dan perangkat per app | 0.4.0 |
| M5 | PEQ per output | 0.5.0 |
| M6 | Rilis publik | 1.0.0 |
| Codec | Add-on LDAC/SBC, ditahan | – |

## M1 · Uji kelayakan switching

**31 Desember 2026 · Lulus di VM.** Dengan VB-CABLE dan High Definition Audio, `--live-audio` lulus 345/345 checks di desktop non-admin. Output, input, call output dan call input masing-masing berhasil 20 kali ganti dan kembali. Keenam default Windows cocok setelah tiap langkah dan kembali ke keadaan awal. Dari klik di Windows Settings sampai nama output di Home berubah perlu 509 ms ke CABLE Input dan 300 ms kembali ke Speakers. Ini waktu respons UI di guest.

**1 Januari 2027 · Switching lulus di laptop utama, 0.1.11.** Setelah 20 putaran per role pada uji sebelumnya, uji dari Windows Settings mengonfirmasi Home mengikuti output dalam 220 dan 208 ms serta input dalam 213 dan 181 ms. Calls tetap terpisah. Keenam default dan level kembali sama dengan awal.

**Playback dan aplikasi.** Di VM, Edge mengikuti default dalam 20/20 putaran. Di laptop utama, Edge lulus 3/3 checks, OBS Desktop Audio mengikuti 3/3 putaran, Zoom mengikuti output utama dengan mic tetap, dan Discord mengikuti kedua perangkat Calls. Uji XAudio2 lulus 3/3 checks. Game nyata masih terbuka. Lihat [catatan uji](P0_BASELINE.md) untuk mode setiap aplikasi dan batas pengukuran.

Windows tidak punya API resmi untuk mengganti default device, jadi ini risiko terbesar dan diuji paling awal. Detail teknis ada di [ARCHITECTURE.md](ARCHITECTURE.md).

1. Lengkapi interop Core Audio di `WindowsHiResBt.Core`. Membaca perangkat dan app sudah ada. Tambahkan: dengar notifikasi, ganti default untuk ketiga role, serta atur dan hapus perangkat per app.
2. Tambah mode uji `--live-audio` di project test. Mode ini mencatat keadaan awal, mengganti, membaca kembali, lalu mengembalikan keadaan awal, juga saat terjadi error.
3. Jalankan di `Win11-BT-Lab`, lalu di Axioo. Uji di Axioo mengubah default device selama beberapa detik, jadi perlu izin pemilik lebih dulu.
4. Catat perilaku app yang sedang berjalan saat default berubah: satu browser, satu game, Discord, Zoom, OBS.
5. Baca codec Bluetooth yang aktif dari ETW provider `Microsoft.Windows.Bluetooth.BthA2dp` (`8776ad1e-5022-4451-a566-f47e708b9075`), dengan hak administrator dan headset asli. Setup sudah administrator, jadi pembacanya didaftarkan satu kali saat instalasi. Setup mendaftarkan sesi ETW yang hanya bisa dibaca user, jadi tidak perlu scheduled task atau service. Terbukti pada 1 Januari 2027: `AvdtpSetConfigInfo` memberi codec saat headset tersambung, dan `A2dpStreaming` saat audio berhenti. Pembacanya ada di 0.1.16 dan terbukti dengan WH950NB (SBC).

**Lulus** bila 20 kali ganti dan kembali berhasil untuk tiap role tanpa admin, hasil baca selalu cocok, keadaan akhir sama dengan awal, dan perubahan dari Windows Settings terbaca dalam satu detik.

**Kalau gagal:** kalau codec tidak terbaca, UI menampilkan `Codec unknown` dan tahap lain tetap jalan. Untuk default device, berhenti dan bahas ulang produknya, karena app hanya bisa membuka Windows Settings. Kalau hanya perangkat per app yang gagal, M2 dan M3 tetap jalan dan M4 hanya berisi mixer.

## M2 · Switcher (0.2.0)

**1 Januari 2027 · Target dua klik tercapai di laptop utama, 0.1.12.** Menu klik kanan tray sekarang memuat output yang tersambung di atas preset, dengan tanda centang di perangkat aktif. Klik kanan lalu pilih perangkat sudah cukup. Empat perpindahan dengan klik mouse asli lulus dan Calls tetap terpisah. Kalau ikon ada di area tersembunyi Windows, membuka area itu menambah satu klik. Lewat flyout tetap perlu tiga tindakan. Lihat [hasil uji](P0_BASELINE.md). Output, input, Calls, volume dan kedua mute sesuai hasil baca Windows.

**1 Januari 2027 · Headset Bluetooth fisik, 0.1.14.** Tiga siklus putus dan sambung serta peringatan mic lulus dengan EDIFIER WH950NB. Ganti output lulus 18 dari 19, dan satu kegagalan belum terjelaskan. Dua cacat yang ditemukan, yaitu pilihan Calls terpisah yang hilang dan pesan headset putus yang cepat terhapus, sudah diperbaiki di 0.1.15 dan terbukti di app terpasang. Mematikan headset secara fisik belum diuji. Lihat [hasil uji](P0_BASELINE.md).

**Recovery di laptop utama, 0.1.11.** Satu restart Windows Audio dan satu siklus sleep/resume lulus. Tray tetap berjalan tanpa dibuka ulang. Home mengikuti perubahan perangkat dari aplikasi dan dari luar. Uji ulang `--live-audio` lulus 356/356 checks. Lihat [hasil recovery](P0_BASELINE.md).

**31 Desember 2026 · Setup 0.1.11, laptop utama.** Pada 0.1.10, speaker dan mic Calls ikut berpindah setelah perangkat utama sempat sama. Perbaikan di 0.1.11 lulus uji Home untuk pilihan terpisah, `Same as output` dan kedua kombinasi campuran. Konfigurasi awal laptop sudah dipulihkan. [Hasil uji](P0_BASELINE.md) mencakup upgrade tanpa add-on dan 20 putaran per role.

**31 Desember 2026 · Setup 0.1.10, build uji lokal.** Instalasi baru dan repair tanpa add-on lulus di Win11-BT-Lab. Upgrade dari 0.1.8 mempertahankan service dan recovery tools. Setelah Windows Audio di-restart di guest, Home kembali menampilkan Speakers dan Microphone. [Catatan lab](P0_BASELINE.md) memuat hasil dan batas uji. Penyambungan ulang headset fisik, sleep/resume dan pembacaan codec masih terbuka. Setup belum memiliki tanda tangan Authenticode.

- **Flyout.** Pilih output, input dan perangkat call, volume dan mute output aktif, mute mic. Memakai kartu, daftar dan tombol yang sudah ada sesuai [DESIGN.md](DESIGN.md).
- **Codec.** Tiap output Bluetooth menampilkan codec yang dipakai, juga tanpa add-on.
- **Home.** Semua perangkat beserta statusnya, termasuk default call yang berbeda dari output.
- **App tanpa service.** Bagian audio berjalan di proses app. Banner `Audio service unavailable` hanya muncul kalau add-on codec terpasang.
- **Setup.** Instalasi baru hanya memasang app dan uninstaller. Service, tool dan driver codec menjadi pilihan add-on yang mati secara default. Upgrade dari 0.1.x mempertahankan pilihan lama.
- **Peringatan mic Bluetooth.** Kalau output dan input adalah headset Bluetooth yang sama, jelaskan bahwa kualitas musik turun selama mic aktif.

**Lulus** bila:

- ganti output dari tray selesai dalam dua klik dan flyout menampilkan hasil yang dibaca dari Windows,
- headset dicabut, dimatikan atau tersambung lagi tanpa membuat app crash atau menampilkan data lama,
- hasil tetap benar setelah sleep/resume dan setelah service audio Windows di-restart,
- instalasi baru tidak membuat service dan tidak meminta apa pun selain admin untuk Setup,
- upgrade dari 0.1.8 lulus di VM, termasuk nama dan shortcut baru.

## M3 · Preset (0.3.0)

- Lima preset awal, editor preset, `Undo`, dan pilihan preset di flyout serta menu klik kanan tray.
- Periksa semua perangkat sebelum mengubah apa pun. Kalau satu perangkat tidak ada, tidak ada yang diubah.
- Kalau satu langkah gagal di tengah, kembalikan langkah sebelumnya dan sebutkan langkah yang gagal.
- Layar preset menampilkan pengaturan sekali-saja untuk Discord, Zoom dan OBS.

**Lulus** bila `Undo` mengembalikan keadaan yang sama persis, preset tetap benar setelah headset di-pair ulang atau pengguna diberi tahu untuk memilih lagi, dan tabel ini terisi dari uji nyata:

| App | Pengaturan di app | Ikut pindah saat berjalan? | Perlu keluar-masuk call? | Role yang dipakai |
|---|---|---|---|---|
| Game (minimal dua) | Default | Belum diuji | – | Belum diuji |
| Discord | `Default` | Belum diuji | Belum diuji | Belum diuji |
| Zoom | `Same as System` | Belum diuji | Belum diuji | Belum diuji |
| OBS | `Default` | Belum diuji | – | Belum diuji |

## M4 · Per app (0.4.0)

- Daftar app yang sedang bersuara dengan volume dan mute.
- Pilih output atau input untuk satu app, dengan `Reset` untuk kembali ke default Windows. Aturan ini bisa masuk ke preset.
- Tandai app yang perlu dibuka ulang. Windows menyimpan aturan per file program, bukan per jendela, jadi UI menyebutnya "app", bukan "window".

**Lulus** bila aturan bertahan setelah app dan Windows di-restart, `Reset` menghapusnya tanpa sisa, dan app yang tidak mendukungnya ditandai jelas.

## M5 · PEQ per output (0.5.0)

**Gerbang dulu, UI belakangan.** Pemilik memasang Equalizer APO setelah membaca syaratnya di [PRODUCT.md](PRODUCT.md). Uji di Axioo dengan file konfigurasi yang ditulis tangan:

1. EQ terdengar di speaker laptop dan di satu headset Bluetooth, dan hanya di output yang dipilih.
2. Respons cocok dengan filter dalam ±1 dB. VB-Audio Virtual Cable yang sudah terpasang bisa dipakai sebagai alat ukur digital, dengan input yang dibandingkan terhadap output.
3. Perubahan file terdengar tanpa membuka ulang app pemutar.
4. App DRM yang dipakai pemilik dan mic tetap berfungsi. Ada [laporan masalah mic](https://sourceforge.net/p/equalizerapo/tickets/363/) dan [EQ tanpa efek](https://sourceforge.net/p/equalizerapo/tickets/365/) di Windows terbaru.
5. Uninstall Equalizer APO mengembalikan audio seperti semula.

Setelah gerbang lulus: editor sampai 10 band dengan grafik respons, preamp otomatis supaya tidak clipping, bypass, profil per output, dan profil EQ di preset. App mendeteksi Equalizer APO yang belum terpasang atau terlepas dari perangkat.

**Lulus** bila mengganti output ikut mengganti EQ, konfigurasi yang dibuat pengguna di luar app tidak berubah, dan bypass mengembalikan suara asli.

**Kalau gerbang gagal:** PEQ ditunda, sisa app tetap dirilis. Jalan cadangan yang belum diuji adalah kabel virtual pihak ketiga yang sudah bertanda tangan: app menangkap audio dari kabel itu, memberi EQ, lalu memutarnya ke output asli. Itu menambah latency, memerlukan app selalu berjalan, dan perlu izin lisensi dari pembuat kabelnya.

## M6 · Rilis publik

- Uji aksesibilitas yang masih terbuka: text scaling, suara Narrator, monitor fisik.
- Teks lisensi dan NOTICE pihak ketiga di paket. Paket inti tanpa codec tidak membawa kode LDAC.
- Periksa nama produk terhadap pedoman merek Microsoft.
- Putuskan code signing untuk app dan Setup supaya SmartScreen tidak memperingatkan pengguna. Ini sertifikat program biasa, bukan signing driver.
- Rilis di GitHub hanya setelah pemilik menyetujui.

## Add-on codec

Pekerjaan driver berhenti di hasil 31 Desember 2026: SBC ke Galaxy Buds3 FE lulus di VM, LDAC belum pernah diuji di headset asli. Kode dan test tetap dijaga agar tetap lulus build, tanpa fitur baru.

Dibuka lagi kalau pemilik memutuskan menempuh signing WHCP, yang memerlukan sertifikat EV, akun Hardware Dev Center dan uji HLK. Rinciannya ada di [CODEC_ARCHITECTURE.md](CODEC_ARCHITECTURE.md#signing-dan-distribusi).

## Risiko utama

| Risiko | Penanganan |
|---|---|
| Update Windows mengubah antarmuka internal untuk mengganti perangkat | Semua panggilan lewat satu file, dibaca kembali, dan jatuh ke tombol `Open Windows sound settings`. Jalankan `--live-audio` setelah tiap update besar |
| App lain mengunci perangkatnya sendiri | Panduan sekali-saja di layar preset dan tabel uji M3 |
| Headset Bluetooth turun ke mode Hands-Free karena mic-nya dipakai | Peringatan di switcher dan preset, saran memakai mic laptop |
| Equalizer APO berhenti bekerja setelah update Windows | Deteksi, pesan yang jelas, PEQ tidak menjadi syarat fitur lain |
| Rusaknya upgrade karena nama berubah | Upgrade 0.1.8 ke 0.1.10 lulus di VM. Ulangi pada kandidat rilis 0.2.0 |

## Kandidat setelah rencana ini

Preset otomatis saat app dibuka, hotkey global, kontrol OBS lewat obs-websocket, dan impor profil EQ. Belum dijadwalkan.

## Penggantian nama

Nama produk berubah dari Windows Hi-res BT ke Windows Audio Control pada 31 Desember 2026, mulai versi 0.1.9.

- **Sudah diganti:** semua nama di app, tray, Setup, Installed Apps, Start Menu dan service. Nama file Setup diganti mulai 0.1.14. Upgrade dari 0.1.x menghapus shortcut lama dan tetap memakai folder instalasi lama. Instalasi baru memakai `Program Files\Windows Audio Control`.
- **Tetap:** nama internal `WindowsHiResBt*` (folder source, namespace, `WindowsHiResBt.exe`, `WindowsHiResBtSvc`, pipe, registry key). Mengubahnya memerlukan migrasi dan tidak terlihat pengguna. Nama service juga terikat ke hak akses driver.
- **Ditunda:** nama di INF driver, karena perlu katalog baru dan uji ulang di lab. Selama add-on ditahan, Device Manager di lab masih menampilkan nama lama.
- **Belum disentuh:** repo GitHub dan folder lokal.
