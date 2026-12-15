# Audit Awal Repositori Sumber MSM OS

Tanggal pemeriksaan: 16 Desember 2026

## Ringkasan sumber

- Repositori sumber yang diperiksa: https://github.com/sarjanabahasaarab/Bahasa-Nusantara
- Cabang yang diperiksa: `main`
- Commit sumber yang dipatok untuk audit ini: `190ac78931a9af81c0cf14fa693e76aff53ef885`
- Jumlah entri pohon Git pada commit tersebut: 3.726.
- Ukuran repositori yang dilaporkan API GitHub: 12.659 KB.
- Lisensi utama yang ditemukan di akar repositori: Apache License 2.0. Ini bukan pengganti audit lisensi per berkas, aset, dependensi, dan kontribusi.
- Pull request terbuka pada saat pemeriksaan: 18, termasuk pekerjaan kernel ARM64, pengujian, perbaikan keamanan, dan dokumentasi.

Commit tersebut adalah titik pemeriksaan yang dapat direproduksi, bukan persetujuan untuk menyalin seluruh repositori.

## Komposisi yang terlihat

| Area | Jumlah entri |
|---|---:|
| `.github` | 297 |
| `artifacts` | 91 |
| `contoh` | 83 |
| `docs` | 855 |
| `dokumentasi` | 32 |
| `native` | 116 |
| `os-mandiri` | 234 |
| `pengujian` | 538 |
| `src` | 1.303 |
| `stdlib` | 16 |
| Lainnya dan akar repositori | Sisanya |

Jumlah adalah entri Git, bukan jumlah modul yang sudah terbukti berfungsi.

## Temuan teknis awal

1. Repositori bukan hanya kernel. Isinya juga mencakup aplikasi web/desktop, compiler dan interpreter, paket, layanan, dokumentasi, kode Android/iOS, serta banyak pengujian.
2. `package.json` mengidentifikasi proyek sebagai paket Node.js `nusantara`, versi `0.50.0`, dengan runtime Node.js minimal 22.13.0. Karena itu, keberadaan banyak pengujian TypeScript/JavaScript tidak boleh disamakan dengan bukti bahwa kernel native sudah lengkap.
3. Terdapat sumber C dan assembly ARM64 di `src/runtime/os/arch/arm64/`, termasuk `boot-main.c`, file entry assembly, dan linker script.
4. Workflow `.github/workflows/kernel-boot-qemu.yml` mendeskripsikan pipeline boot bare-metal x86_64, pembuatan ELF/ISO, validasi GRUB Multiboot2, dan boot QEMU dengan sentinel. Keberadaan workflow tersebut adalah spesifikasi proses CI; hasil aktual tetap harus diperiksa per run dan commit.
5. Pohon sumber yang diperiksa menampilkan implementasi native ARM64 yang eksplisit. Audit lanjutan wajib mengidentifikasi seluruh sumber x86-64, jalur build, linker, entry point, dan artefak yang saling terhubung sebelum arsitektur x86-64 dinyatakan siap.
6. README sumber memuat banyak klaim fitur dan fase. Nomor fase, dokumentasi, file artefak, dan workflow tidak otomatis membuktikan fitur berjalan pada perangkat nyata.

## Kondisi CI yang diamati

Pada pemeriksaan 16 Desember 2026, beberapa workflow terbaru pada repositori sumber menunjukkan status gagal, termasuk workflow integrasi berkelanjutan dan workflow boot/QEMU pada branch dokumentasi. Hasil ini tidak boleh disembunyikan atau dianggap lulus. Setiap run harus ditelusuri ke job dan log penyebabnya sebelum menyatakan baseline sehat.

## Keputusan migrasi

- Jangan menyalin seluruh repositori ke `main` secara langsung.
- Jangan menghapus, menulis ulang, atau mengubah repositori sumber.
- Pertahankan commit sumber, riwayat, atribusi, lisensi, dan identitas kontributor.
- Jangan menggabungkan branch atau pull request kontributor tanpa meninjau pemilik, perubahan, dan statusnya.
- Migrasi dilakukan bertahap melalui branch dan pull request pada repositori MSM OS.
- Setiap komponen yang dipindahkan harus memiliki catatan asal, lisensi, dependensi, status build, pengujian, dan alasan diterima/ditunda.

