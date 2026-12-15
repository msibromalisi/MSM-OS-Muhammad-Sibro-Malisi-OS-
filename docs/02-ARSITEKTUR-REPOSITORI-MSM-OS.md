# Arsitektur Target Repositori MSM OS

## Prinsip

MSM OS adalah sistem operasi independen. Kernel tidak boleh bergantung pada kernel Linux, Windows, macOS, atau Android. Bahasa MSM dan layanan inti dikembangkan sebagai bagian dari ekosistem sendiri. Kompatibilitas sistem lain dibangun sebagai lapisan terpisah dan tidak mengubah identitas kernel.

Bahasa Indonesia menjadi bahasa utama untuk dokumentasi, antarmuka, pesan kesalahan, perintah, dan materi pengembang. Nama simbol teknis, ABI, format biner, serta protokol dapat mengikuti standar interoperabilitas yang diperlukan.

## Struktur sasaran

Struktur berikut adalah sasaran bertahap. Direktori belum dianggap terimplementasi hanya karena tercantum di dokumen ini.

```text
/
├── README.md
├── LICENSES/
├── CONTRIBUTING.md
├── SECURITY.md
├── docs/
│   ├── keputusan-arsitektur/
│   ├── spesifikasi/
│   ├── audit/
│   ├── pengujian/
│   └── panduan/
├── kernel/
│   ├── inti/
│   ├── arsitektur/
│   │   ├── x86_64/
│   │   └── arm64/
│   ├── boot/
│   ├── memori/
│   ├── proses/
│   ├── interupsi/
│   └── keamanan/
├── boot/
│   ├── firmware/
│   ├── loader/
│   └── image/
├── bahasa-msm/
│   ├── spesifikasi/
│   ├── lexer/
│   ├── parser/
│   ├── pemeriksa-tipe/
│   ├── ir/
│   ├── backend/
│   ├── runtime/
│   └── pustaka-inti/
├── layanan/
│   ├── proses/
│   ├── berkas/
│   ├── jaringan/
│   ├── perangkat/
│   └── keamanan/
├── antarmuka/
│   ├── compositor/
│   ├── shell/
│   ├── tema/
│   └── msm-visual/
├── aplikasi/
├── kompatibilitas/
│   ├── windows/
│   ├── linux/
│   ├── android/
│   └── macos/
├── perangkat/
│   ├── x86_64/
│   └── arm64/
├── alat/
│   ├── pembangun/
│   ├── penguji/
│   └── pembuat-image/
└── pengujian/
    ├── unit/
    ├── integrasi/
    ├── qemu/
    └── perangkat-fisik/
```

## Arsitektur platform

### Tahap pertama: PC x86-64

Target awal adalah boot UEFI pada mesin x86-64. Sebelum implementasi dipilih, catat dan tetapkan:
- kontrak firmware dan bootloader;
- format executable kernel dan ABI;
- entry point dan stack awal;
- peta memori boot dan kepemilikan halaman;
- interrupt controller, timer, dan serial console;
- linker script dan aturan relocasi;
- format image dan prosedur boot QEMU.

Pilihan boot protocol tidak boleh dicampur secara implisit. Jika mendukung lebih dari satu protokol, masing-masing harus memiliki adaptor dan pengujian kontrak sendiri.

### Tahap lanjutan: ARM64

ARM64 dimulai setelah kontrak kernel dan antarmuka arsitektur cukup stabil. Uji QEMU ARM64 dan perangkat fisik harus dicatat terpisah. Dukungan ARM64 tidak boleh diklaim hanya berdasarkan file sumber atau workflow.

## Batas antar-komponen

- Kernel hanya menyediakan primitif inti dan ABI kernel yang terdokumentasi.
- Driver berjalan pada batas hak akses yang ditentukan oleh desain keamanan.
- Layanan sistem berada di luar kernel jika memungkinkan.
- Bahasa MSM harus dapat menghasilkan artefak yang dapat diuji dan dibangun ulang; format proyek editor visual bukan satu-satunya sumber.
- MSM Visual harus menghasilkan kode sumber yang dapat ditinjau, dikontrol versinya, dan dibangun melalui toolchain.
- Lapisan kompatibilitas tidak boleh menjadi dependensi kernel utama.

## Aturan integrasi kode warisan

Kode dari repositori sumber lama harus ditempatkan ke area target berdasarkan fungsi aktualnya, bukan berdasarkan nama direktori lama. Modul TypeScript yang mensimulasikan atau menguji subsistem kernel tidak boleh dipindahkan ke `kernel/` sebagai implementasi native. Kode aplikasi host harus tetap terpisah dari kode freestanding.

Setiap migrasi harus mencatat:
- repositori dan commit asal;
- path asal dan path tujuan;
- pemilik/kontributor yang tercatat;
- lisensi dan header SPDX;
- dependensi dan toolchain;
- perintah build dan test;
- hasil test yang dapat direproduksi;
- keterbatasan dan pekerjaan tersisa.

## Keputusan yang belum boleh diasumsikan

- Belum ada klaim dukungan semua PC atau semua perangkat ARM.
- Belum ada klaim aplikasi Windows/Linux/macOS/Android berjalan.
- Belum ada klaim installer universal untuk tablet dan ponsel.
- Belum ada klaim ISO siap dipasang sampai pipeline menghasilkan image dan boot test berhasil.
