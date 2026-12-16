# Allocator halaman struktur page table x86-64

## Tujuan
Menyediakan halaman fisik 4 KiB yang bersih untuk digunakan sebagai struktur paging x86-64 berikutnya, tanpa memodifikasi page table aktif.

## Kontrak
- `page_table_page_allocate()` mengambil satu halaman dari PMM dan mengosongkan seluruh 512 entri 64-bit.
- `page_table_page_release()` hanya menerima halaman yang tercatat dalam registry khusus page-table, memverifikasi kepemilikan PMM, mengosongkan halaman, lalu mengembalikannya melalui `physical_page_free()`.
- Bitmap tipe page-table terpisah dari bitmap kepemilikan PMM; halaman data biasa tidak dapat dilepas melalui API page-table dan tidak akan disentuh isinya.
- Alamat fisik harus berada di rentang yang dikelola PMM (1 MiB–1 GiB) dan sejajar 4 KiB.
- Akses melalui alamat identity-mapped bootstrap; belum ada pemetaan virtual khusus.
- Pengujian memverifikasi dua halaman berbeda, alignment, seluruh entri nol, pengosongan saat release, penolakan double-release, penolakan halaman PMM biasa tanpa mengubah isinya, dan accounting PMM.

## Batasan keamanan
- Belum ada pemasangan PML4/PDPT/PD/PT ke hierarki aktif.
- Tidak mengubah CR3, tidak melakukan TLB shootdown, dan tidak menyediakan proteksi halaman.
- Tidak aman untuk konkurensi SMP; belum ada lock.
- Registry tipe masih berupa bitmap statis dan bersifat single-CPU; belum ada lock untuk konkurensi SMP.
- Registry memastikan API release hanya menerima halaman yang dialokasikan lewat `page_table_page_allocate()`, tetapi belum membuktikan bahwa halaman tidak sedang direferensikan oleh hierarki page-table aktif. Jangan lepaskan halaman yang masih terpasang.
- Batas 1 GiB berasal dari identity map bootstrap, bukan batas perangkat keras.

## Gerbang validasi
CI harus lulus build ELF64, validasi Multiboot2, pembuatan ISO, pemeriksaan baseline x86-64, dan QEMU smoke test yang menemukan sentinel `MSM_OS_X86_64_PAGE_TABLE_ALLOC_OK`.


## Hierarki terlepas (detached) — tahap awal

- `page_table_detached_link_child()` menghubungkan halaman anak yang terdaftar ke slot tabel induk yang terdaftar, hanya jika slot masih nol dan anak belum memiliki induk.
- `page_table_detached_unlink_child()` memutus hubungan setelah memverifikasi bahwa slot induk menunjuk ke alamat anak yang diminta.
- Bitmap referensi mencegah pelepasan halaman anak selama masih terhubung.
- Halaman induk yang masih memiliki entri non-nol tidak dapat dilepas; caller harus melepas hubungan dan mengosongkan slot terlebih dahulu.
- Pengujian mencakup link, penolakan link ganda, indeks di luar batas, penolakan halaman PMM biasa, penolakan release saat direferensikan, unlink, dan penolakan release tabel induk yang masih berisi entri.

API ini hanya membangun/mengubah relasi satu tingkat yang belum aktif. API tidak mengubah root PML4 aktif, CR3, mapping virtual yang sedang berjalan, atau TLB. Ini bukan implementasi map/unmap virtual umum dan belum aman untuk SMP.


## Kepemilikan relasi parent yang eksak

Registry detached kini menyimpan identitas parent (indeks halaman parent + 1) dan indeks slot untuk setiap child. Nilai nol berarti tidak ada parent. Operasi unlink wajib cocok pada ketiga hal: child, parent, dan slot; entri duplikat yang dimanipulasi di parent lain tidak dapat melepas proteksi child. Metadata dihapus hanya setelah slot parent dikosongkan. Biaya metadata tetap dan eksplisit: 4 byte indeks parent serta 2 byte indeks slot per halaman fisik yang dikelola (sekitar 1,5 MiB untuk jendela 1 GiB), di luar bitmap. Ini masih prototipe satu tingkat, single-CPU, dan detached; belum ada map/unmap aktif atau SMP.


## Hierarki detached bertingkat

API detached mendukung relasi parent-child bertingkat dengan satu parent per child. Sebelum link, implementasi menelusuri rantai ancestor parent dan memverifikasi setiap edge terhadap metadata parent/slot serta entri page table yang benar. Link ditolak jika child adalah ancestor, rantai metadata rusak, atau batas jumlah halaman terlampaui. Unlink hanya diizinkan ketika tabel child kosong; subtree harus dilepas dari bawah ke atas agar tidak ada subtree yatim. Seluruh operasi tetap detached: belum mengubah CR3, tabel aktif, atau TLB. Registry masih single-CPU dan belum memiliki sinkronisasi SMP.
