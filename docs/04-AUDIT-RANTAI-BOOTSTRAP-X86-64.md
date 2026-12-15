# Audit Rantai Bootstrap x86-64

Tanggal pemeriksaan: 16 Desember 2026

Repositori sumber yang diperiksa: `sarjanabahasaarab/Bahasa-Nusantara`
Commit sumber: `190ac78931a9af81c0cf14fa693e76aff53ef885`

## 1. Peta rantai yang ditemukan

```text
Multiboot2 header builder
        |
        v
x86 bootstrap encoder (TypeScript -> byte instruksi mesin)
        |
        v
kernel ELF64 builder
        |
        +--> ELF64 validator
        +--> Multiboot2 validator
        |
        v
Phase 50 artifact generator
        |
        v
GRUB2 / ISO (grub-mkrescue + xorriso)
        |
        v
QEMU x86_64
        |
        v
serial log + exit code + sentinel validator
```

Peta ini menggambarkan relasi yang ditunjukkan oleh import dan skrip pada sumber, bukan bukti bahwa seluruh rantai berhasil dieksekusi.

## 2. Komponen yang perlu dipindahkan sebagai satu kesatuan

| Komponen sumber | Fungsi | Risiko migrasi |
|---|---|---|
| `src/compiler/targets/kernel/x86-bootstrap-encoder.ts` | Menghasilkan byte instruksi bootstrap | Harus divalidasi dengan disassembler dan perilaku CPU, bukan hanya snapshot byte |
| `src/compiler/targets/kernel/kernel-elf-builder.ts` | Membentuk ELF64 | Perlu audit ELF program header, alamat fisik/virtual, entry point, ukuran segmen, dan alignment |
| `src/compiler/targets/kernel/boot-headers.ts` | Membentuk Multiboot2 header | Perlu verifikasi aturan alignment, checksum, posisi header, dan tag |
| `src/compiler/targets/kernel/elf64-validator.ts` | Memvalidasi struktur ELF | Validator tidak membuktikan kode bisa dijalankan |
| `src/compiler/targets/kernel/multiboot2-validator.ts` | Memvalidasi header boot | Validator tidak membuktikan GRUB benar-benar menerima dan mem-boot image |
| `scripts/generate-phase50-artifacts.ts` | Menghasilkan ELF dan ISO | Perlu audit semua input, dependensi, dan artefak yang ditulis |
| `scripts/run-phase50-qemu.sh` | Menjalankan QEMU dan validasi sentinel | Perlu memastikan tidak ada fallback yang menganggap tidak ada QEMU sebagai sukses |

## 3. Batas arsitektur yang wajib dipertahankan

- TypeScript adalah alat pembangun yang berjalan di host, bukan kernel yang berjalan langsung pada CPU.
- Byte instruksi yang dihasilkan encoder dapat menjadi kode native jika benar-benar dimuat dan dieksekusi oleh CPU.
- `X86_64HAL` TypeScript yang menyimpan register, port, dan memori dalam `Map` adalah model perangkat lunak; ia bukan implementasi hardware I/O.
- Validator ELF/Multiboot2 membuktikan sifat struktural yang diperiksa, bukan kebenaran seluruh instruksi.
- Hanya serial log dari proses QEMU yang benar-benar berjalan, beserta konfigurasi dan exit code, yang dapat menjadi bukti boot emulator.

## 4. Kegagalan yang memblokir verifikasi sumber

Pada commit yang diperiksa, `package.json` memiliki trailing comma setelah entri terakhir objek `scripts`. Log workflow run `49670801043` menunjukkan `npm ci` gagal dengan `EJSONPARSE` pada baris 226. Oleh sebab itu, job tidak mencapai build ELF, ISO, maupun QEMU.

Perbaikan terhadap sumber lama tidak dilakukan oleh audit ini. Perubahan hanya boleh dilakukan pada repositori sumber oleh maintainer yang berwenang atau setelah komponen dimigrasikan secara sah.

## 5. Rencana validasi sebelum migrasi

- [ ] Simpan hash setiap file sumber dan commit induknya.
- [ ] Baca keseluruhan encoder dan seluruh helper yang dipanggil.
- [ ] Buat pengujian deterministik: input sama menghasilkan byte sama.
- [ ] Disassemble byte bootstrap dan cocokkan instruksi/offset terhadap kontrak.
- [ ] Audit transisi mode, GDT, paging, stack, register ABI, dan pemetaan alamat.
- [ ] Audit ELF64 program headers, PT_LOAD, entry point, alignment, dan rentang Multiboot2.
- [ ] Validasi header dengan `grub-file --is-x86-multiboot2`.
- [ ] Bangun ISO dengan GRUB dan xorriso pada lingkungan bersih.
- [ ] Jalankan QEMU tanpa display dengan serial log baru, timeout, debug log, dan exit code.
- [ ] Validasi semua sentinel berurutan dan anti-duplikasi.
- [ ] Ulangi build dari checkout bersih dan bandingkan checksum.
- [ ] Migrasikan rantai yang telah lulus ke MSM OS dengan atribusi dan lisensi.

## 6. Keputusan

Tidak membuat kernel x86-64 kedua atau menyalin hanya file encoder. Langkah berikut adalah audit mendalam atas rantai generator yang telah ada dan perbaikan fondasi build pada repositori MSM OS. Kesiapan boot/ISO tetap **BELUM TERBUKTI** sampai semua checklist validasi lulus.
