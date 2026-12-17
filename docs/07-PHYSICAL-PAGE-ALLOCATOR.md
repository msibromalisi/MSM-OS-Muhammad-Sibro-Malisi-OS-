# Physical Page Allocator Eksperimental

## Tujuan

Menyediakan alokasi halaman fisik dasar untuk bootstrap kernel x86-64. Implementasi ini dibatasi pada rentang fisik 0–1 GiB karena hanya rentang tersebut yang identity-mapped oleh bootstrap saat ini.

## Implementasi

- Bitmap statis dengan satu bit per halaman 4 KiB.
- Seluruh halaman awalnya berstatus reserved.
- Hanya halaman lengkap yang berada di dalam entri memory map bertipe available yang dibuka.
- Batas atas rentang dipotong pada 1 GiB; memori di atasnya belum dapat dialokasikan.
- Memori rendah sampai 1 MiB tetap dicadangkan.
- Simbol linker `__kernel_start` dan `__kernel_end` menandai seluruh image kernel, termasuk BSS dan bitmap.
- Blok informasi Multiboot2 dicadangkan.
- Rentang modul yang dilaporkan Multiboot2 dicadangkan agar tidak tertimpa allocator.
- Alokasi mengembalikan alamat fisik halaman 4 KiB atau nol jika kehabisan memori.

## Smoke test

Kernel mencoba mengalokasikan tiga halaman, lalu memeriksa bahwa:

- Tidak ada hasil nol.
- Ketiga alamat berbeda.
- Ketiga alamat sejajar 4 KiB.

Jika berhasil, kernel menulis `MSM_OS_X86_64_PMM_OK`. Jika gagal, kernel menulis `MSM_OS_X86_64_PMM_FAIL` dan mengakhiri QEMU dengan status gagal.

## Batasan penting

- `physical_page_free` hanya melepas halaman data yang benar-benar dimiliki allocator; halaman reserved, alamat tidak sejajar, alamat di luar batas, double-free, dan frame yang terdaftar sebagai page-table ditolak. Pelepasan page-table wajib melalui `page_table_page_release` agar registry khusus tidak tertinggal.
- Bitmap kepemilikan terpisah mencegah kernel image, metadata boot, dan halaman reserved dilepas secara tidak sengaja.
- Belum ada lock atau sinkronisasi SMP; implementasi hanya untuk satu CPU dan interrupt dinonaktifkan.
- Belum ada virtual memory manager, heap, page-table mapping API, NUMA, atau dukungan RAM di atas 1 GiB.
- Belum ada reclaim bootloader memory selain rentang modul yang secara eksplisit dicadangkan.
- Belum ada pengujian stress, fragmentation, atau pengujian pada perangkat fisik.
- Bitmap statis mengonsumsi 32 KiB untuk mengelola 1 GiB dengan halaman 4 KiB.

## Gerbang penerimaan

Perubahan hanya dinyatakan lulus setelah CI melakukan build bersih, validasi ELF/Multiboot2, pembuatan ISO, boot QEMU, menemukan sentinel memory map dan PMM, serta memverifikasi debug-exit sukses.


## Validasi konsistensi bitmap

Boot smoke test juga melakukan satu pemindaian diagnostik terhadap seluruh bitmap 1 GiB. Jumlah bit bebas harus sama dengan `physical_pages_available`, tidak boleh ada halaman di bawah 1 MiB yang berstatus bebas, dan allocation hint harus berada dalam rentang halaman yang dapat dikelola. Jika pemeriksaan gagal, kernel mengeluarkan sentinel PMM gagal dan menghentikan boot. Pemindaian ini hanya untuk validasi saat boot, bukan jalur alokasi normal.

## Validasi pelepasan halaman

Smoke test melepas satu halaman hasil alokasi, memeriksa perubahan penghitung, menolak double-free, menolak pelepasan halaman reserved, menolak alamat tidak sejajar, lalu mengalokasikan halaman lagi. Bitmap kepemilikan terpisah memastikan hanya halaman yang dialokasikan melalui API ini yang dapat dilepas. Implementasi tetap single-CPU dan belum memiliki sinkronisasi SMP.


## Pemisahan lifecycle halaman page-table

API PMM generik menolak frame yang tercatat pada registry page-table. Jalur khusus `page_table_page_release` melakukan pemeriksaan metadata parent, status referensi, ownership PMM, dan seluruh 512 entry kosong sebelum memakai jalur pelepasan internal yang diizinkan untuk page-table. Tes boot memastikan pemanggilan `physical_page_free` langsung terhadap page-table gagal tanpa mengubah registry, ownership, allocation bitmap, atau accounting. Ini mencegah frame yang masih dikenali sebagai struktur paging kembali beredar sebagai halaman bebas.


## Perlindungan frame yang masih dipetakan

PMM generik menolak pelepasan frame ketika penghitung referensi leaf detached 4 KiB bukan nol. Referensi dibuat dan dilepas oleh API transaksi page-table; pelepasan hanya terjadi setelah rollback memvalidasi dan menghapus leaf yang dicatat. Cakupan ini belum mencakup semua kemungkinan mapping atau root aktif.

## Invarian penghitung referensi mapping

Validasi accounting PMM menolak frame dengan referensi mapping nonzero apabila frame tidak sedang allocated, tidak dimiliki allocator, atau terdaftar sebagai page-table. Sebelum rollback mengubah entry apa pun, journal juga menghitung multiplicity alias per frame dan memastikan penghitung global cukup untuk seluruh leaf dalam transaksi. Ini mencegah rollback parsial ketika metadata referensi lebih kecil daripada jumlah alias yang hendak dilepas. Pemeriksaan ini tetap merupakan invariant lokal terhadap referensi yang dikelola API detached 4 KiB, bukan audit seluruh page-table root atau mapping aktif.
