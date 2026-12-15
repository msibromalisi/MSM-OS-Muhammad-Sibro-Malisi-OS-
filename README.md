# Muhammad Sibro Malisi OS (MSM OS)

Sistem operasi independen dengan Bahasa MSM dan antarmuka berbahasa Indonesia.

## Arah pengembangan

- Target awal: PC dan laptop x86-64.
- Target lanjutan: ARM64, tablet, dan perangkat bergerak.
- Kernel dan toolchain native dikembangkan sebagai komponen independen.
- Kompatibilitas dengan sistem lain dibangun bertahap melalui lapisan kompatibilitas.
- Setiap klaim status implementasi harus didukung bukti build dan pengujian.

## Status proyek

<badge>Fondasi dan audit awal</badge>

Repositori sedang dalam tahap penataan fondasi dan audit terkontrol terhadap repositori sumber terdahulu. Kode belum dimigrasikan secara massal. Build kernel, boot QEMU, dan kesiapan ISO belum dinyatakan lulus pada repositori MSM OS ini.

## Dokumentasi utama

- [Audit awal repositori sumber](docs/01-AUDIT-REPOSITORI-SUMBER.md)
- [Arsitektur target repositori](docs/02-ARSITEKTUR-REPOSITORI-MSM-OS.md)
- [Gerbang validasi kernel dan rilis](docs/03-GERBANG-VALIDASI-DAN-RILIS.md)

## Prinsip kontribusi

Periksa issue, pull request, dan perubahan yang sedang berjalan sebelum mengubah komponen. Pertahankan atribusi, lisensi, dan riwayat kontribusi yang sudah ada. Jangan memindahkan modul aplikasi atau simulasi ke direktori kernel native hanya karena namanya berkaitan dengan OS.

## Sasaran rilis

ISO x86-64 baru dapat disebut siap instalasi setelah build bersih, validasi ELF, pembuatan ISO, boot QEMU dengan bukti serial/sentinel, checksum, dan pengujian instalasi terverifikasi. Dukungan ARM64 dan perangkat bergerak dinilai melalui gerbang terpisah.
