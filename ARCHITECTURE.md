# Windows Audio Control · Arsitektur

**31 Desember 2026 · Rencana untuk inti app. Kode yang sudah ada: baca perangkat, app dan ikonnya, serta pencarian gambar.** Arsitektur driver dan codec yang sudah dibangun ada di [CODEC_ARCHITECTURE.md](CODEC_ARCHITECTURE.md).

## Gambaran

```text
Tray dan Settings (WPF, user biasa, tanpa admin)
  ├─ daftar perangkat, notifikasi, volume, mute → Core Audio (API resmi)
  ├─ ganti default device                       → IPolicyConfig (internal Windows)
  ├─ perangkat per app                          → AudioPolicyConfig (internal Windows)
  ├─ preset                                     → presets.json di %LOCALAPPDATA%
  ├─ PEQ                                        → file konfigurasi → Equalizer APO di audiodg.exe
  └─ add-on codec, kalau terpasang              → named pipe → WindowsHiResBtSvc → WhbtBth.sys
```

App inti hanya mengirim perintah ke Windows. App tidak menyentuh aliran audio, jadi tidak menambah latency dan audio tetap jalan kalau app ditutup atau crash.

Semua ini berjalan di proses app, bukan di service. Default device, volume dan aturan per app milik sesi pengguna yang login, sedangkan service berjalan di session 0. Karena itu inti app tidak memerlukan `WindowsHiResBtSvc`.

**Hak akses.** Setup selalu berjalan sebagai administrator (`requireAdministrator`). App tetap `asInvoker`, karena app administrator memunculkan UAC tiap kali login, menurunkan hak admin ke app yang dibukanya, dan tidak menerima drag and drop dari Explorer. Pekerjaan yang butuh administrator didaftarkan oleh Setup, bukan dijalankan oleh app.

## API yang dipakai

