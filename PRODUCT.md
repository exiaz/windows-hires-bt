# Windows Hi-res BT

Keputusan produk dari pemilik, 29 Desember 2026. Dokumen ini menetapkan arah produk. Kriteria angka di [roadmap](ROADMAP.md) adalah usulan engineering yang perlu dikalibrasi.

## Tujuan

Pengguna memilih headphone di Windows, lalu mendengar musik, video, game dan audio aplikasi lain melalui satu jalur stereo. Pengguna dapat melihat codec yang benar-benar berjalan, memilih antara kualitas dan respons, serta kembali ke driver bawaan bila perlu. Tidak perlu plugin khusus untuk setiap aplikasi.

Prioritas utama adalah audio HQ dan latency rendah. Keduanya diukur per perangkat karena bitrate tinggi, buffering, DSP headset dan kondisi radio bisa saling memengaruhi. Video conference dan Discord bersifat tambahan. Penggunaan pertama bersifat pribadi dengan kemungkinan open-source.

## Pengalaman yang harus berhasil

1. **Mendengarkan musik.** Pilih WH950NB atau ROSE CAMBRIAN, cek dukungan yang dilaporkan saat terhubung, lalu aktifkan LDAC. Mode otomatis mengutamakan kualitas tertinggi yang stabil. Setelah reconnect, preferensi perangkat tetap tersedia.
2. **Menonton atau bermain.** Pilih profil Low latency dari tray. Aplikasi menyesuaikan buffering yang sudah diuji. Pengguna dapat melihat jika perubahan menunggu reconnect. Profil ini tidak menjanjikan angka latency tertentu atau dukungan aptX LL.
3. **Sinyal memburuk.** Turunkan bitrate LDAC lebih dahulu. Pulihkan bertahap setelah stabil. Tampilkan perubahan bitrate di tray tanpa notifikasi berulang. Jika codec aktif berubah, kirim satu notifikasi yang menyebut perangkat, codec lama, codec baru dan alasan jika diketahui.
4. **Berpindah ke Galaxy Buds.** Gunakan driver Windows untuk AAC bila tersedia. Jangan menerapkan pengaturan LDAC headset lain. Jika codec aktif tidak dapat dibaca, tampilkan ketidakpastian tersebut.
5. **Masuk panggilan.** Prioritaskan mic laptop untuk eksperimen stereo. Jika Windows beralih ke HFP, jelaskan penurunan kualitas dan periksa pemulihan A2DP setelah panggilan. Jangan mengganti input default tanpa tindakan pengguna.
6. **Pemulihan.** Jika pengaturan gagal, kembalikan konfigurasi terakhir yang berhasil. Pemulihan driver Microsoft tersedia terpisah, termasuk ketika UI atau service gagal.

## Cakupan dibandingkan referensi

