# P1 · Audit ldac-a2dp-windows

**29 Desember 2026 · Layak diadaptasi sebagian.** Gunakan encoder, simulator dan core AVDTP sebagai basis eksperimen. Pertahankan source upstream terpisah sampai kontrak waktu RTP, pemilihan perangkat dan recovery terbukti. Tidak ada source atau binary upstream yang disalin ke Git project ini.

Target pemeriksaan adalah [yariktop133/ldac-a2dp-windows pada b616e01a514af840e99d454051175b4a50518f54](https://github.com/yariktop133/ldac-a2dp-windows/tree/b616e01a514af840e99d454051175b4a50518f54). Semua nomor baris di bawah merujuk ke commit ini. Hasil merupakan audit source terarah dan pengujian user mode. Tidak ada uji kernel, radio, headset atau latency akustik.

## Temuan yang mengubah keputusan

| Prioritas | Bukti | Dampak dan keputusan |
|---|---|---|
| Blokir instalasi | `driver/LdacA2dp/LdacA2dp.inx:34–38` menargetkan ID JBL untuk Audio Sink 110B, AVRCP 110E dan 110C. `installer/install.ps1:39–57,74–85` menangani test certificate dan memasang package untuk perangkat yang cocok. | WH950NB dan CAMBRIAN lokal hanya memiliki LOCALMFG pada Hardware IDs A2DP. Jangan memperluas INF menjadi wildcard. Buktikan binding per instance untuk 110B lebih dahulu. Pertahankan AVRCP Microsoft sampai dampak penggantian terukur. |
| Blokir reuse installer | `installer/uninstall.ps1:27–53` memilih package dari nama INF dan sertifikat dari Subject, lalu melakukan penghapusan luas. | Tidak ada bukti rollback per instance ke binding sebelumnya. Rancang ulang transaksi install/restore, rekam identitas package dan perangkat yang berubah. Pemulihan harus bisa dilakukan tanpa service. |
| Blokir penerimaan Hi-Res | `service/encoder.cpp:91–94` dan `tools/ldacenc/ldacenc.c:202–207` menambah 128 tick per frame di semua rate. `service/tests/service_tests.cpp:135–156` mengharapkan 128 pada 96 kHz. | Dari byte paket, 16/32 kasus berbeda dengan AOSP. Semua kasus 88,2 dan 96 kHz terkena. Tiga frame memberi delta 384, sedangkan 256 sampel per frame memberi 768. Upstream mengikuti hasil capture JBL. Dampak pada headset target belum diketahui. |
| Blokir profil Low latency | `service/session.cpp:198–215,225–226,268–283` membuang pembacaan awal dan mengganti audio dengan silence selama warm-up, minimal 300 ms hingga timeout 2 detik, lalu fade-in 30 ms. | Suara pendek setelah idle berisiko hilang. Ukur first audible sample terpisah dari steady-state latency. Uji bunyi 50/100/500 ms setelah suspend. Jangan memakai kebijakan ini tanpa perubahan. |
| Perbaiki sebelum integrasi | `service/settings.cpp:240–243` dan `service/session.cpp:306–324` membuat ulang encoder pada reload dengan preferensi link sama. `service/encoder.cpp:65–66` dan `service/sbc.cpp:51–52` menginisialisasi ulang RTP. | Sequence dan timestamp berpotensi kembali ke nol saat stream masih berjalan, termasuk bila perangkat lain diedit. Simpan clock di tingkat sesi. Abaikan reload yang tidak mengubah perangkat aktif. Uji kontinuitas saat mengganti quality, ABR dan input depth. |
| Perbaiki metrik | `service/sinks.cpp:119–153` menghitung completion tanpa memeriksa hasil akhir I/O. `service/session.cpp:253–259,269–276` memakai submission dan completion untuk statistik serta warm-up. Kernel membedakan sukses dan gagal di `driver/LdacA2dp/l2cap.c:508–518`. | Pisahkan submitted, completed successfully, failed, cancelled dan dropped. Completion host tidak menunjukkan paket diterima headset. Nominal bitrate juga tidak mengukur throughput radio. |
| Perbaiki jalur error | `service/encoder.cpp:69–101` keluar dari loop saat encode gagal atau tidak mengonsumsi input, lalu mempertahankan sisa PCM. | Kegagalan berulang dapat menumpuk input. Batasi backlog, laporkan error dan reset sesi secara terkendali. Belum ada reproduksi kegagalan berkepanjangan. |

Dasar perbandingan waktu adalah [encoder AOSP, baris 416–429 dan 491–500](https://android.googlesource.com/platform/packages/modules/Bluetooth/+/refs/heads/main/system/stack/a2dp/a2dp_vendor_ldac_encoder.cc#416), [kontrak libldac](https://android.googlesource.com/platform/external/libldac/+/refs/heads/main/inc/ldacBT.h) dan `docs/jbl-live-780nc.md:47` upstream. Ukuran input API 128 sampel berbeda dari jumlah sampel yang diwakili satu frame pada rate tinggi. Gunakan clock berbasis sampel sebagai kandidat utama. Verifikasi per sink sebelum menetapkan pengecualian.

## Peta adaptasi

| Komponen | Keputusan | Batas adaptasi |
|---|---|---|
| `third_party/libldac`, `third_party/sbc_encoder`, `third_party/compat`, `CMakeLists.txt` | Gunakan untuk P1 | Build x64 berhasil. Pertahankan lisensi dan shim MSVC. Tambah jalur AAC hanya setelah kebutuhan kontrol AAC sendiri terkonfirmasi. |
| `avdtp/src/{avdtp_msg,a2dp_codec,avdtp_source,avdtp_media}.c` dan `avdtp/tests` | Gunakan sebagai core dan fixture | State machine, codec selection, fallback dan packet writer dapat diuji tanpa WDK. Caller bertanggung jawab atas delta timestamp yang diberikan ke packet writer. |
| `service/encoder.cpp:43–130`, `service/sbc.cpp:30–100`, `service/resampler.cpp` | Adaptasi dengan perubahan | Bedakan PCM 24-bit packed pada CLI dari jalur float pada service. Verifikasi kualitas resampling. SBC diuji pada 48 kHz joint stereo dengan bitpool 53. |
| `service/session.cpp:287–304`, `service/sinks.cpp:149–153`, `service/svc.h:141` | Adaptasi ABR | Tick 20 ms, antrean mengecualikan satu packet in flight. Quality membatasi kenaikan ABR. Default SQ mencegah kenaikan ke HQ. Kalibrasi batas untuk High quality dan Low latency per radio. |
| `driver/LdacA2dp/{audio,driver,avdtp_glue,ioctl,l2cap}.c` | Referensi untuk P2 | ACX menawarkan format di `audio.c:555–568`. AVDTP berjalan di kernel melalui `avdtp_glue.c:74–112`. Evaluasi biaya memindahkan signaling ke service sebelum memilih desain. Jangan gandakan state machine. |
| `service/winsvc.cpp`, `service/sinks.cpp:38–47,249–262,276–295,322–330` | Rancang ulang lifecycle dan pemilihan sink | LocalSystem, pemilihan interface pertama saat alamat kosong, cancel lalu blocking wait. Wajib memeriksa instance eksplisit, hak akses, batas waktu dan penyelesaian cancel sebelum buffer dilepas. |
| `ui/LdacConfig/Models.cs:26–85,135–145`, `service/settings.cpp:283–302` | Gunakan konsep data | Buat UI Fluent sesuai [DESIGN.md](DESIGN.md). Tambahkan ID sesi, requested vs active, alasan fallback dan event perubahan codec. Hindari alamat Bluetooth mentah pada diagnosis. |

**Lifecycle P2.** Urutan cleanup di `driver.c:218–231` melepas peer, menghentikan timer, membatalkan registrasi server dan menutup media lalu signaling. Periksa race dengan completion yang masih berjalan di `l2cap.c:339–383,412–425,499–518`. Uji service mati, radio dicabut, power transition serta cancel saat antrean penuh. Ini adalah daftar risiko untuk lab, bukan laporan crash.

## Bukti REA dan build

- Dua sumber di luar repository diperiksa pada pin yang sama. Sebanyak 157 file ZIP GitHub cocok dengan checkout Git setelah normalisasi line ending. Git tree `96915b3791423ca07faf50c498b598ed58cda8fe`.
- REA 6.8.0 di Windows tidak mendukung safe no-follow untuk `import-reference-source`. Pengulangan melalui WSL Ubuntu menghasilkan manifest `hsm_3405c73d142b2066eaf5c20c67d2771c1066938d662521c4479fe04dea49ce26`, 157 file di-hash, 32 direktori, 0 file unreadable. Status REA tetap `partial`, tanpa relationship. Call path diverifikasi terpisah melalui Codebase Memory dan source langsung, termasuk area kernel yang terurai sebagian.
- REA Windows `inspect-artifact` dan `inspect-pe-imports` pada build pertama mengenali kedua PE x64. `ldacenc.exe` mengimpor KERNEL32. `ldacsvc.exe` juga mengimpor ADVAPI32, AVRT, CFGMGR32 dan ole32. Terlihat DeviceIoControl, CM_Register_Notification dan CreateServiceW. Ini bukti statis. Service tidak dijalankan.
- Panggilan terverifikasi melalui source dari `main` atau `Worker` ke `RunSession`, pemilihan encoder LDAC/SBC, `DriverSink` dan IOCTL. Ujung kernel memakai AVDTP core dan L2CAP. Script build ditinjau. Hanya CMake user mode, tes dan CLI encoder yang dijalankan.

| Pemeriksaan | Hasil 29 Desember 2026 |
|---|---|
| MSVC 19.51 x64, Ninja, RelWithDebInfo | Dua build bersih berhasil. Masing-masing 45 langkah. |
| CTest upstream | 2/2 suite lulus pada kedua build. 326 pemeriksaan AVDTP/AVRCP dan 1.454 pemeriksaan service, termasuk SBC dan penurunan serta pemulihan ABR simulasi. |
| [p1_protocol.c](tests/p1_protocol.c) | 43 pemeriksaan termasuk simulator upstream. Reconnect 48 → 96 kHz, LDAC tanpa channel mode → SBC, close, MTU terlalu kecil dan wraparound sequence/timestamp lulus. |
| [p1_offline.py](tests/p1_offline.py) | 32 stream stereo. Empat rate × dua bit depth × tone MQ/SQ/HQ serta silence SQ. Struktur frame, ukuran, batas MTU 679 dan flush lulus. MTU 678 ditolak. Input HQ menyisakan blok parsial. |
| P1a 48 kHz, 16-bit SQ | 48.000 sampel per channel, 126 paket, 376 frame, 82.720 byte payload. Build ulang membutuhkan 0,158 detik termasuk startup. Semua 32 run pada build ulang selesai dalam 0,087–0,158 detik untuk sekitar satu detik PCM. Ini waktu proses offline. |
| Saturasi simulasi | Batas antrean CLI 64 paket tercapai, 65 drop pada skenario link 0 lalu 2.000 kbps. Batas I/O driver 32 di `public.h:34` belum diuji dengan radio. |
| Strict RTP | **GAGAL** pada kedua build. 16/32 kasus berbeda dari clock AOSP. 44,1 dan 48 kHz cocok. P1b tetap terbuka. |

## Reproduksi

Gunakan checkout bersih dan tepercaya dari commit di atas. Jalankan dari root project dalam Developer PowerShell x64 dengan CMake, Ninja dan Python 3. Ganti path source sesuai lokasi lokal. Direktori build harus baru. Tidak memerlukan admin, pairing atau instalasi.

```powershell
$src = 'C:\src\ldac-a2dp-windows'
$build = Join-Path $env:TEMP ("hires-p1-" + [guid]::NewGuid())
$project = (Get-Location).Path
if ((git -C $src rev-parse HEAD) -ne 'b616e01a514af840e99d454051175b4a50518f54' -or (git -C $src status --porcelain)) { throw 'Expected a clean pinned checkout' }
cmake -S $src -B $build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build $build --target ldacenc ldacsvc avdtp_tests service_tests --parallel 4
ctest --test-dir $build -V
Push-Location $build
try {
    cl /nologo /std:c11 /MT /W4 /WX /I"$src\avdtp\include" /I"$src\avdtp\tests" "$project\tests\p1_protocol.c" "$src\avdtp\tests\sim_sink.c" avdtp.lib
    if ($LASTEXITCODE) { throw 'Protocol build failed' }
    .\p1_protocol.exe
    if ($LASTEXITCODE) { throw 'Protocol checks failed' }
} finally { Pop-Location }
python tests/p1_offline.py "$build\ldacenc.exe"
python tests/p1_offline.py "$build\ldacenc.exe" --strict-rtp
```

Mode audit melaporkan selisih timestamp. Mode strict sengaja mengembalikan exit 1 bila ada selisih. Jangan menyesuaikan expected value demi meloloskan kandidat. Parser independen memeriksa header dan panjang frame, tanpa decoder LDAC independen. Toleransi akhir maksimal satu frame tambahan setelah pembulatan dan flush.

## Lisensi dan langkah berikut

Root, libldac dan SBC menyertakan Apache-2.0. `NOTICE` mencantumkan libldac `eeee1a3f`. `third_party/sbc_encoder/SOURCE.md` menyebut branch main tanpa commit asal. Pin induk mengunci snapshot yang diuji. Sebelum distribusi, verifikasi provenance SBC, sertakan lisensi, atribusi, NOTICE yang relevan dan penanda perubahan sesuai [Apache §4](https://www.apache.org/licenses/LICENSE-2.0). `third_party/libldac/NOTICE` menyebut proses sertifikasi Sony. Periksa [ketentuan Sony](https://www.sony.net/Products/LDAC/aosp/) untuk skenario Windows sebelum rilis.

**Urutan berikut.** Verifikasi adapter P1b offline sudah diselesaikan pada bagian di bawah. P0 (baseline Microsoft dan identifikasi USB UGREEN) serta P2 fisik (isolasi lab, signing, rollback) tetap menunggu sesuai [ROADMAP.md](CODEC_ROADMAP.md).

## Verifikasi adapter P1b (project lokal)

Adapter lokal dibangun lewat [CMakeLists.txt](CMakeLists.txt) dengan `FetchContent` ke arsip pin SHA-256 `73dcdf3c6d0d18106f32adc56fa2ba945037be280a39cae53c270efa8f80272e` (`yariktop133/ldac-a2dp-windows@b616e01`) tanpa menyalin source upstream ke repository ini.

- [src/ldac_stream.h](src/ldac_stream.h) dan [src/ldac_stream.cpp](src/ldac_stream.cpp): stream encoder LDAC C++17 dengan session-owned `avdtp_media_stream`, sample-clock delta `128`/`256` berdasarkan sample rate, live `ldacBT_set_eqmid` tanpa reset RTP/partial buffer, ABR tick 20 ms, single final zero-pad + bounded `NULL` drain, dan fail-closed state tanpa akumulasi backlog.
- [src/sbc_stream.h](src/sbc_stream.h) dan [src/sbc_stream.cpp](src/sbc_stream.cpp): stream encoder SBC C++17 berbasis AOSP `sbc_enc` (44,1/48 kHz, stereo/joint stereo, bitpool 2–53, MTU tervalidasi, non-zero SSRC). Menegakkan guard satu instance aktif karena `third_party/sbc_encoder/srce/sbc_encoder.c` menyimpan state filterbank global.
- [tests/encode.cpp](tests/encode.cpp), [tests/p1_stream_tests.cpp](tests/p1_stream_tests.cpp), [tests/p1_offline.py](tests/p1_offline.py), dan [tests/continuity.py](tests/continuity.py): harness verifikasi CTest offline.

| Pemeriksaan project | Hasil 29 Desember 2026 |
|---|---|
| MSVC 19.51 x64, Ninja, RelWithDebInfo (`/W4`) | Build bersih 32 langkah berhasil, 0 warning pada target project. |
| CTest `protocol` ([p1_protocol.c](tests/p1_protocol.c)) | **LULUS** — 43 checks, 0 failures. |
| CTest `stream_tests` ([p1_stream_tests.cpp](tests/p1_stream_tests.cpp)) | **LULUS** — 3.729 checks, 0 failures. Mencakup validasi config, empty/null input, reload & format change 48 kHz S16LE → 96 kHz S24LE, callback failure tanpa backlog, mode guard ABR, singleton guard SBC, serta encoding SBC 44,1/48 kHz (joint stereo bitpool 53 dan stereo bitpool 35). |
| CTest `packets` ([p1_offline.py](tests/p1_offline.py) `--project --strict-rtp`) | **LULUS** — 32/32 stream lulus (`0/32` selisih RTP clock AOSP), waktu proses `0,088–0,386 detik` termasuk startup, MTU 678 ditolak. |
| CTest `continuity` ([continuity.py](tests/continuity.py) + `ldacdec_wav.exe`) | **LULUS** — 8/8 skenario (`44,1/48/88,2/96 kHz` × `switch`/`abr`), RTP tick tepat `{128}`/`{256}`, `min waveform similarity >= 0,99992` tanpa realignment pasca perubahan bitrate. |
| CTest keseluruhan | **4/4 lulus (100%)** (`avdtp_tests` dan `service_tests` milik subproject upstream dinonaktifkan di CTest). |

```powershell
# Reproduksi build dan CTest project dari Developer PowerShell x64
# Opsional: -DLDAC_ARCHIVE="C:\path\to\candidate.zip" dan -DLDAC_DECODER="C:\path\to\ldacdec_wav.exe"
$build = Join-Path $env:TEMP ("hires-p1b-" + [guid]::NewGuid())
cmake -S . -B $build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build $build --parallel 4
ctest --test-dir $build -j 4 --output-on-failure
```

Tanpa `-DLDAC_DECODER`, test `continuity` tetap memverifikasi struktur frame, perubahan ukuran frame switch/ABR, dan RTP clock, sambil mencetak `NOT RUN` untuk skor waveform decoder. Semua hasil di atas tetap bersifat offline user mode; belum ada uji kernel, radio, headset, atau latency akustik.
