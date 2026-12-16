# Allocator halaman struktur page table x86-64

## Tujuan
Menyediakan halaman fisik 4 KiB yang bersih untuk digunakan sebagai struktur paging x86-64 berikutnya, tanpa memodifikasi page table aktif.

## Kontrak
- `page_table_page_allocate()` mengambil satu halaman dari PMM dan mengosongkan seluruh 512 entri 64-bit.
- `page_table_page_release()` mengosongkan halaman sebelum mengembalikannya melalui `physical_page_free()`.
- Alamat fisik harus berada di rentang yang dikelola PMM (1 MiB–1 GiB) dan sejajar 4 KiB.
- Akses melalui alamat identity-mapped bootstrap; belum ada pemetaan virtual khusus.
- Pengujian memverifikasi dua halaman berbeda, alignment, seluruh entri nol, pengosongan saat release, penolakan double-release, dan accounting PMM.

## Batasan keamanan
- Belum ada pemasangan PML4/PDPT/PD/PT ke hierarki aktif.
- Tidak mengubah CR3, tidak melakukan TLB shootdown, dan tidak menyediakan proteksi halaman.
- Tidak aman untuk konkurensi SMP; belum ada lock.
- Page-table page release harus dipakai hanya untuk halaman struktur yang dimiliki pemanggil. API belum memiliki tipe/registry yang membedakan page-table page dari alokasi data biasa.
- Batas 1 GiB berasal dari identity map bootstrap, bukan batas perangkat keras.

## Gerbang validasi
CI harus lulus build ELF64, validasi Multiboot2, pembuatan ISO, pemeriksaan baseline x86-64, dan QEMU smoke test yang menemukan sentinel `MSM_OS_X86_64_PAGE_TABLE_ALLOC_OK`.
