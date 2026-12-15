# Bootstrap x86-64 Eksperimental MSM OS

## Tujuan
Kernel native minimal ELF64 yang dimuat GRUB Multiboot2, berpindah ke long mode 64-bit, menulis sentinel ke UART COM1, lalu menghentikan QEMU melalui perangkat debug-exit. Ini smoke test jalur boot, bukan kernel harian, desktop OS, atau ISO siap instalasi.

## Rantai boot
1. GRUB memuat ELF64 melalui Multiboot2.
2. `entry.S` memeriksa magic Multiboot2 dan dukungan long mode.
3. Bootstrap membuat page table 4-level identity map untuk 1 GiB pertama memakai halaman 2 MiB.
4. Bootstrap mengaktifkan PAE, EFER.LME, paging, dan berpindah ke kode 64-bit.
5. Entry menyiapkan stack dan meneruskan pointer informasi boot ke `kernel_main`.
6. Kernel menginisialisasi UART COM1 dan menulis `MSM_OS_X86_64_BOOT_OK`.
7. Kernel melakukan akses I/O 32-bit (`outl`) ke port `0xF4`; QEMU dikonfigurasi `isa-debug-exit,iobase=0xf4,iosize=0x04`. Nilai `0x10` semestinya menghasilkan exit code 33.

## Bukti CI terdahulu
- Run `49674049009` dan `49674529545`: kompilasi ELF64, validasi ELF/Multiboot2, dan pembuatan ISO berhasil.
- Run `49674529545` juga membuktikan kernel mencapai `kernel_main` melalui sentinel serial `MSM_OS_X86_64_BOOT_OK`.
- Run tersebut tetap gagal pada tahap debug-exit: QEMU timeout dengan kode 124, bukan kode 33.
- Perbaikan terbaru mencoba menyelaraskan operasi kernel dengan pola akses 32-bit yang lazim pada perangkat `isa-debug-exit`. Perubahan ini belum tervalidasi CI.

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
**Eksperimental — kernel mencapai fungsi utama dan ISO berhasil dibuat di CI; debug-exit belum lulus.** Jangan digunakan sebagai sistem utama.
