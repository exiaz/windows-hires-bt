# Add-on codec · Arsitektur

**Ditulis 29 Desember 2026 sebagai usulan awal.** Dokumen ini menjelaskan driver, service dan encoder LDAC/SBC. Arsitektur app utama ada di [ARCHITECTURE.md](ARCHITECTURE.md). Setelah tulisan ini dibuat, driver, service dan encoder sudah dibangun dan SBC lulus di VM. Kalimat yang menyebut sesuatu belum ada atau belum dibangun menggambarkan keadaan 29 Desember. Hasil terbaru ada di [CODEC_ROADMAP.md](CODEC_ROADMAP.md).

## Yang diketahui

- Laptop uji awal adalah Axioo Mybook Hype 5 AMD X6, Windows 11 Pro 26H2 x64 build 26300.10253, MediaTek Bluetooth Adapter 1.1037.0.395. Perangkat A2DP yang diperiksa memakai `BthA2dp` dan `microsoft_bluetooth_a2dp_src.inf`. Tidak ada Bluetooth audio endpoint aktif saat pemeriksaan. Daftar pairing tidak membuktikan codec aktif.
- Secure Boot dan Memory Integrity aktif. Visual Studio Build Tools 2026 dengan C++ terdeteksi. SDK 10.0.26100.0 tersedia, tetapi folder `km` tidak ditemukan di include path tersebut. Kesiapan WDK belum terbukti. Verifikasi pasangan SDK/WDK, toolset dan sample build melalui [panduan Microsoft](https://learn.microsoft.com/en-us/windows-hardware/drivers/download-the-wdk).
- [Windows Classic Audio](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/bluetooth-classic-audio) memilih codec bersama untuk A2DP. AAC tersedia di Windows 11. Membuka mic headset atau stream Communications dapat mengalihkan audio ke HFP. Kemampuan ini perlu diuji ulang ketika profile driver diganti.
- [Microsoft](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/bluetooth-profile-drivers-overview) menyediakan DDI untuk profile driver L2CAP. Dokumentasi itu belum membuktikan bahwa Windows mengizinkan pengambilalihan AVDTP per perangkat. [A2DP sideband offload](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-sideband-a2dp-offload) bergantung pada controller dan jalur hardware. Jangan mengasumsikan dukungan tersebut pada MediaTek.

## Dasar pengembangan dan hasil REA

**29 Desember 2026.** Gunakan Alternative A2DP Driver 1.9.1.1 sebagai baseline fitur dan pembanding perilaku. Untuk implementasi, evaluasi source terbuka terlebih dahulu. [EULA Luculent §§3–4 dan addendum](https://www.bluetoothgoodies.com/a2dp/eula/) membatasi penggunaan object code, modifikasi, distribusi dan reverse engineering dengan pengecualian yang dinyatakan di sana. Komponen OSS mengikuti lisensinya masing-masing. Tidak ditemukan izin menjadikan driver proprietary sebagai source fork. Ambil kode OSS dari upstream dengan provenance yang dapat diverifikasi.

| Pemeriksaan lokal tanpa eksekusi installer | Hasil dan batas bukti |
|---|---|
| MSI resmi, SHA-256 `791b38530605a58d784347a6d94adb962148d1dd6651c330b81ebd2ecbab05e0` | REA 6.8.0 menolak container MSI. Windows Installer dibuka read-only dan CAB dibaca dengan 7-Zip. Windows melaporkan signature MSI valid atas nama Luculent Systems, LLC. |
| REA `inspect-pe-certificates` | Tiga executable x64 teridentifikasi sebagai aplikasi konfigurasi, installer driver dan service menurut nama file serta tabel MSI. Struktur package mendukung pemisahan tiga peran tersebut. Lokasi encoder dan mekanisme IPC vendor tidak diketahui. |
| REA `inspect-artifact` | Kedua file `AltA2DP.sys` dikenali sebagai PE. INF membedakan x64 dan ARM64 dengan versi driver 1.9.0.1. Parser sertifikat REA mencapai batas nesting ASN.1 pada keduanya. Windows Authenticode melaporkan keduanya valid. Hasil ini tidak membuktikan kelayakan loading di kernel. |
| INF dan PnP | INF kelas MEDIA menargetkan UUID Audio Sink 0x110B. UUID ini juga ada pada perangkat lokal. Mekanisme pemilihan satu instance oleh installer belum diuji. Jangan mengasumsikan generic match aman. |

**Temuan pada Axioo.** Dalam daftar Hardware IDs A2DP, WH950NB dan CAMBRIAN hanya memiliki bentuk `UUID_LOCALMFG`. Galaxy Buds2 dan Buds3 FE berbagi VID/PID, demikian pula BLS-B21 dan ASHLEY. UUID, LOCALMFG, nama dan VID/PID tidak cukup sebagai kunci unik. Resolusi target harus memakai instance PnP saat ini, memeriksa relasi container dan meminta pemilihan ulang jika ambigu. Jangan menyimpan instance ID mentah dalam laporan publik.

### Kandidat codebase

1. [Audit P1](P1_AUDIT.md) atas [ldac-a2dp-windows pada b616e01](https://github.com/yariktop133/ldac-a2dp-windows/tree/b616e01a514af840e99d454051175b4a50518f54) mendukung adaptasi encoder, core AVDTP dan simulator. Adapter lokal [ldac_stream.h](src/ldac_stream.h) dan [sbc_stream.h](src/sbc_stream.h) sudah meluluskan verifikasi P1 offline (4/4 CTest, strict RTP 0/32 selisih, kontinuitas switch/ABR dengan decoder independen, dan SBC 44,1/48 kHz). Driver KMDF/ACX belum dibangun. [Template INF](https://github.com/yariktop133/ldac-a2dp-windows/blob/b616e01a514af840e99d454051175b4a50518f54/driver/LdacA2dp/LdacA2dp.inx) menargetkan JBL termasuk AVRCP. Jangan menggunakan installer upstream untuk Axioo.
2. [RafiMota/open-a2dp](https://github.com/RafiMota/open-a2dp) adalah pembanding rancangan dengan dukungan codec lebih luas. Periksa kematangan jalur kernel dan lisensi tiap dependency sebelum reuse. [birdybro/OpenA2DP](https://github.com/birdybro/OpenA2DP) adalah utilitas kontrol GPL-3.0 yang mengandalkan driver terpasang untuk pengaturan AltA2DP.
3. Tentukan pilihan antara adaptasi KMDF/ACX dan rancangan di bawah setelah audit source, build offline, pemeriksaan keamanan dan eksperimen binding. Jika menggunakan source upstream, pertahankan LICENSE, NOTICE, attribution dan riwayat perubahan yang diwajibkan. Belum ada source pihak ketiga yang diimpor.

## Eksperimen penentu kelayakan

| Pertanyaan | Eksperimen pada target lab | Bukti untuk melanjutkan |
|---|---|---|
| Bisakah satu sink dipilih? | Petakan instance audio sink, service UUID, driver rank, driver awal dan relasi PnP tanpa menulis konfigurasi. Uji binding opt-in hanya untuk instance lab. | Hanya target berubah. Sink kontrol tetap memakai Microsoft, termasuk setelah reboot dan pairing ulang. |
| Siapa yang memiliki AVDTP? | Uji [L2CAP client](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/creating-a-l2cap-client-connection-to-a-remote-device) ke PSM 0x0019, lalu [koneksi masuk](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/accepting-l2cap-connections-in-a-bluetooth-profile-driver) dan konflik registrasi dengan stack bawaan. Periksa SDP lokal dan remote. | Signaling dan media channel dapat dibuka dan ditutup. Catat arah koneksi yang berhasil, status BRB dan MTU. Reconnect dari headset harus dibuktikan terpisah. |
| Bisakah Windows mengirim PCM? | Bangun endpoint render stereo kecil berdasarkan [SysVAD](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/sysvad-virtual-audio-device-driver-sample/). Ukur posisi clock, format PCM dan cancel saat cabut perangkat. | PCM dari dua aplikasi sampai ke encoder melalui audio engine. Tidak ada loopback, output ganda atau endpoint tertinggal. |
| Bisakah pengguna kembali ke driver awal? | Uji rollback pada instalasi berhasil, instalasi terputus, service gagal dan reboot. | Binding awal kembali, audio Windows terdengar dan status perangkat kontrol tetap sama. |

**Batas keputusan.** Jika binding mengubah semua sink, stack menolak channel, hanya tersedia API privat, atau rollback tidak stabil, hentikan jalur kernel ini. Catat hasil dan alternatif untuk diputuskan. Virtual endpoint saja tidak mengirim LDAC. USB transmitter yang memiliki encoder sendiri adalah perubahan produk dan tidak otomatis menggantikan target driver.

## Jalur data yang diusulkan

```text
Windows apps → Audio engine → Render endpoint → Bounded PCM queue
                                                     ↓
Tray UI ⇄ Local service ⇄ Session policy → SBC / LDAC encoder
                  ↕                                  ↓
             AVDTP signaling                  RTP media packets
                  ↕                                  ↓
             Bluetooth profile driver ⇄ BthPort / L2CAP → Sink
```

- **Kernel.** Batasi tanggung jawab pada PnP, power, clock dan buffer endpoint, operasi L2CAP serta cancel. Bentuk satu atau dua driver ditentukan oleh eksperimen binding. Jangan memindahkan encoder ke kernel hanya untuk mempercepat prototipe.
- **Service.** Satu sesi stereo aktif dahulu. Kelola konfigurasi per perangkat, discovery, negosiasi, pacing berdasar jumlah sampel, antrean terbatas dan recovery. Pisahkan session state dari UI. UI ditutup tidak menghentikan musik.
- **UI.** Berjalan tanpa admin. Tampilkan snapshot bernomor sesi dan abaikan event lama. Elevation hanya untuk operasi instalasi atau pemulihan yang dipilih. Service tidak menerima path paket sembarang atau perintah shell dari UI.
- **Batas kepercayaan.** ACL khusus service untuk device interface. Validasi versi pesan, identitas pemanggil, ukuran, offset dan lifetime buffer. Validasi capabilities dari peer. Gunakan cancel dan timeout terbatas. Saat service mati, hentikan aliran, lepaskan buffer dan laporkan gangguan. Jangan menulis PCM, alamat Bluetooth atau nama perangkat pribadi ke log default.

## Kontrak sesi

1. Baca identitas sink dan driver yang terikat. Bedakan perangkat terdaftar, terhubung, siap dan streaming. Batalkan profil lama bila identitas berubah setelah pairing ulang.
2. Temukan endpoint sink melalui AVDTP Discover dan Get Capabilities. Cocokkan codec, channel mode dan sample rate dengan kemampuan lokal. Jangan mengandalkan nama model.
3. Jalankan Set Configuration dan Open. Setelah media channel terbuka, validasi MTU hasil negosiasi L2CAP sebelum inisialisasi encoder dan Start. Laporkan codec aktif hanya setelah konfigurasi diterima dan media benar-benar mengalir. Laporkan status tidak diketahui untuk driver Windows jika tidak ada sumber tepercaya.
4. Tangani Suspend, Close, Abort, penolakan peer dan timeout. Perubahan format atau codec yang perlu renegosiasi harus terlihat sebagai pending. Simpan konfigurasi terakhir yang berhasil terpisah dari pilihan baru.
5. Saat suspend Windows, radio hilang atau perangkat diputus, batalkan I/O dan buang paket lama. Setelah resume, baca ulang capabilities. Uji AVRCP, volume dan HFP secara terpisah. Jangan mengklaim ketiganya tetap berfungsi hanya karena musik terdengar.

Rujukan protokol memakai [A2DP 1.4.1 §4.2](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/a2dp_v1-4-1_1752513648/A2DP_v1.4.1/out/en/index-en.html) dan [AVDTP 1.3 beserta errata](https://www.bluetooth.com/specifications/specs/a-v-distribution-transport-protocol-1-3/). SBC wajib bagi A2DP Source. LDAC adalah codec vendor-specific.

## Encoder dan pengukuran

Evaluasi [AOSP libldac](https://android.googlesource.com/platform/external/libldac/+/refs/heads/main/) dalam user mode. Pin commit, periksa LICENSE dan NOTICE, lalu uji build x64. Gunakan [header API](https://android.googlesource.com/platform/external/libldac/+/refs/heads/main/inc/ldacBT.h) dan [contoh packetization AOSP](https://android.googlesource.com/platform/packages/modules/Bluetooth/+/refs/heads/main/system/stack/a2dp/a2dp_vendor_ldac_encoder.cc) sebagai referensi terbuka.

| Sample rate encoder | MQ | SQ | HQ |
|---|---:|---:|---:|
| 44,1 atau 88,2 kHz | 303 kbps | 606 kbps | 909 kbps |
| 48 atau 96 kHz | 330 kbps | 660 kbps | 990 kbps |

Angka ini adalah target nominal. Ukur payload codec per detik dari byte yang dihasilkan dan durasi sampel. Pisahkan dari overhead transport, throughput radio dan data yang diterima sink. Format PCM 24-bit tidak membuktikan transmisi lossless. Pertahankan sample rate sumber bila format endpoint dan peer mengizinkan. Laporkan resampling yang diketahui.

Uji batas MTU 678, 679 dan nilai hasil negosiasi. Header LDAC menetapkan minimum 679 byte. Verifikasi ukuran keseluruhan paket, jumlah frame, sequence dan timestamp RTP termasuk wraparound. Inisialisasi ulang encoder jika format, channel mode atau MTU berubah. [LDAC ABR](https://android.googlesource.com/platform/external/libldac/+/refs/heads/main/abr/inc/ldacBT_abr.h) memerlukan kedalaman antrean TX dan interval konsisten. Kalibrasi terhadap gangguan nyata sebelum mengaktifkan adaptasi. Jika data tidak tersedia, jangan tampilkan kualitas sinyal rekaan.

Untuk AAC native, pertahankan binding Microsoft pada perangkat terkait. Jika perlu AAC yang bisa dikontrol di driver sendiri, evaluasi [Media Foundation AAC-LC](https://learn.microsoft.com/en-us/windows/desktop/medfound/aac-encoder), framing A2DP, bitrate dan interoperabilitas secara terpisah. Kemampuan membuat file AAC tidak membuktikan kemampuan streaming AAC.

## Signing dan distribusi

Pertahankan Secure Boot dan [Memory Integrity](https://learn.microsoft.com/en-us/windows/security/hardware-security/enable-virtualization-based-protection-of-code-integrity) pada laptop utama. Gunakan target lab terisolasi dan jalur signing yang didukung. Uji Driver Verifier hanya pada target yang dapat dipulihkan. Simpan kunci di luar Git.

Sebelum distribusi, periksa ulang [opsi signing Microsoft](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/driver-signing-offerings), biaya dan kelayakan Partner Center, sertifikat EV, HLK/WHCP sesuai jalur rilis, [kualifikasi Bluetooth SIG](https://www.bluetooth.com/develop-with-bluetooth/qualify/), lisensi implementasi, hak paten dan penggunaan merek. Attestation untuk pengujian tidak menunjukkan sertifikasi Windows. Lisensi source encoder tidak otomatis memberikan izin logo atau sertifikasi Hi-Res.