## Klasifikasi status

Gunakan status berikut secara konsisten:

- **TERINVENTARISASI** — berkas dan asalnya sudah dicatat.
- **DITINJAU** — kode, lisensi, dependensi, dan desain sudah diperiksa.
- **DIMIGRASIKAN** — perubahan sudah masuk ke repositori MSM OS.
- **LULUS UJI OTOMATIS** — pengujian yang disebutkan berhasil pada commit yang disebutkan.
- **TERUJI QEMU/EMULATOR** — bukti boot/runtime emulator tersedia.
- **TERUJI PERANGKAT FISIK** — bukti perangkat dan konfigurasi uji tersedia.
- **SIAP RILIS** — seluruh gerbang rilis yang disyaratkan telah lulus.

## Pekerjaan audit berikutnya

1. Inventaris sumber boot dan kernel x86-64, ARM64, linker, build scripts, dan artefak.
2. Cocokkan workflow CI dengan file sumber dan periksa kegagalan job terbaru.
3. Audit grammar, lexer, parser, type checker, compiler backend, runtime, dan toolchain Bahasa MSM.
4. Audit dependensi pihak ketiga dan lisensi seluruh file yang akan dipindahkan.
5. Buat manifest migrasi dengan checksum dan commit asal.
6. Pindahkan hanya komponen yang telah ditinjau melalui pull request terpisah.

Dokumen ini adalah audit awal berbasis metadata dan struktur Git. Dokumen ini tidak menyatakan bahwa seluruh 3.726 entri telah ditinjau baris demi baris.


## Diagnostik CI terperinci

Log job dari workflow sumber `kernel-boot-qemu.yml` pada run `49670801043` menunjukkan kedua job (AArch64 dan x86_64) berhenti pada langkah `npm ci`, sebelum typecheck, perakitan objek kernel, validasi QEMU, pembuatan ELF/ISO, atau boot test dijalankan. Pesan yang dilaporkan adalah:

- Kode: `EJSONPARSE`.
- Berkas: `package.json`.
- Lokasi: baris 226, kolom 3.
- Penyebab yang ditunjukkan parser: koma setelah entri terakhir pada objek `scripts` sebelum kurung tutup, sehingga berkas JSON tidak valid.

Cuplikan pada commit sumber memperlihatkan entri terakhir `test:realtime-device-sessions-v449` diikuti koma kosong sebelum `},`. Akibatnya, workflow tidak mencapai tahap pengujian kernel. Kegagalan ini bukan bukti bahwa kernel gagal boot; juga bukan bukti bahwa kernel berhasil boot. Hasil boot pada run tersebut **belum diuji**.

Run CI lain pada branch dokumentasi juga berhenti saat pemeriksaan dependensi karena masalah parsing yang sama. Perbaikan harus dilakukan pada repositori sumber oleh pemilik/maintainer yang berwenang atau setelah kode tersebut dimigrasikan secara sah ke repositori MSM OS. Audit ini tidak mengubah repositori sumber.

## Risiko arsitektur x86-64 yang perlu ditutup

Workflow x86_64 menyatakan akan membangun kernel ELF dan ISO lalu menjalankan QEMU, tetapi inventaris pohon sumber perlu ditelusuri sampai ke input native, entry point, linker script, dan tool pembentuk image. Modul TypeScript seperti validator ELF/Multiboot2 atau pembangun ELF bukan pengganti implementasi kernel freestanding. Migrasi x86-64 hanya boleh disetujui setelah rantai build dapat ditelusuri dari sumber native sampai log boot.


## Koreksi dan pendalaman audit x86-64

Pemeriksaan lanjutan terhadap commit sumber yang sama menemukan bahwa pernyataan "belum ada implementasi x86-64" terlalu luas. Ada jalur pembentukan kode mesin x86-64 melalui compiler/tooling TypeScript, meskipun tidak ditemukan direktori sumber native x86-64 sebanding dengan `src/runtime/os/arch/arm64/`.