| Kebutuhan | Antarmuka | Status |
|---|---|---|
| Daftar perangkat, default per role, notifikasi | [`IMMDeviceEnumerator`](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nn-mmdeviceapi-immdeviceenumerator) | Resmi |
| Volume dan mute perangkat | [`IAudioEndpointVolume`](https://learn.microsoft.com/en-us/windows/win32/api/endpointvolume/nn-endpointvolume-iaudioendpointvolume) | Resmi |
| Daftar app, volume dan mute per app | [`IAudioSessionManager2`](https://learn.microsoft.com/en-us/windows/win32/api/audiopolicy/nn-audiopolicy-iaudiosessionmanager2) | Resmi |
| Ikon dan nama asli app | `IShellItemImageFactory`, dari file program atau `shell:AppsFolder` untuk app Store | Resmi. Kode: [AppIdentity.cs](ui/WindowsHiResBt.Core/AppIdentity.cs) |
| Gambar perangkat | API pencarian iFixit, lalu Wikimedia Commons | Publik. Kode: [PictureSearch.cs](ui/WindowsHiResBt.Core/PictureSearch.cs) |
| Ganti default device | `IPolicyConfig::SetDefaultEndpoint` | Tidak resmi. Dipakai SoundSwitch, EarTrumpet dan sejenisnya |
| Perangkat per app | `Windows.Media.Internal.AudioPolicyConfig` | Tidak resmi. IID-nya pernah berubah antarversi Windows |
| Buka pengaturan Windows | `ms-settings:sound` | Resmi, jalan cadangan kalau dua baris di atas gagal |

Rujukan untuk yang tidak resmi: [interop SoundSwitch](https://github.com/Belphemur/SoundSwitch/blob/dev/SoundSwitch.Audio.Manager/Interop/Interface/Policy/Extended/IAudioPolicyConfig.cs) (GPL-3.0, jadi hanya dibaca, kodenya tidak disalin) dan [catatan toggle-audio](https://github.com/hotdogee/toggle-audio/blob/main/docs/research/core-audio-api.md).

```text
IPolicyConfig
  CLSID  870AF99C-171D-4F9E-AF0D-E63DF40C2BC9
  IID    F8679F50-850A-41CF-9C72-430F290290C8
  SetDefaultEndpoint(endpointId, role)          vtable 13, dipanggil sekali per role

AudioPolicyConfig (Windows 11)
  IID    AB3D4648-E242-459F-B02F-541C70306324
  SetPersistedDefaultAudioEndpoint(pid, flow, role, deviceId)    vtable 25
  GetPersistedDefaultAudioEndpoint(...)                          vtable 26
```

**Role.** Windows menyimpan tiga default untuk tiap arah: console, multimedia dan communications. App menampilkan console dan multimedia sebagai `Output` atau `Input`, dan communications sebagai `Calls`. Dua yang pertama selalu diganti bersama.

**Per app.** Panggilan memakai process ID, tetapi Windows menyimpan aturannya per file program. ID perangkat di sini memakai bentuk panjang (`\\?\SWD#MMDEVAPI#…`), dan string kosong menghapus aturan.

### Yang sudah diperiksa di Axioo

Pemeriksaan read-only pada 31 Desember 2026, Windows 11 build 26300.10253:

- Kedua antarmuka tidak resmi di atas bisa dibuat dan menerima IID tersebut.
- Tiga output dan dua input terbaca. Default communications menunjuk ke perangkat yang berbeda dari output utama, persis masalah yang ingin ditampilkan app.
- **Belum diperiksa:** perintah mengganti apa pun, serta baca aturan per app, karena tidak ada app yang bersuara. Itu pekerjaan M1 di [ROADMAP.md](ROADMAP.md).

## Aturan implementasi

1. **Satu file untuk interop tidak resmi**, di `ui/WindowsHiResBt.Core`. Kalau update Windows mengubahnya, hanya file itu yang diperbaiki.
2. **Baca kembali setelah tiap perubahan.** UI menampilkan hasil baca. Kode `S_OK` saja tidak cukup sebagai bukti.
3. **Windows adalah sumber keadaan.** App tidak menyimpan salinan default device. Perubahan dari Windows Settings atau app lain masuk lewat notifikasi. App tidak melawannya.
4. **Notifikasi datang dari thread lain.** Pindahkan ke UI thread, dan jangan memanggil balik Core Audio dari dalam callback.
5. **Tanpa dependency baru.** Interop COM ditulis langsung, sama seperti UI yang sekarang tidak memakai paket NuGet.
6. **`--demo` tetap jalan** untuk inti app, supaya UI bisa dites tanpa mengubah audio.

## Preset

```json
{
  "version": 1,
  "presets": [
    {
      "name": "Zoom",
      "output": { "id": "{0.0.0.00000000}.{…}", "name": "Headphones (WH950NB)" },
      "input": { "id": "{0.0.1.00000000}.{…}", "name": "Microphone Array" },
      "calls": { "id": "same", "name": "Same as output" },
      "callMic": { "id": "same", "name": "Same as input" },
      "volume": 60,
      "micVolume": 75,
      "micMuted": false,
      "equalizer": "Flat"
    }
  ]
}
```

Bagian yang tidak ada berarti `Don't change`, kecuali `callMic`: tanpa bagian itu, `calls` dengan ID `same` juga mengembalikan mic call ke input. `id` menentukan perangkat, `name` hanya untuk ditampilkan. ID bisa berubah setelah headset di-pair ulang atau driver dipasang ulang. Dalam kasus itu app meminta pengguna memilih lagi dan tidak menebak dari nama.

Urutan menerapkan preset:

1. Periksa semua perangkat. Kalau ada yang tidak aktif, berhenti sebelum mengubah apa pun.
2. Catat keadaan sekarang untuk `Undo` dan rollback.
3. Ganti output, input dan call, lalu volume dan mute, lalu profil EQ.
4. Baca kembali. Kalau ada langkah yang gagal, kembalikan langkah sebelumnya dan laporkan langkah yang gagal.

`Undo` menyimpan satu keadaan terakhir di memori. File ditulis ke file sementara lalu ditukar, supaya tidak rusak kalau laptop mati di tengah.

## PEQ lewat Equalizer APO

[APO](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-processing-object-architecture) adalah COM DLL user mode yang dimuat Windows ke `audiodg.exe`. Kita tidak membuat APO sendiri karena [distribusinya harus lewat Hardware Dev Center](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/deploying-audio-processing-objects). Equalizer APO dipasang pengguna, dan app menulis konfigurasinya seperti yang dilakukan GUI Peace.

| Hal | Fakta |
|---|---|
| Lokasi konfigurasi | Registry `HKLM\SOFTWARE\EqualizerAPO`, value `ConfigPath` |
| Hak tulis | [Installer-nya](https://github.com/mirror/equalizerapo/blob/master/Setup/Setup.nsi) memberi akses penuh ke folder `config` untuk semua user, jadi app tidak perlu admin |
| Pilih perangkat | [`Device:`](https://github.com/mirror/equalizerapo/blob/master/Wiki/Configuration%20reference.txt) mencocokkan nama atau GUID endpoint. App memakai GUID |
| Berlaku | File dibaca ulang otomatis saat berubah |
| Baris salah | Diabaikan tanpa pesan, jadi app harus memvalidasi sebelum menulis |
| Harga | Installer menulis `DisableProtectedAudioDG=1`, yang mematikan pemeriksaan signature APO di seluruh PC |
| Lisensi | GPL-2.0. App tidak membundel atau menautkan programnya, hanya menulis file teks |

App hanya memiliki satu file, `WindowsAudioControl.txt`:

```text
Device: {11111111-2222-3333-4444-555555555555}
Preamp: -4.0 dB
Filter 1: ON LSC Fc 105 Hz Gain 4.0 dB Q 0.70
Filter 2: ON PK Fc 2800 Hz Gain -2.5 dB Q 1.40
```

`config.txt` milik pengguna hanya ditambah satu baris `Include: WindowsAudioControl.txt` di akhir, setelah pengguna menyetujui dan salinan cadangannya dibuat. Preamp dihitung dari puncak respons gabungan semua filter, bukan dari gain terbesar satu band.

Harus dibuktikan di M5: apakah pilihan `Device:` dalam file Include terbawa ke file induk, cara mendeteksi APO yang terlepas dari perangkat, dan perilakunya pada headset Bluetooth.

## Batas kepercayaan

- `presets.json` dan profil EQ bisa diubah program lain. Batasi ukuran, periksa rentang angka dan panjang nama, dan tolak file yang tidak valid tanpa menimpanya.
- Nama preset dan perangkat tidak pernah masuk ke file Equalizer APO. Isinya hanya GUID dan angka yang dibuat app.
- App tidak menjalankan installer Equalizer APO dan tidak mengubah `DisableProtectedAudioDG`, Secure Boot atau Memory Integrity.
- Diagnostics tetap menyamarkan ID perangkat. Nama app yang sedang bersuara tidak masuk ke diagnostics.
- Batas kepercayaan service dan driver ada di [CODEC_ARCHITECTURE.md](CODEC_ARCHITECTURE.md).

## Yang memerlukan signed driver

Channel virtual seperti Sonar, mic virtual dan EQ berbeda per app pada output yang sama memerlukan perangkat audio virtual. Perangkat seperti itu adalah kernel driver, contohnya [SysVAD](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/sysvad-virtual-audio-device-driver-sample/), dan terkena [Windows Driver Policy](https://support.microsoft.com/en-us/windows/hardware/drivers/the-windows-driver-policy). Tidak dikerjakan.
