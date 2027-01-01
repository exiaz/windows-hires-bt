# Add-on codec · Rencana dan hasil uji

**Ditahan sejak 31 Desember 2026.** Dokumen ini adalah rencana driver LDAC/SBC saat produk masih bernama Windows Hi-res BT. Isinya disimpan sebagai riwayat dan titik awal kalau jalur codec dibuka lagi. Rencana produk yang berlaku ada di [ROADMAP.md](ROADMAP.md).

**Kenapa ditahan.** [Windows Driver Policy](https://support.microsoft.com/en-us/windows/hardware/drivers/the-windows-driver-policy) tidak memuat `WhbtBth.sys` tanpa signature WHCP dari Microsoft. Uji hanya bisa di VM dengan test signing.

**Posisi terakhir.** SBC ke Galaxy Buds3 FE lulus di VM dengan 0.1.5 dan 0.1.6. LDAC lulus uji offline dan belum pernah diuji di headset asli. P0 parsial, P1 selesai, P2 dan P3 sebagian terbukti lewat SBC, P4 belum diukur, P5 dan P6 lulus di VM.

## Perangkat uji

Semua sink audio yang teridentifikasi selain FiiO BR13. Catatan pairing hanya dipakai untuk menyusun daftar awal.

| Target | Ekspektasi awal | Bukti yang dibutuhkan |
|---|---|---|
| [Edifier WH950NB](https://www.edifier.com/us/p/over-ear-on-ear-headphones/WH950NB) | Kandidat LDAC pertama | Verifikasi revisi, mode LDAC dan efek multipoint. Bandingkan dengan SBC. |
| [ROSE CAMBRIAN](https://www.gohifi-audio.com/products/rose-technics-cambrian) | Kandidat LDAC kedua, indikasi AAC dari katalog pihak ketiga | Baca capabilities unit fisik dan cek mode single-device serta multipoint. |
| [Galaxy Buds2](https://news.samsung.com/global/the-next-chapter-in-mobile-innovation-unfold-your-world-with-galaxy-z-fold3-5g-and-galaxy-z-flip3-5g) dan [Galaxy Buds3 FE](https://news.samsung.com/global/samsung-introduces-galaxy-buds3-fe-with-iconic-design-enhanced-sound-and-galaxy-ai-integration) | AAC/SBC via Microsoft | Uji tiap model secara terpisah. Pastikan pairing, volume, playback dan mic tetap berfungsi. |
| Terra 3 Mini S, BLS-B21, ASHLEY | Codec belum diketahui | Identifikasi perangkat fisik, catat capabilities masing-masing, bandingkan dengan baseline. |
| Entri generik `Bluetooth` | Identitas belum diketahui | Cocokkan ke perangkat fisik sebelum uji. Hindari penghitungan ganda dan keluarkan jika ternyata BR13. |

**FiiO BR13 dikecualikan atas permintaan pemilik**, termasuk sebagai alat ukur. Entri BLE, AVRCP dan Hands-Free tidak dihitung sebagai headset tambahan.

## Batas codec

- LDAC tetap lossy. Sumber 44,1 kHz tidak dipaksa naik ke 96 kHz. Tidak ada klaim lossless atau sertifikasi Hi-Res.
- AAC, aptX dan LE Audio tetap ditangani driver Windows.
- Codec aktif hanya dilaporkan dari sesi nyata. Codec pada driver Microsoft ditampilkan sebagai tidak diketahui.
- LDAC yang memburuk menurunkan bitrate lebih dulu, baru pindah ke SBC. Codec yang berubah menghasilkan satu notifikasi.
- Referensi perilaku adalah [Alternative A2DP Driver](https://www.bluetoothgoodies.com/a2dp/). Kode dan protokol dikembangkan terpisah.

## P0 · Baseline dan kelayakan alat

1. Pertahankan driver Microsoft. Catat build Windows, versi driver, status Secure Boot dan Memory Integrity, radio, endpoint, firmware dan mode multipoint. Pakai alias lokal untuk identitas perangkat.
2. Bandingkan PnP sebelum dan sesudah USB UGREEN dipasang. Catat kelas perangkat, VID/PID dan provider driver. Jika muncul sebagai radio Bluetooth dengan stack Windows, uji sebagai radio kedua dalam sesi terpisah. Jika muncul sebagai USB Audio transmitter, catat bahwa encoding dapat terjadi di hardware dan keluarkan dari pembuktian driver A2DP. Jika belum tersedia, lanjutkan dengan MediaTek.
3. Ambil baseline Windows untuk setiap perangkat dalam [daftar perangkat uji](#perangkat-uji). Ukur playback musik, video, audio interaktif, volume, reconnect dan latency. Catat codec yang tidak dapat diamati sebagai unknown. Jangan gunakan FiiO BR13.
4. Verifikasi compiler, SDK, WDK dan signing secara terpisah. Catat apakah tersedia target fisik lain atau VM dengan USB passthrough eksklusif yang benar-benar mendukung dongle. Jangan menganggap VM mendukung Bluetooth hanya karena audio host terdengar.

**Hasil 30 Desember 2026** tercatat di [P0_BASELINE.md](P0_BASELINE.md). P0 parsial. Windows 11 LTSC Evaluation berhasil memakai radio MediaTek `0E8D:7961` secara eksklusif di VirtualBox. Setelah detach, 9/9 binding host kembali sesuai baseline. USB UGREEN dilewati atas keputusan pemilik. Pairing guest dan baseline playback headset fisik belum diuji.

### Pembanding Alternative A2DP

Gunakan [hasil inspeksi REA dan kandidat source](CODEC_ARCHITECTURE.md) untuk membedakan tiga jalur uji. A adalah Microsoft, B adalah Alternative A2DP resmi dengan lisensi yang berlaku, C adalah Windows Hi-res BT. Uji secara bergantian pada headset, radio, sumber, volume dan jarak yang sama. Verifikasi pemulihan binding sebelum berganti jalur. Jangan memulai [trial tujuh hari](https://www.bluetoothgoodies.com/a2dp/download/) sebelum jadwal uji siap dan instalasi disetujui.

| Skenario | Data pembanding A/B/C |
|---|---|
| Pilih satu headset, lalu sambungkan headset kedua | Driver setiap instance sebelum dan sesudah, dampak pada headset kontrol |
| Putar 44,1 dan 48 kHz, lalu Hi-Res bila didukung | Codec dan format yang benar-benar teramati, latency, dropout, kebutuhan reconnect |
| Ubah kondisi radio lalu pulihkan | Perubahan bitrate dan codec, waktu pulih, notifikasi |
| Beralih ke panggilan, sleep dan reconnect | Audio yang pulih, volume, tombol, mic, pengaturan tersimpan |
| Restore atau uninstall | Binding Microsoft, pairing, playback dan endpoint tersisa |

Jika B belum tersedia, catat NOT RUN dan lanjutkan A/C. Hindari klaim setara atau lebih baik dari B tanpa pengukuran langsung.

## P1 · Bukti offline tanpa instalasi driver

**Checkpoint [audit P1](P1_AUDIT.md) — LULUS OFFLINE.** Adapter lokal `src/ldac_stream.{h,cpp}` dan `src/sbc_stream.{h,cpp}` beserta [CMakeLists.txt](CMakeLists.txt) lulus seluruh 4/4 suite CTest pada build x64 bersih (`protocol` 43 checks, `stream_tests` 3.729 checks termasuk reload/format-change/error path dan SBC 44,1/48 kHz, `packets --project --strict-rtp` 0/32 selisih clock AOSP, serta `continuity` 8/8 skenario switch/ABR dengan independent decoder `min waveform similarity >= 0,99992`). Ini membuktikan jalur codec dan packetization offline, belum membuktikan streaming Bluetooth atau driver kernel Windows.

- **P1, pemilihan basis.** Tinjau kandidat Apache-2.0 yang dipin di CODEC_ARCHITECTURE.md. Bandingkan jalur encoder, lokasi AVDTP, cakupan INF termasuk AVRCP, lifecycle I/O dan risiko saat uninstall. Periksa build scripts sebelum build offline. Jangan menjalankan script instalasi. Dokumentasikan bagian yang dapat dipakai ulang sebelum menulis pengganti.

- **P1a, pekerjaan coding pertama.** Pin sumber encoder LDAC yang ditinjau lisensinya. Buat CLI x64 kecil yang menghasilkan PCM sintetis stereo 48 kHz, meng-encode SQ lalu flush, serta melaporkan jumlah sampel, frame, byte dan waktu. Uji silence dan tone pada level rendah. Jangan putar audio otomatis.
- **P1b.** Perluas ke empat sample rate, mode MQ/SQ/HQ, PCM 16/24-bit, input parsial, pergantian format, MTU minimum dan error encoder. Uji packetization dan perhitungan timestamp dengan referensi independen. Tambahkan SBC dengan implementasi yang lisensinya telah ditinjau.
- **P1c.** Simulasikan peer AVDTP dari discovery sampai close. Uji capabilities tidak lengkap, peer menolak konfigurasi, suspend, restart, queue penuh, timeout dan reconnect. Simulasikan antrean naik-turun untuk memeriksa penurunan dan pemulihan bitrate.

**Lulus offline** bila build dapat diulang, semua vektor uji lolos, payload sesuai batas MTU, timestamp konsisten dengan jumlah sampel, antrean terbatas dan encode lebih cepat dari real time pada mesin uji. Catat algoritme dan toleransi untuk frame awal serta flush. Ini belum membuktikan streaming Bluetooth.

## P2 · Keputusan kelayakan driver Windows

**Checkpoint P2.2.** Build offline KMDF 1.31 + ACX 1.1 (`LdacA2dp.vcxproj`, `Release|x64`, `Inf2Cat` 0 error / 0 warning), `binding_tests` (118 checks) dan [uji per-instance pada dua software device](P0_BASELINE.md#4-verifikasi-lab-virtualbox) lulus. Dua restart guest dan recovery dari BSOD manual berhasil. KD dan DumpChk membaca kedua dump. Penyebab Event 161 dari `volmgr` belum diketahui. CLI `pnp_probe --verify-switch` memeriksa hasil switch A2DP secara read-only. Pairing dua headset dan binding driver A2DP fisik masih terbuka. Jangan menginstal driver eksperimen di Axioo.

**P2 · Sesi offline.** [Session](src/a2dp_session.h) memakai PCM stereo S16LE pada sample rate hasil negosiasi, dengan preferensi LDAC SQ 48 kHz dan fallback SBC. Encoder harus menerima MTU sebelum `Start`. Codec baru dilaporkan aktif setelah pengiriman paket RTP pertama selesai di transport. [Tes simulator](tests/p2_session_tests.cpp) lulus 17.310 pemeriksaan di host dan VM, termasuk LDAC 48/96 kHz, penolakan LDAC, suspend/resume, timeout, respons terlambat dan disconnect.

**L2CAP offline dan timer Windows (30 Desember 2026).** [L2capLink](src/l2cap_link.h) bertukar SDU di memori pada PSM `0x0019` dengan CID signaling dan media terpisah. [LinkTimer](src/l2cap_timer_win.cpp) menunggu deadline terdekat atau event interupsi pada thread pemilik sesi. Timeout signaling dan pembukaan media memakai 5 detik sesuai referensi upstream. Batas 250 ms per pengiriman media adalah pilihan uji offline. ABR memakai interval 20 ms tanpa mengulang tick yang terlewat.

[Tes L2CAP](tests/p2_l2cap_tests.cpp) lulus 273 pemeriksaan di host dan VM. Cakupan meliputi koneksi dari kedua arah, MTU, LDAC/SBC, pembatalan Start yang masih mengantre, completion terlambat dan timer Windows. Belum ada I/O BthPort, BRB, pairing atau pengukuran latency fisik.

**Kontrak service–driver offline (30 Desember 2026).** [ABI v1](src/driver_contract.h) memakai header 32 byte tanpa pointer untuk query status, baca/kirim signaling, kirim media dan cancel. [Validator C](src/driver_contract.c) memeriksa kode IOCTL lengkap, akses file, versi, sesi, CID, ukuran buffer, offset, MTU dan header RTP. Compile x64 dengan WDK `10.0.28000.0` dan `/kernel /W4 /WX` berhasil sampai object file.

[Simulator](src/offline_driver.cpp) memakai satu transfer media aktif per sesi dan Windows I/O completion port tanpa handle perangkat. Buffer tetap tersedia sampai completion diambil. [Tes IOCTL](tests/p2_ioctl_tests.cpp) lulus 537 pemeriksaan di host dan VM, termasuk transfer LDAC/SBC, timeout, cancel, token lama dan shutdown. Identitas file dan hak akses disimulasikan.

**Kerangka KMDF lab (30 Desember 2026).** Dari Developer PowerShell x64 dengan WDK `10.0.28000.0`, jalankan `msbuild driver\WhbtLab.vcxproj /p:Configuration=Release /p:Platform=x64` untuk build offline KMDF 1.31. [Driver](driver/WhbtLab.c) memakai satu owner per device, queue sequential dan [dispatch C](src/driver_lifecycle.c) untuk ABI v1. Query mengembalikan sesi tanpa channel. Transfer tetap ditolak sampai ada transport. Cleanup dan D0 exit membatalkan sesi sehingga service harus membuka ulang device. Surprise removal menutup instance secara permanen.

[INF](driver/WhbtLab.inf) hanya menargetkan `Root\WhbtOfflineLab`. [DACL per-device](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/creating-secure-device-installations) memberi read/write hanya kepada `NT SERVICE\WindowsHiResBtSvc`. Build WDK, Code Analysis, `InfVerif /w`, `Inf2Cat` dan [pemeriksaan ACL](tests/p2_kmdf_acl.ps1) lulus. [Lifecycle](tests/p2_kmdf_tests.cpp) lulus 107 pemeriksaan user-mode di host dan VM.

**Runtime di VM tanpa radio.** [Probe service](tests/p2_lab_kmdf.cpp) menemukan `ERROR_ACCESS_DENIED` saat query pertama meskipun open berhasil. Driver sekarang menyimpan hak read/write dari `SecurityContext->DesiredAccess` saat open dan menghapusnya saat cleanup atau D0 exit. Windows juga memeriksa [access bits IOCTL](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/defining-i-o-control-codes) per handle. [Uji ulang](P0_BASELINE.md#p22--runtime-kmdf-tanpa-radio) lulus sebelum dan sesudah restart device.

**Request asynchronous dan buffer transfer di kernel.** Empat IOCTL lab (`WHBT_LAB_WAIT`, `WHBT_LAB_COMPLETE`, `WHBT_LAB_CANCEL`, `WHBT_LAB_TRANSFER`) memakai header v1, akses read/write, sesi aktif dan token yang meningkat tanpa channel BthPort aktif. Driver membatasi satu request pending per sesi dengan timer dua detik, memvalidasi framing RTP v1 pada `WHBT_LAB_TRANSFER`, dan menyalin payload langsung dari system buffer request pending saat `WHBT_LAB_COMPLETE`. [KMDF menangani cancellation](https://learn.microsoft.com/en-us/windows-hardware/drivers/wdf/canceling-i-o-requests) selama request berada di manual queue; `EvtDeviceSurpriseRemoval` menyelesaikan request pending dengan `STATUS_DEVICE_REMOVED`. Uji guest di `Win11-BT-Lab` mencakup integrasi `L2capLink` + `sim_sink` (LDAC 48 kHz, fallback SBC, LDAC ABR, media timeout 250 ms, kernel timeout 2 detik), race `CancelIoEx` vs `WHBT_LAB_COMPLETE` pada buffer RTP, service exit saat transfer pending, orderly disable/re-enable/uninstall saat transfer pending (`CM_NOTIFY_ACTION_DEVICEQUERYREMOVE`), dan 3/3 bus surprise removal via `SwDeviceClose` saat handle terbuka dan transfer pending.

**Kerangka BthPort KMDF dan ServiceEngine (30 Desember 2026).** ABI v1 kini mencakup kontrol channel dan event (`WHBT_OPEN_SIGNAL`, `WHBT_CLOSE_SIGNAL`, `WHBT_OPEN_MEDIA`, `WHBT_CLOSE_MEDIA`, `WHBT_WAIT_EVENT`) di atas state machine kernel pure-C [bth_channel_state.h](src/bth_channel_state.h). Driver profil [WhbtBth.c](driver/WhbtBth.c) dan INF opt-in tanpa wildcard [WhbtBth.inf](driver/WhbtBth.inf) lulus build WDK 10.0.28000.0 Release|x64, Code Analysis (`/W4 /WX`), `InfVerif /w`, `Inf2Cat`, dan [audit ACL](tests/p2_bth_acl.ps1). Di user mode, [ServiceEngine](src/service_engine.h) menghubungkan [pipeline audio real-time](src/audio_pipeline.h) (`S16LE`/`S24LE`/`S32LE`/`F32LE`, polyphase Blackman sinc resampler 32-tap dengan passthrough bit-exact, `FloatPcmRingBuffer` berskala rate, dan `RealTimePacer` rasional tanpa drift), `L2capLink`, `CodecPreferences`, `PeerCapabilities` + `AVDTP_DELAYREPORT`, reset encoder saat suspend/resume tanpa mereset RTP clock, idle auto-suspend + wake 5 ms anti-click, fallback otomatis LDAC→SBC pada gangguan berulang, `SessionSnapshot` + deduplikasi notifikasi codec, dan adapter Win32 IOCP (`WinDeviceDriver`). `bth_state_tests` (328 checks), `service_engine_tests` (224 checks), `codec_a2dp_tests` (2.787 checks mencakup LDAC ABR SQ→HQ/ceiling, SBC Dual Channel XQ 452–672 kbps + CRC-8 A2DP, resampler, drift pacer 1 jam, dan fallback), `service_host_tests` (108 checks mencakup Named Pipe DACL `SY/BA/IU`, `DevicePrefsStore` atomik + `last_good` rollback, redaksi diagnostik, suspend/resume daya, dan E2E IPC `whbt_svc`/`whbt_ctl`), dan `audio_capture_tests` (44 checks mencakup WASAPI loopback + guard anti-duplikasi + auto-rebind default endpoint, WAV 16/24/32f, MMCSS `"Pro Audio"`, dan deteksi HFP) lulus 16/16 CTest di host, plus verifikasi decoder independen `ldacdec_wav` (`corr = 1,000000` pada `F32LE` dan resampler 44,1→48 / 48→96 kHz). Uji BRB radio nyata, binding per-instance headset fisik dan pairing masih menunggu perangkat fisik.

**Antrean TX dan ABR offline (30 Desember 2026).** Mengacu pada [audit upstream](P1_AUDIT.md), sesi membatasi total 32 paket dengan satu pengiriman aktif. ABR bersifat opt-in dan memakai jumlah paket yang menunggu setiap 20 ms. Close normal menunggu antrean selesai. Timeout atau antrean penuh memicu Abort. Completion dari pengiriman lama diabaikan.

- Pada simulasi kapasitas RTP 450 kbit/s untuk input 48 kHz selama tiga detik, SQ tetap mencapai batas antrean dan berhenti lebih awal (32 paket dibuang, satu dibatalkan). Dengan ABR, 207 paket selesai termasuk drain akhir, tanpa drop atau cancel.
- Saat completion tertahan 100 ms, antrean mencapai sembilan paket. Ukuran frame LDAC berubah 220 → 110 → 220 byte. SQ kembali setelah 24,02 detik waktu simulasi. Ini menguji adaptasi terhadap keterbatasan bandwidth seperti skenario [Alternative A2DP Driver](https://www.bluetoothgoodies.com/a2dp/). Belum ada pengukuran radio, playback atau perbandingan langsung dengan aplikasi tersebut.

1. Build sample driver tanpa instalasi. Tinjau INF, cakupan matching dan pemulihan. Simpan baseline binding. Uji kasus dua instance dengan VID/PID sama dan dua instance dengan LOCALMFG saja. Batalkan operasi jika identitas ambigu. Uji install dan restore pada target terisolasi sebelum menambah streaming.
2. Jalankan eksperimen [binding, L2CAP dan AVDTP](CODEC_ARCHITECTURE.md) untuk satu headset. Pertahankan perangkat kontrol pada driver Windows. Verifikasi koneksi dari PC dan dari headset secara terpisah.
3. Kirim tone pendek berlevel aman melalui SBC lalu LDAC SQ pada 48 kHz bila didukung. Gunakan WH950NB lalu CAMBRIAN. Cocokkan konfigurasi yang diterima peer, paket media dan audio fisik. Uji stop dan restore.

**Keputusan lanjut.** P3 memerlukan bukti satu stream LDAC fisik, isolasi per perangkat dan rollback yang berhasil. Jika hanya signaling yang berjalan, catat batasnya. Jika perlu menonaktifkan proteksi host, memakai interface privat atau mengubah semua binding, hentikan eksperimen dan tinjau desain sebelum melanjutkan. Jangan menginstal driver eksperimental di Axioo untuk melewati hambatan lab.

## P3 · Audio Windows dan recovery

- Hubungkan endpoint render ke service dan transport yang sudah terbukti. Mulai dengan stereo 48 kHz, lalu perluas format sesuai negosiasi. Verifikasi dua aplikasi bersamaan, mute, volume, pause/resume, pergantian output dan clock drift.
- Uji service crash, headset mati saat playback, sleep/resume, restart Bluetooth, cabut dongle jika relevan dan pairing ulang. Lepaskan I/O yang tertunda. Jangan meneruskan buffer lama ke perangkat baru.
- Uji kontrol AVRCP dan transisi HFP. Bandingkan dengan Windows pada kedua Galaxy Buds. Ulangi pemulihan setelah install terputus dan restart. Sediakan alat pemulihan yang independen dari tray dan service.

**Lulus** bila audio sistem terdengar tanpa duplikasi, perangkat kontrol tetap berfungsi, tidak ada endpoint yatim dan restore mengembalikan playback Microsoft.

## P4 · Kualitas, latency dan bitrate otomatis

- **High quality.** Mulai dari SQ sebagai titik kalibrasi. Naikkan kualitas saat stabil. Turunkan lebih cepat saat terjadi antrean berlebih. Gunakan ambang pemulihan berbeda agar bitrate tidak bolak-balik.
- **Low latency.** Cari buffer aman terkecil pada perangkat yang sama. Ukur perbedaan end-to-end terhadap High quality dan baseline. Jangan mengasumsikan MQ lebih cepat daripada HQ.
- Uji radio pada jarak dekat, jarak pemakaian normal dan kondisi Wi-Fi sibuk. Catat jarak, mode headset, jumlah dropout, underrun dan distribusi bitrate. Ulangi dengan multipoint bila didukung.
- Bila LDAC tetap gagal setelah adaptasi, coba SBC hanya jika didukung dan renegosiasi berhasil. Perubahan codec memicu satu event. Perpindahan driver ke Microsoft tetap tindakan eksplisit dan dapat memerlukan elevation.

**Lulus** bila penurunan dan pemulihan otomatis bisa direproduksi, target nominal sesuai sample rate dan klaim latency didukung pengukuran. Jika profil Low latency belum mengurangi latency secara terukur, tandai eksperimental.

## P5 · Tray dan settings

**Checkpoint prototipe + IPC live (30 Desember 2026) — LULUS OFFLINE & SIMULASI.** Aplikasi Windows 11 Fluent [WindowsHiResBt.App](ui/WindowsHiResBt.App/App.xaml.cs) (`.NET 10` WPF `ThemeMode="System"`, non-admin `asInvoker`, `PerMonitorV2`, tanpa dependency NuGet) dan library bersama [WindowsHiResBt.Core](ui/WindowsHiResBt.Core/MainViewModel.cs) tersambung langsung ke `WindowsHiResBtIpcV1` (dan mode `--demo`). Mencakup tray Win32 dengan pemulihan restart Explorer (`TaskbarCreated`), flyout ringkas multi-monitor/DPI (`Esc` + focus restore), jendela Device settings responsif 2-kolom/1-kolom (5 bagian [DESIGN.md](DESIGN.md)), preview diagnostik teredaksi sebelum copy, serta `AutomationProperties.LiveSetting="Off"` pada metrik live. [WindowsHiResBt.Tests](ui/WindowsHiResBt.Tests/Program.cs) lulus 57/57 checks untuk seluruh 9 state `DESIGN.md`, deduplikasi notifikasi (0 saat ABR/connect/ganti perangkat, tepat 1 saat ganti codec terkonfirmasi), pembatalan draft saat ganti perangkat, dan interop Named Pipe C#↔C++ langsung ke `whbt_svc.exe`. Validasi Narrator, kontras tinggi, DPI 150/200%, dan multi-monitor fisik tetap dilakukan saat uji harian.

**Perbaikan tray dan settings (0.1.7, 31 Desember 2026) — LULUS DI VM DALAM MODE SIMULATION.** Aplikasi hasil Setup dijalankan di `Win11-BT-Lab` dan dibandingkan dengan DESIGN.md. Hasil uji ada di [P0_BASELINE.md](P0_BASELINE.md). Yang diperbaiki:

- **Klik kiri pada tray tidak pernah menampilkan flyout.** Windows mengirim dua pesan untuk satu klik, jadi flyout terbuka lalu langsung tertutup.
- **Menu klik kanan** tidak tertutup saat pengguna mengklik di luar menu dan tidak bisa dipakai dengan keyboard.
- **Settings membeku sampai 1,5 detik berulang kali saat service mati.** Status kini dibaca di luar thread UI, dan service yang macet diputus setelah timeout.
- **Start kedua membuat ikon tray kedua.** Sekarang hanya ada satu ikon per sesi Windows. Start kedua membuka settings pada aplikasi yang sudah berjalan.
- **Service mati tidak memberi jalan pemulihan.** Banner kini menjelaskan langkahnya dan memiliki tombol `Restore Windows driver` yang tidak memerlukan service.
- **Mode `Simulation` terlihat seperti headset asli.** Settings kini menampilkan banner `Simulation mode`.
- **Tampilan:** garis dan latar card terlihat di light dan dark mode, tombol tidak terpotong di jendela 430 px, nama perangkat panjang memakai elipsis, warna ikon tray mengikuti mode taskbar, dan versi tampil di Diagnostics. Aplikasi dan Setup kini punya ikon sendiri.

**Monitor, DPI dan Narrator (0.1.8, 31 Desember 2026) — LULUS DI VM DALAM MODE SIMULATION.** Hasil dan batas uji ada di [P0_BASELINE.md](P0_BASELINE.md). Yang diperbaiki:

- **Flyout muncul di luar layar setelah monitor utama berganti ke DPI lain.** Posisi kini dihitung dalam pixel fisik monitor tujuan.
- **Settings lebih tinggi dari layar 1920x1080 pada DPI 150%.** Tingginya kini dibatasi work area.
- **Narrator membaca data mentah sebagai nama headset** dan tidak mengumumkan hasil tombol. Keduanya diperbaiki, tanpa pengumuman saat bitrate bergerak.
- **Focus keyboard hilang setelah `Apply`.** Focus kini pindah ke `Reconnect now`.

Yang masih terbuka dari daftar DESIGN.md: text scaling, ucapan Narrator yang didengar langsung, dan monitor fisik.

Bangun dulu prototipe [UI Fluent](DESIGN.md) dengan event simulasi. Hubungkan ke service setelah P3. Uji data kosong, idle, unknown, pending, streaming, fallback, HFP, service mati dan pergantian perangkat cepat. Pastikan preferensi tidak tertukar, UI tidak memerlukan admin dan Exit tray tidak menghentikan musik.

**Lulus** bila perubahan bitrate menghasilkan nol notifikasi, satu pergantian codec terkonfirmasi menghasilkan tepat satu permintaan notifikasi, serta tray dan settings menampilkan sesi yang sama. Uji aksesibilitas dan multi-monitor sesuai DESIGN.md.

## P6 · Kandidat penggunaan pribadi

**Checkpoint paket installer & recovery standalone (30 Desember 2026) — LULUS SANDBOX OFFLINE.** [WindowsHiResBt.Setup](installer/WindowsHiResBt.Setup/MainWindow.xaml.cs) dan [scripts/build-installer.ps1](scripts/build-installer.ps1) membangun installer + uninstaller Windows 11 Fluent single-file `dist\WindowsHiResBtSetup-0.1.0-x64.exe` (`2,77 MB`, 100% offline via [WhbtBundler](installer/WhbtBundler/Program.cs)) dengan verifikasi SHA-256 `payload.zip`, penyimpanan baseline PnP read-only pra-instalasi, registrasi `WindowsHiResBtSvc` (`SERVICE_SID_TYPE_UNRESTRICTED`, mode `Simulation` atau `Live`), entri Installed Apps (`Uninstall.exe`), serta utilitas kontrol & pemulihan driver per-instance standalone [whbt_driver_ctl](tools/whbt_driver_ctl.cpp) (`driver_ctl_tests` 33/33 checks, guard Secure Boot / Test Signing, terhubung ke tombol `Switch driver` / `Restore Windows driver` di UI). Uji E2E `/install /sandbox /quiet` → jalankan `whbt_svc` + `whbt_ctl` + single-file `WindowsHiResBt.exe` → `/uninstall /sandbox /quiet` (`0` sisa file) → launch GUI interaktif lulus di host dengan baseline Bluetooth tetap 9/9 (0 perubahan). Uji install/upgrade/uninstall penuh dengan driver aktif dan headset fisik tetap dilakukan di lab `Win11-BT-Lab`.

**Uji service nyata di `Win11-BT-Lab` (30 Desember 2026) — LULUS DENGAN 0.1.1 SAMPAI 0.1.8.** [p6_lab_service.ps1](tests/p6_lab_service.ps1) menjalankan Setup `/quiet` asli 0.1.0 → 0.1.1 tanpa binding driver. Hasil dan batas uji ada di [P0_BASELINE.md](P0_BASELINE.md). Jangan pakai paket 0.1.0. Empat masalahnya diperbaiki di 0.1.1:

1. **Tray `WindowsHiResBt.exe` hasil Setup selalu crash saat start** (`COMException 0x80004005`). Bundle framework-dependent tidak bisa membaca file terkompresi, jadi [WhbtBundler](installer/WhbtBundler/Program.cs) kini memakai `BundleOptions.None`. Klaim "single-file `WindowsHiResBt.exe` lulus" di atas tidak berlaku untuk 0.1.0.
2. **Install ulang setelah uninstall ditolak sampai Windows di-restart.** Uninstaller kini memindahkan `Uninstall.exe` yang sedang berjalan ke `.whbt-*.removed` di folder induk. Windows menghapus file itu saat restart.
3. **Upgrade tanpa `/mode` mengubah `Live` ke `Simulation`.** Setup dan wizard kini memakai mode yang terpasang, kecuali pengguna memilih mode lain.
4. **Tanpa .NET 10 Desktop Runtime, Setup `/quiet` tertahan di dialog .NET.** Dialog itu muncul sebelum kode Setup jalan. Syarat runtime dan `DOTNET_DISABLE_GUI_ERRORS=1` kini tertulis di [README.md](README.md). Build `-SelfContained` menghapus syarat itu, tetapi memerlukan download runtime pack NuGet.

Versi 0.1.2 memperbaiki satu masalah lagi: upgrade tanpa `/autostart` menyalakan lagi autostart tray yang sudah dimatikan. Setup dan wizard kini mempertahankan pilihan yang terpasang. Instalasi baru tetap menyalakan autostart.

Versi 0.1.3 menerapkan hal yang sama pada shortcut Start Menu. `/shortcuts=0` kini juga menghapus shortcut yang sudah ada. Tombol **Next** di wizard kini baru aktif setelah Setup membaca instalasi yang ada. Sebelumnya klik cepat memakai nilai default.

Versi 0.1.4 menyimpan pilihan `/no-service` di `install-manifest.json`, jadi upgrade tidak memasang service lagi. `/service=1` memasangnya kembali. Service yang hilang karena rusak tetap dipulihkan oleh Setup ulang. Versi sebelum 0.1.4 belum menyimpan pilihan ini, jadi upgrade pertama dari versi itu masih perlu `/no-service`.

**Mode `Live` dengan Galaxy Buds3 FE di `Win11-BT-Lab` (31 Desember 2026) — SBC LULUS DENGAN 0.1.5 DAN 0.1.6.** Rincian ada di [P0_BASELINE.md](P0_BASELINE.md). Jangan pakai paket sebelum 0.1.5 untuk mode `Live`. Empat masalah pertama diperbaiki di 0.1.5 dan yang kelima di 0.1.6:

1. **`switch` selalu gagal dengan error 259.** [WhbtBth.inf](driver/WhbtBth.inf) kini memakai class `MEDIA`, sama dengan driver Microsoft.
2. **`restore-all --remove-package` dan uninstall** kini juga menghapus package lama dengan class `Bluetooth`.
3. **Headset tidak pernah tersambung lagi setelah link putus.** Service kini membuka A2DP saat Windows melihat headset tersambung, dan `reconnect` menyambungkan headset yang terputus. Percobaan otomatis dibatasi tiga kali. Headset yang pergi tidak dipanggil kembali karena bisa sedang dipakai perangkat lain.
4. **Negosiasi macet setelah reconnect.** Driver tidak menutup channel yang ditutup oleh headset, jadi pembacaan signal yang lama tidak pernah selesai. [WhbtBth.c](driver/WhbtBth.c) kini menutupnya.
5. **`switch` meminta restart jika headset tersambung.** Penyebab pastinya belum ditemukan, dan menghentikan service tidak membantu. Sejak 0.1.6, `whbt_driver_ctl switch` memutus link headset itu sendiri sebelum memasang driver. Dengan Buds asli hasilnya exit 0 tanpa restart, 3 dari 3. Pairing tetap. Audio yang sedang diputar mungkin perlu di-Play ulang. Exit 6 tetap ada jika Windows masih meminta restart.

Versi 0.1.6 juga memperbaiki audio dan status. Semuanya lulus dengan Buds asli, kecuali yang ditandai:

- **Audio terpotong 25–30 ms di awal stream.** Service kini selalu mengosongkan buffer loopback, hanya menyimpan audio terbaru sebelum headset menjawab Start, dan memberi ring ruang cadangan untuk wake yang terlambat.
- **Audio tidak pernah kembali setelah headset menghentikan stream** (misalnya saat telepon) atau menolak Start. Service kini mengirim Start lagi saat ada audio, paling cepat satu detik kemudian. Ini baru diuji dengan sink simulasi, karena Buds tidak pernah menghentikan stream selama uji.
- **Counter `underruns` tidak pernah naik.** Counter itu kini menghitung jeda audio 40–500 ms. Hasil "0 underrun" dari versi sebelum 0.1.6 bukan bukti.
- **Status yang salah.** Endpoint Bluetooth kini dikenali dari bus-nya (`bt=1`), dan aplikasi tidak lagi menampilkan `Disconnected` saat tersambung tanpa audio. Dengan Buds asli, yang dicek hanya `whbt_ctl`, bukan tampilan aplikasi.

Target recovery di bawah terpenuhi untuk 10 reconnect dan 3 siklus install/restore. Sleep/resume, LDAC dan perangkat kontrol kedua belum diuji.

Uji paket install, upgrade, uninstall dan rollback pada target lab. Jalankan validasi driver, HVCI, power dan stress test yang relevan. Evaluasi kembali kelayakan signing untuk laptop utama. Perubahan driver pada Axioo memerlukan keputusan instalasi tersendiri setelah hasil lab ditinjau. Verifikasi kembali seluruh matriks pada hardware tujuan sebelum menyatakan siap dipakai harian.

**Open-source (31 Desember 2026).** Pemilik memutuskan source dipublikasikan di GitHub dengan [lisensi MIT](LICENSE). Hanya source yang dipublikasikan. Sebelum distribusi binary, sertakan teks Apache-2.0 dan NOTICE upstream di paket, lalu tinjau hak codec, ketentuan sertifikasi Sony, nama produk dan kualifikasi sesuai [catatan signing](CODEC_ARCHITECTURE.md). Tidak ada rencana push otomatis.

**Build publik (31 Desember 2026).** [GitHub Actions](.github/workflows/build.yml) membangun service, UI, driver dan installer dari source publik pada setiap push, lalu menjalankan CTest, test UI, InfVerif dan CodeQL. WDK diambil dari NuGet karena image runner tidak memuat header WDK. Binary tidak diunggah, sesuai keputusan open-source di atas; ringkasan run hanya mencatat SHA-256. Pipeline ini memenuhi satu syarat [OSSign](https://ossign.org), yaitu build publik dengan pemeriksaan kualitas kode. Syarat lain belum terpenuhi: minimal 6 bulan aktivitas proyek dan basis pengguna yang bisa ditunjukkan. Pendaftaran OSSign sedang ditutup saat diperiksa.

## Protokol pengukuran

Angka berikut adalah **target awal**, belum menjadi hasil pengujian atau jaminan produk.

| Uji | Metode yang bisa diulang | Target awal |
|---|---|---|
| Codec aktif | Cocokkan konfigurasi AVDTP yang diterima, frame encoder, keberadaan media dan audio yang terdengar. Gunakan indikator headset bila ada. | Tidak pernah menyatakan LDAC hanya dari preferensi atau format Windows |
| Musik stabil | 30 menit per kombinasi utama dengan level aman, sumber lokal yang sama dan radio jarak dekat | 0 dropout terdengar dan 0 underrun yang dicatat aplikasi |
| Latency audio | Rekam referensi fisik pemicu dan keluaran akustik headset pada satu timebase yang dikalibrasi. Ulangi minimal 30 kali per profil dan baseline. | Laporkan median, p95 dan ketidakpastian. Target Low latency lebih cepat dari HQ di luar galat alat tanpa menambah dropout. |
| Sinkronisasi video | Rekam flash dan click serentak dari fixture lokal. Dokumentasikan frame rate kamera dan kompensasi player. | Laporkan offset A/V terpisah dari latency interaktif. Jika alat tidak ada, catat belum diukur. |
| Recovery | 10 reconnect, 5 sleep/resume, 3 siklus install/restore di lab | Tidak ada crash, hang, perangkat kontrol berubah atau kehilangan audio persisten |
| Discord dan meeting | Coba mic laptop dan headset secara terpisah. Catat profil sebelum, saat dan sesudah. | Tidak merusak fungsi yang ada. Optimasi panggilan bersifat tambahan. |

Catat setiap kombinasi dengan format berikut. Simpan ringkasan yang sudah disamarkan. Raw trace dan dump tetap lokal.

```text
Date | Build/commit | OS | Radio/driver | Sink/firmware | Multipoint
Source PCM | Endpoint PCM | Requested/active codec | Codec evidence
Profile | Bitrate range | Duration | Dropouts/underruns | Latency p50/p95
Scenario | Expected | Observed | PASS / FAIL / BLOCKED / NOT RUN | Recovery
```