Komponen yang teridentifikasi:

- `src/compiler/targets/kernel/x86-bootstrap-encoder.ts`: encoder TypeScript yang menghasilkan byte instruksi bootstrap x86-64. Komentar/kontraknya mencakup pemeriksaan Multiboot2, inisialisasi UART, CPUID, transisi long mode, paging, GDT/IDT, syscall, dan pengujian user mode.
- `src/compiler/targets/kernel/kernel-elf-builder.ts`: membangun ELF64 x86-64 dan menyisipkan payload dari encoder tersebut secara default.
- `src/compiler/targets/kernel/boot-headers.ts`: membentuk header Multiboot2.
- `src/compiler/targets/kernel/multiboot2-validator.ts` dan `elf64-validator.ts`: validator struktur biner.
- `scripts/generate-phase50-artifacts.ts`: membangun artefak kernel, user ELF, dan ISO.
- `scripts/run-phase50-qemu.sh`: menjalankan QEMU dan memeriksa sentinel serial.
- `src/runtime/os/hal/x86_64-hal.ts`: HAL berbasis TypeScript yang memakai Map/in-memory state untuk port, memori, timer, dan konsol; ini bukan driver native yang mengeksekusi instruksi I/O pada perangkat keras.

Dengan demikian, status x86-64 yang akurat adalah: **ada pipeline generator kode mesin dan pembentuk ELF64 yang diklaim menghasilkan bootstrap native; belum ada bukti boot aktual yang lulus pada run CI yang diperiksa; belum ditemukan pohon sumber C/assembly x86-64 yang terpisah; HAL TypeScript tidak boleh disamakan dengan HAL native.**

Dokumen arsitektur sumber `docs/arsitektur/TAHAP-04-FONDASI-IMPLEMENTASI-KERNEL-X86-64.md` sendiri membedakan pemeriksaan struktural dari boot QEMU dan mencatat kriteria boot yang belum dicentang pada commit dokumen tersebut. Klaim fase tersebut tetap perlu dibuktikan ulang terhadap commit sumber yang dipatok.

### Kegagalan CI dikonfirmasi

Isi `package.json` pada commit sumber yang dipatok memperlihatkan koma setelah entri terakhir `test:realtime-device-sessions-v449` sebelum penutup objek `scripts`. Ini JSON tidak valid dan konsisten dengan error `EJSONPARSE` pada `npm ci` yang tercatat di run `49670801043`. Karena kegagalan terjadi sebelum langkah build dan QEMU, run tersebut tidak memberi hasil uji boot.

### Kesimpulan migrasi yang diperbarui

1. Jangan membuat ulang x86-64 dari nol sebelum mengaudit encoder, ELF builder, validator, dan skrip QEMU yang sudah ada.
2. Migrasi kandidat x86-64 sebagai satu rantai yang dapat dilacak, bukan file terpisah tanpa dependensi.
3. Pisahkan generator host TypeScript, byte kode mesin yang dihasilkan, HAL model, dan kernel yang benar-benar berjalan di QEMU/perangkat.
4. Validasi bahwa byte yang dihasilkan encoder benar-benar instruksi yang benar, entry point konsisten, Multiboot2 header dapat ditemukan GRUB, dan seluruh sentinel datang dari serial log QEMU aktual.
5. Setelah jalur x86-64 teruji, barulah rancang migrasi ARM64 native secara terpisah.


### Catatan tambahan pada skrip QEMU

`scripts/run-phase50-qemu.sh` pada sumber lama memiliki cabang yang mengembalikan exit code 0 bila `qemu-system-x86_64` tidak tersedia, dengan status teks `NOT EXECUTED / SIMULATION_ONLY`. Ini berguna untuk membedakan host tanpa QEMU, tetapi berbahaya bila pemanggil CI hanya menilai exit code. Pipeline sertifikasi wajib memastikan QEMU terpasang dan harus gagal jika pengujian yang diwajibkan tidak dieksekusi. Status `CI_READY` bukan status `QEMU_PASS`.
