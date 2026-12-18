# Muhammad Sibro Malisi OS (MSM OS)

Sistem operasi independen dengan Bahasa MSM dan antarmuka berbahasa Indonesia.

## Arah pengembangan

- Target awal: PC dan laptop x86-64.
- Target lanjutan: ARM64, tablet, dan perangkat bergerak.
- Kernel dan toolchain native dikembangkan sebagai komponen independen.
- Kompatibilitas dengan sistem lain dibangun bertahap melalui lapisan kompatibilitas.
- Setiap klaim status implementasi harus didukung bukti build dan pengujian.

## Status proyek

**Status: kernel x86-64 eksperimental telah lulus smoke test boot QEMU, validasi Multiboot2, dan pengujian awal physical page allocator pada CI.**

Kernel juga memasang IDT dasar untuk exception invalid-opcode, double-fault, general-protection, dan page-fault. Fondasi VMM memvalidasi alamat virtual canonical 48-bit, membangun entry leaf 4 KiB, dan melakukan page-table walk read-only terhadap identity map bootstrap (termasuk leaf 2 MiB). Mapping aktif, alokasi tabel, dan perubahan CR3/TLB belum diimplementasikan.

Physical page allocator eksperimental menggunakan bitmap statis untuk rentang fisik 0–1 GiB yang dipetakan saat bootstrap. Halaman hanya dibuka dari entri RAM tersedia, kemudian wilayah rendah, image kernel/BSS, blok informasi Multiboot2, dan modul bootloader dicadangkan. Tiga alokasi halaman, pelepasan terkontrol, penolakan double-free, dan penolakan pelepasan halaman reserved diuji saat boot. Bitmap kepemilikan terpisah menjaga agar halaman kernel/boot tidak dapat dilepas melalui API allocator.

Bukti ini bukan kesiapan penggunaan harian atau instalasi pada perangkat fisik. Belum tersedia virtual memory manager lengkap (page-table create/map/unmap dan address-space management), heap, scheduler, driver perangkat, GUI, installer, atau dukungan ARM64/mobile yang siap digunakan.

## Dokumentasi utama

- [Audit awal repositori sumber](docs/01-AUDIT-REPOSITORI-SUMBER.md)
- [Arsitektur target repositori](docs/02-ARSITEKTUR-REPOSITORI-MSM-OS.md)
- [Gerbang validasi kernel dan rilis](docs/03-GERBANG-VALIDASI-DAN-RILIS.md)
- [Bootstrap x86-64 eksperimental](docs/05-BOOTSTRAP-X86_64-EKSPERIMENTAL.md)
- [Validasi memory map Multiboot2](docs/06-VALIDASI-MEMORY-MAP-MULTIBOOT2.md)
- [Physical page allocator eksperimental](docs/07-PHYSICAL-PAGE-ALLOCATOR.md)
- [Validasi alamat virtual x86-64](docs/08-VIRTUAL-MEMORY-ADDRESS-VALIDATION.md)
- [Validasi entry page table x86-64](docs/09-PAGE-TABLE-ENTRY-VALIDATION.md)
- [Kontrak hierarki page table detached x86-64](docs/12-KONTRAK-HIERARKI-PAGE-TABLE-DETACHED.md)
- [Kontrak transaksi pemetaan virtual x86-64](docs/13-KONTRAK-TRANSAKSI-PEMETAAN-VIRTUAL-X86_64.md)
- [Rancangan lifecycle address space x86-64](docs/14-RANCANGAN-LIFECYCLE-ADDRESS-SPACE-X86_64.md)

## Prinsip kontribusi

Periksa issue, pull request, dan perubahan yang sedang berjalan sebelum mengubah komponen. Pertahankan atribusi, lisensi, dan riwayat kontribusi yang sudah ada. Jangan memindahkan modul aplikasi atau simulasi ke direktori kernel native hanya karena namanya berkaitan dengan OS.

## Sasaran rilis

ISO x86-64 baru dapat disebut siap instalasi setelah build bersih, validasi ELF, pembuatan ISO, boot QEMU dengan bukti serial/sentinel, checksum, dan pengujian instalasi terverifikasi. Dukungan ARM64 dan perangkat bergerak dinilai melalui gerbang terpisah.


Tahap VMM berikutnya: allocator halaman khusus untuk struktur page table telah ditambahkan sebagai fondasi; halaman dialokasikan dari PMM, dibersihkan menjadi 512 entri nol, dan dapat dilepas kembali. API ini belum memasang struktur baru ke CR3 atau mengubah mapping aktif.
