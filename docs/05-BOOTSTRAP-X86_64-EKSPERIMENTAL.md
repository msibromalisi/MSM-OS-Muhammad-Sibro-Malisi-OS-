# Bootstrap x86-64 Eksperimental MSM OS

## Tujuan

Menyediakan kernel native minimal yang dapat dibangun sebagai ELF64, dimuat melalui GRUB Multiboot2, berpindah dari protected mode 32-bit ke long mode 64-bit, menulis sentinel ke UART COM1, dan meminta QEMU berhenti melalui perangkat debug-exit.

Ini adalah smoke test awal jalur boot, bukan kernel harian, bukan desktop OS, dan bukan ISO siap instalasi untuk pengguna.

## Rantai boot

1. GRUB memuat ELF64 dan menyerahkan kontrol sesuai kontrak Multiboot2.
2. `kernel/x86_64/entry.S` memeriksa magic Multiboot2 dan dukungan long mode CPU.
3. Bootstrap membangun page table 4-level identity map untuk 1 GiB pertama menggunakan halaman 2 MiB.
4. Bootstrap mengaktifkan PAE, EFER.LME, dan paging, lalu melompat ke segmen kode 64-bit.
5. Entry 64-bit menyiapkan stack dan meneruskan pointer informasi boot ke `kernel_main`.
6. Kernel menginisialisasi UART COM1 dan menulis sentinel `MSM_OS_X86_64_BOOT_OK`.
7. Kernel mengirim nilai sukses ke port I/O QEMU debug-exit. Pengujian memeriksa exit code dan sentinel serial.

## Validasi CI terakhir

Pada workflow run `49673489701`:
- Kompilasi kernel ELF64: lulus.
- Validasi ELF dan Multiboot2: lulus.
- Pembuatan ISO: lulus.
- Log serial QEMU memuat `MSM OS x86-64: kernel native aktif.` dan `MSM_OS_X86_64_BOOT_OK`.
- Langkah QEMU tetap berstatus gagal karena proses QEMU tidak keluar dengan kode 33 yang diharapkan; proses dihentikan oleh timeout (kode 124).

Kesimpulan yang dibenarkan: CPU telah melewati bootstrap dan mengeksekusi `kernel_main` hingga menulis sentinel serial. Mekanisme debug-exit belum tervalidasi. Perubahan terbaru membuat instruksi debug-exit memakai immediate port eksplisit; hasilnya menunggu CI berikutnya. Jangan menyebut status ini sebagai pengujian QEMU penuh yang lulus sebelum workflow baru berhasil.

## Perintah

Memerlukan GCC/binutils, Make, GRUB utilities, xorriso, dan QEMU x86-64.

- `make clean all` — membangun ELF64.
- `make validate` — memvalidasi tipe ELF dan header Multiboot2.
- `make iso` — membuat ISO.
- `make qemu` — menjalankan QEMU dan memeriksa serial sentinel serta exit code debug-exit.

## Batasan yang diketahui

- Pemetaan awal hanya identity map 0–1 GiB dengan halaman 2 MiB.
- Belum ada allocator memori fisik/virtual, IDT/handler exception, scheduler, proses, syscall, driver penyimpanan, jaringan, GUI, atau VFS.
- Interrupt tetap dinonaktifkan.
- Belum ada dukungan UEFI native/secure boot atau installer.
- Belum diuji pada perangkat fisik.

## Status

**Eksperimental — sentinel serial sudah teramati di QEMU, tetapi debug-exit dan kelulusan workflow masih menunggu verifikasi.** Tidak boleh dipasarkan atau dipakai sebagai sistem utama.
