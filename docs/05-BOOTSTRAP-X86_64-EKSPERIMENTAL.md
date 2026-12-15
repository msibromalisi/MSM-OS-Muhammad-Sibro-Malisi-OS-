# Bootstrap x86-64 Eksperimental MSM OS

## Tujuan

Kernel native minimal ELF64 yang dimuat GRUB Multiboot2, berpindah ke long mode 64-bit, memvalidasi informasi boot dan memory map, menulis sentinel ke UART COM1, lalu menghentikan QEMU melalui perangkat debug-exit. Ini smoke test jalur boot, bukan kernel harian, desktop OS, atau ISO siap instalasi.

## Rantai boot

1. GRUB memuat ELF64 melalui Multiboot2.
2. `entry.S` memeriksa magic Multiboot2 dan dukungan long mode.
3. Bootstrap membuat page table 4-level identity map untuk 1 GiB pertama memakai halaman 2 MiB.
4. Bootstrap mengaktifkan PAE, EFER.LME, paging, dan berpindah ke kode 64-bit.
5. Entry menyiapkan stack dan meneruskan pointer informasi boot ke `kernel_main`.
6. Kernel memvalidasi blok informasi Multiboot2, tag akhir, tag memory map, ukuran entry, dan setidaknya satu rentang memori tersedia.
7. Kernel menginisialisasi UART COM1 dan menulis sentinel.
8. Kernel melakukan akses I/O 32-bit (`outl`) ke port `0xF4`; QEMU dikonfigurasi `isa-debug-exit,iobase=0xf4,iosize=0x04`. Nilai `0x10` menghasilkan exit code 33.

## Bukti CI

- Run `49675628249` berhasil pada seluruh langkah: build kernel, validasi ELF/Multiboot2, pembuatan ISO, boot QEMU, pemeriksaan sentinel, dan unggah artefak.
- Log QEMU memuat `MSM_OS_X86_64_BOOT_OK` dan `[LULUS] Kernel MSM OS x86-64 mencapai sentinel dan debug-exit QEMU.`
- Artefak `msm-os-x86_64-boot-evidence` memuat `qemu-serial.log` dan `qemu-debug.log`.
- Perbaikan yang menghapus `-no-shutdown` terbukti menyelesaikan timeout sebelumnya; QEMU kini keluar melalui debug-exit.
- Run ini membuktikan jalur bootstrap sebelumnya. Perubahan validasi memory map pada PR terpisah tetap menunggu CI sendiri.

## Perintah

- `make clean all` — membangun ELF64.
- `make validate` — memvalidasi ELF dan Multiboot2.
- `make iso` — membuat ISO.
- `make qemu` — memeriksa sentinel serial dan exit code debug-exit.

## Batasan

- Identity map awal hanya 0–1 GiB.
- Belum ada allocator fisik/virtual, IDT/exception handler, scheduler, proses, syscall, driver penyimpanan/jaringan, GUI, atau VFS.
- Interrupt dinonaktifkan.
- Belum ada UEFI native, secure boot, installer, atau pengujian perangkat fisik.

## Status

**Eksperimental — bootstrap x86-64 berhasil diuji di QEMU dan ISO berhasil dibuat pada CI.** Jangan digunakan sebagai sistem utama atau dianggap siap instalasi perangkat fisik.
