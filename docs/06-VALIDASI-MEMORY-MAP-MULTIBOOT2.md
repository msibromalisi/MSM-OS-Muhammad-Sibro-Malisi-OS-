# Validasi Memory Map Multiboot2

## Tujuan

Memastikan kernel memeriksa struktur informasi boot dan memory map sebelum komponen pengelola memori fisik dikembangkan. Tahap ini belum mengalokasikan atau mengubah memori.

## Pemeriksaan

- Pointer informasi boot harus berada di wilayah identity map awal (di bawah 1 GiB).
- Ukuran total blok informasi harus minimal 16 byte dan seluruh blok harus berada dalam wilayah yang dipetakan.
- Setiap tag harus memiliki ukuran minimal 8 byte dan tidak boleh melewati batas blok.
- Tag akhir harus bertipe 0 dengan ukuran tepat 8 byte.
- Tag memory map bertipe 6 harus tersedia tepat satu kali.
- Ukuran entry memory map minimal 24 byte dan payload harus habis dibagi ukuran entry.
- Penjumlahan alamat dasar dan panjang setiap rentang tidak boleh overflow.
- Harus ada setidaknya satu rentang bertipe tersedia (type 1) dengan panjang bukan nol.

## Sentinel

Jika seluruh pemeriksaan lulus, kernel menulis:

- `MSM_OS_X86_64_MEMORY_MAP_OK`
- `MSM_OS_X86_64_BOOT_OK`

Jika pemeriksaan gagal, kernel menulis `MSM_OS_X86_64_MEMORY_MAP_FAIL` dan mengirim kode debug-exit kegagalan.

## Batasan

- Kernel belum menggunakan memory map untuk mengelola RAM.
- Belum ada physical page allocator, virtual memory manager, heap, atau proteksi halaman.
- Pointer informasi boot harus berada di 1 GiB pertama karena bootstrap saat ini hanya memetakan rentang tersebut.
- Hasil validasi wajib dibuktikan melalui CI/QEMU pada PR ini sebelum dinyatakan lulus.
