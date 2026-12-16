# Bootstrap x86-64 Eksperimental MSM OS

## Tujuan

Kernel native minimal ELF64 yang dimuat GRUB Multiboot2, berpindah ke long mode 64-bit, memvalidasi informasi boot dan memory map, menginisialisasi allocator halaman fisik berbasis bitmap, lalu menghentikan QEMU melalui perangkat debug-exit. Ini masih smoke test kernel, bukan desktop OS atau ISO siap instalasi.

## Rantai boot

1. GRUB memuat ELF64 melalui Multiboot2.
2. `entry.S` memeriksa magic Multiboot2 dan dukungan long mode.
3. Bootstrap membuat page table 4-level identity map untuk 1 GiB pertama memakai halaman 2 MiB.
4. Bootstrap mengaktifkan PAE, EFER.LME, paging, dan berpindah ke kode 64-bit.
5. Entry menyiapkan stack dan meneruskan pointer informasi boot ke `kernel_main`.
6. Kernel memvalidasi blok informasi Multiboot2, tag akhir, tag memory map, ukuran entry, dan rentang memori tersedia.
7. Kernel menginisialisasi UART COM1 dan exception IDT awal untuk #UD, #DF, #GP, dan #PF.
8. PMM menggunakan bitmap untuk mengelola frame 4 KiB pada rentang fisik 0–1 GiB. Semua frame awalnya reserved; hanya halaman lengkap dalam rentang RAM tersedia yang dibebaskan. Low memory, kernel/BSS, blok Multiboot2, dan modul GRUB tetap reserved.
9. Smoke test meminta tiga halaman, lalu memeriksa batas rentang, alignment, keunikan, penghitung alokasi, dan ketersediaan halaman tersisa.
10. Kernel menulis sentinel UART dan melakukan `outl` ke port `0xF4`. QEMU dikonfigurasi dengan `isa-debug-exit`; nilai `0x10` menghasilkan exit code 33.

## Bukti CI terbaru

- PR #21 menetapkan target compiler baseline `-march=x86-64 -mno-bmi -mno-bmi2` dan menambahkan pemeriksaan disassembly agar instruksi BMI2 tidak masuk ke kernel.
- Run CI #42: build ELF64, validasi ELF/Multiboot2, pembuatan ISO, pemeriksaan instruksi baseline, dan boot QEMU seluruhnya lulus.
- Log QEMU mencapai `MSM_OS_X86_64_MEMORY_MAP_OK`, `MSM_OS_X86_64_PMM_OK`, dan `MSM_OS_X86_64_BOOT_OK`; debug-exit menghasilkan kode yang diharapkan.
- Bukti tersebut hanya berlaku untuk konfigurasi QEMU/TCG yang digunakan CI, bukan sertifikasi perangkat fisik.

## Perintah

- `make clean all` — membangun ELF64.
- `make validate` — memvalidasi ELF dan Multiboot2.
- `make iso` — membuat ISO.
- `make qemu` — memeriksa sentinel serial dan exit code debug-exit.

## Batasan teknis

- Identity map awal hanya 0–1 GiB; belum ada higher-half mapping atau pengelolaan address space per proses.
- PMM masih terbatas pada 1 GiB pertama, menggunakan bitmap statis, pencarian linear, dan belum memiliki API pembebasan halaman maupun pengujian fragmentasi.
- Belum ada virtual memory manager, heap allocator, scheduler, proses, syscall, VFS, driver penyimpanan/jaringan, GUI, atau installer.
- Exception IDT hanya menangani empat exception awal; belum ada IRQ/PIC/APIC dan interrupt tetap dinonaktifkan.
- Belum ada UEFI native, secure boot, dukungan ARM64, atau pengujian perangkat fisik.

## Status

**Eksperimental — bootstrap x86-64, validasi memory map, dan smoke test PMM telah lulus di QEMU CI. Belum siap menjadi sistem utama atau dipasang pada perangkat fisik.**
