# Muhammad Sibro Malisi OS (MSM OS)

Sistem operasi independen dengan Bahasa MSM dan antarmuka berbahasa Indonesia.

## Arah pengembangan

- Target awal: PC dan laptop x86-64.
- Target lanjutan: ARM64, tablet, dan perangkat bergerak.
- Kernel dan toolchain native dikembangkan sebagai komponen independen.
- Kompatibilitas dengan sistem lain dibangun bertahap melalui lapisan kompatibilitas.
- Setiap klaim status implementasi harus didukung bukti build dan pengujian.

## Status proyek

**Status: kernel x86-64 eksperimental telah lulus smoke test boot QEMU dan pembuatan ISO pada CI.**

Bukti ini berlaku untuk bootstrap eksperimental, bukan kesiapan penggunaan harian atau instalasi pada perangkat fisik. Validasi memory map Multiboot2 sedang dikembangkan. Belum tersedia allocator, driver perangkat, GUI, installer, atau dukungan perangkat ARM64/mobile yang siap digunakan.

## Dokumentasi utama

- [Audit awal repositori sumber](docs/01-AUDIT-REPOSITORI-SUMBER.md)
- [Arsitektur target repositori](docs/02-ARSITEKTUR-REPOSITORI-MSM-OS.md)
- [Gerbang validasi kernel dan rilis](docs/03-GERBANG-VALIDASI-DAN-RILIS.md)
- [Bootstrap x86-64 eksperimental](docs/05-BOOTSTRAP-X86_64-EKSPERIMENTAL.md)
- [Validasi memory map Multiboot2](docs/06-VALIDASI-MEMORY-MAP-MULTIBOOT2.md)

## Prinsip kontribusi

Periksa issue, pull request, dan perubahan yang sedang berjalan sebelum mengubah komponen. Pertahankan atribusi, lisensi, dan riwayat kontribusi yang sudah ada. Jangan memindahkan modul aplikasi atau simulasi ke direktori kernel native hanya karena namanya berkaitan dengan OS.

## Sasaran rilis

ISO x86-64 baru dapat disebut siap instalasi setelah build bersih, validasi ELF, pembuatan ISO, boot QEMU dengan bukti serial/sentinel, checksum, dan pengujian instalasi terverifikasi. Dukungan ARM64 dan perangkat bergerak dinilai melalui gerbang terpisah.