Referensi perilaku adalah [Alternative A2DP Driver](https://www.bluetoothgoodies.com/a2dp/) dan [FAQ](https://www.bluetoothgoodies.com/a2dp/faq/). Desain, kode dan protokol implementasi dikembangkan secara independen.

| Fitur | Target versi pribadi pertama | Tahap lanjut atau batas |
|---|---|---|
| Audio seluruh sistem | Satu output stereo aktif lewat Windows audio engine, shared mode | Exclusive mode dan beberapa sink serentak di luar target awal |
| Pilihan driver per perangkat | Opt-in, status binding, reconnect dan restore ke Microsoft | Jangan mengganti driver semua perangkat dengan satu tindakan |
| LDAC | Auto bitrate, status aktual, pilihan sample rate yang kompatibel, input PCM hingga 24-bit/96 kHz jika tersedia | Fixed bitrate manual dan tuning lanjutan setelah Auto terbukti stabil |
| SBC | Encoder interoperabel untuk jalur A2DP sendiri dan fallback jika tersedia | Bitpool, joint stereo, dual channel dan opsi lanjutan setelah pengujian |
| AAC | Pertahankan AAC native melalui driver Windows | Pemilihan AAC dan bitrate manual di driver sendiri perlu encoder dan pengujian terpisah |
| aptX, HD, LL, Adaptive | Pertahankan kemampuan jalur Windows bila tersedia | Evaluasi implementasi, hak penggunaan dan hardware sebelum menjanjikan dukungan tambahan |
| Kualitas dan latency | Profil High quality dan Low latency per perangkat, keduanya memakai bitrate otomatis pada LDAC | Jangan menyamakan latency dengan bitrate atau kedalaman antrean |
| Status dan diagnosis | Codec aktif, sample rate, target bitrate, indikasi fallback dan ringkasan sesi lokal | Tidak mengklaim throughput radio, lossless atau sertifikasi Hi-Res |
| Panggilan | Jangan merusak fungsi mic Windows yang sudah berjalan. Uji transisi HFP | Integrasi aplikasi meeting khusus dan tuning mic ditunda |

## Perangkat dalam cakupan

Semua sink audio yang teridentifikasi selain FiiO BR13 masuk rencana pengujian. Urutan di bawah memudahkan diagnosis dan tidak mengurangi cakupan. Catatan pairing hanya dipakai untuk menyusun daftar awal.

| Target | Ekspektasi awal | Bukti yang dibutuhkan |
|---|---|---|
| [Edifier WH950NB](https://www.edifier.com/us/p/over-ear-on-ear-headphones/WH950NB) | Kandidat LDAC pertama | Verifikasi revisi, mode LDAC dan efek multipoint. Bandingkan dengan SBC. |
| [ROSE CAMBRIAN](https://www.gohifi-audio.com/products/rose-technics-cambrian) | Kandidat LDAC kedua, indikasi AAC dari katalog pihak ketiga | Baca capabilities unit fisik dan cek mode single-device serta multipoint. |
| [Galaxy Buds2](https://news.samsung.com/global/the-next-chapter-in-mobile-innovation-unfold-your-world-with-galaxy-z-fold3-5g-and-galaxy-z-flip3-5g) dan [Galaxy Buds3 FE](https://news.samsung.com/global/samsung-introduces-galaxy-buds3-fe-with-iconic-design-enhanced-sound-and-galaxy-ai-integration) | AAC/SBC via Microsoft | Uji tiap model secara terpisah. Pastikan pairing, volume, playback dan mic tetap berfungsi. |
| Terra 3 Mini S, BLS-B21, ASHLEY | Codec belum diketahui | Identifikasi perangkat fisik, catat capabilities masing-masing, bandingkan dengan baseline. |
| Entri generik `Bluetooth` | Identitas belum diketahui | Cocokkan ke perangkat fisik sebelum uji. Hindari penghitungan ganda dan keluarkan jika ternyata BR13. |

**FiiO BR13 dikecualikan atas permintaan pemilik**, termasuk sebagai alat ukur. Entri BLE, AVRCP dan Hands-Free tidak dihitung sebagai headset tambahan. Perangkat yang belum tersedia dicatat sebagai belum diuji.

## Batas versi pertama

- Windows 11 x64 pada Axioo Mybook Hype 5 AMD X6. Radio utama MediaTek. USB UGREEN hitam dengan antena adalah kandidat pembanding. Model dan kelas perangkat belum diketahui.
- UI berbahasa Inggris, Windows 11 Fluent, tray ringkas dan halaman pengaturan per perangkat. Tidak memerlukan akun atau cloud.
- Hi-Res berarti kemampuan memproses format yang didukung sepanjang jalur. Tidak memaksa upsampling sumber 44,1 kHz ke 96 kHz. LDAC tetap lossy.
- Tidak mencakup EQ, pemutar musik, fitur recording, penggantian seluruh Bluetooth stack, LE Audio atau distribusi publik pada fase awal.
- Kesiapan versi pribadi memerlukan bukti audio nyata, pengukuran latency, hasil per perangkat dan rollback. Keberhasilan encoder offline saja belum memenuhi tujuan.
