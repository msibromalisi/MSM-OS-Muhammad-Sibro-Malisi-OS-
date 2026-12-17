# Kontrak transaksi pemetaan virtual x86-64

## Status dan tujuan

Dokumen ini menetapkan rancangan sebelum MSM OS memiliki operasi map/unmap yang mengubah hierarki page table aktif. Ini adalah **spesifikasi desain**, bukan klaim bahwa transaksi pemetaan telah diimplementasikan.

Fondasi saat ini menyediakan PMM eksperimental untuk rentang fisik terbatas, allocator halaman page-table khusus, hierarki detached, serta walker translasi read-only untuk leaf 4 KiB dan 2 MiB. Root aktif belum boleh dimutasi melalui rancangan ini.

## Prinsip keselamatan

1. **Preflight sebelum alokasi:** seluruh input, rentang, alignment, canonicality, flag, dan batas fisik divalidasi sebelum membuat tabel.
2. **Detached-first:** tabel perantara baru dibangun dan diperiksa di luar root aktif.
3. **Journal eksplisit:** setiap resource yang dialokasikan atau relasi yang dibuat dicatat dalam journal transaksi berbatas tetap.
4. **Commit tunggal:** tidak ada perubahan root aktif sebelum seluruh prasyarat dan jalur target lolos validasi.
5. **Rollback terbalik:** kegagalan membatalkan perubahan dalam urutan terbalik, melepas relasi, lalu melepaskan tabel baru yang kosong.
6. **Fail-closed:** metadata tidak konsisten, entry tak dikenal, alias yang dilarang, atau kegagalan rollback menghentikan operasi; jangan melanjutkan seolah transaksi berhasil.
7. **Tidak melepas resource aktif:** tabel yang masih dapat dijangkau dari root aktif atau mungkin dipakai CPU/TLB tidak boleh dibebaskan.

## Tahap A — preflight input

Sebelum alokasi atau mutasi, implementasi wajib:

- Memastikan mode paging yang aktif diketahui; untuk kontrak awal gunakan canonical virtual address 48-bit hanya jika LA48 telah dikonfirmasi aktif.
- Memeriksa alamat awal dan akhir virtual, overflow saat menghitung ukuran/rentang, serta bahwa seluruh rentang berada pada satu rentang canonical yang valid.
- Memeriksa alignment sesuai ukuran mapping: 4 KiB atau 2 MiB.
- Memeriksa physical address berada dalam rentang yang dikelola dan tidak melewati batas fisik yang dapat diakses melalui pemetaan kernel saat ini.
- Memastikan ukuran dan offset tidak menyebabkan overflow atau melintasi batas yang tidak didukung.
- Memvalidasi flag terhadap fitur CPU yang benar-benar diaktifkan. NX tidak boleh dipakai sebelum EFER.NXE disiapkan; bit reserved harus ditolak.
- Memastikan kebijakan ownership dan aliasing untuk frame fisik telah ditetapkan. Jangan menganggap setiap frame PMM bebas otomatis aman untuk dipetakan.
- Memastikan operasi tidak menimpa mapping yang sudah ada kecuali API replace terpisah secara eksplisit mendefinisikannya.

Kegagalan preflight harus menghasilkan nol alokasi dan nol perubahan page table.

## Tahap B — perencanaan jalur

Bangun rencana jalur dari root detached atau representasi rencana yang tidak memodifikasi root aktif.

- Tentukan indeks PML4, PDPT, PD, dan PT untuk setiap halaman/range.
- Klasifikasikan entry pada setiap level: kosong, valid dan dapat digunakan, sudah terpetakan, atau malformed.
- Pastikan hak akses efektif hasil gabungan ancestor tidak lebih longgar daripada kebijakan yang diminta.
- Identifikasi seluruh tabel perantara yang perlu dibuat.
- Periksa kapasitas journal sebelum alokasi pertama. Jika kapasitas tidak cukup, tolak transaksi tanpa perubahan.
- Jangan menafsirkan bit software/reserved sebagai alamat atau flag yang sah tanpa kontrak eksplisit.

## Tahap C — alokasi dan konstruksi detached

Setiap tabel baru harus berasal dari allocator page-table khusus dan tercatat pada journal sebelum dipakai.

Journal minimal menyimpan:
- alamat fisik halaman tabel;
- level tabel dan tujuan parent/slot;
- status alokasi;
- status link detached;
- urutan pembuatan untuk rollback.

Aturan:
- Tabel baru harus zeroed dan diverifikasi kosong.
- Validasi hasil alokasi sebelum dereference.
- Link hanya melalui API detached yang memeriksa ownership, parent, slot, dan metadata.
- Jangan menghubungkan tabel baru ke root aktif pada tahap ini.
- Jika alokasi atau link gagal, masuk ke rollback; jangan meninggalkan halaman tanpa catatan.

## Tahap D — huge-page splitting

Mengubah mapping 2 MiB menjadi mapping 4 KiB memerlukan pembuatan PT baru berisi 512 PTE yang mempertahankan semantik mapping lama.

Sebelum split:
- Validasi base fisik 2 MiB aligned dan seluruh 2 MiB berada pada rentang yang diizinkan.
- Validasi reserved bits dan permission/cache attributes.
- Definisikan cara menerjemahkan flag PDE lama ke 512 PTE, termasuk dirty/accessed, global, user, writable, dan cache policy.
- Tentukan bagaimana perubahan satu halaman memengaruhi alias dan mapping lain yang menunjuk frame yang sama.

Split harus dibangun detached dan seluruh 512 entry diverifikasi sebelum parent PDE diganti. Jangan melakukan split parsial. Jika ada flag yang belum didukung atau tidak dapat dipertahankan secara benar, tolak operasi.

## Tahap E — commit dan aktivasi

Tahap ini **belum diizinkan untuk implementasi aktif** sampai tersedia desain dan tes khusus untuk:

- serialisasi mutasi page table terhadap CPU lain;
- penanganan interrupt/preemption selama critical section;
- atomicity perubahan entry dan aturan memory ordering;
- reload CR3 atau invalidasi TLB yang tepat untuk perubahan tersebut;
- shootdown lintas-CPU jika address space dapat berjalan di lebih dari satu CPU;
- generasi/versioning address space untuk mencegah CPU memakai translation stale;
- kepemilikan root dan larangan membebaskan tabel yang masih aktif.

Commit harus memiliki titik linearization yang jelas. Kegagalan sebelum titik tersebut wajib meninggalkan root aktif tanpa perubahan. Setelah titik commit, kegagalan invalidasi TLB tidak boleh disamarkan sebagai rollback biasa; perlu protokol pemulihan yang eksplisit.

## Tahap F — rollback

Rollback dilakukan dalam urutan terbalik sesuai journal:

1. Batalkan perubahan detached terakhir.
2. Unlink relasi parent-child yang dibuat transaksi, dengan parent/child/slot yang sama persis.
3. Pastikan setiap tabel baru kosong dan tidak direferensikan.
4. Lepaskan tabel baru melalui allocator page-table khusus.
5. Verifikasi accounting PMM kembali ke nilai sebelum transaksi.

Rollback tidak boleh melepas tabel yang bukan milik transaksi. Jika metadata tidak cocok atau pelepasan gagal, tandai kondisi fatal/korupsi dan hentikan operasi lanjutan. Jangan menghapus bukti kegagalan dengan mengubah counter secara manual.

## Tahap G — unmap dan reclamation

Unmap harus menentukan apakah leaf 4 KiB atau 2 MiB, memvalidasi ownership mapping, dan menolak pelepasan frame yang tidak dimiliki oleh pemanggil.

Setelah leaf dihapus:
- lakukan invalidasi TLB sesuai scope CPU/address space;
- kosongkan dan unlink tabel perantara yang menjadi kosong;
- reclaim hanya setelah dipastikan tidak ada CPU yang masih dapat menggunakan translation atau referensi tabel;
- pertahankan frame fisik jika masih memiliki alias atau ownership lain.

Unmap tidak sama dengan free physical frame. Kedua lifecycle tersebut harus menjadi operasi terpisah dengan kontrak ownership yang jelas.

## Rencana pengujian wajib

Sebelum map/unmap aktif dipertimbangkan:

- preflight invalid: non-canonical, canonical-hole crossing, overflow, alignment salah, physical out-of-range, unsupported flags;
- fault injection pada setiap titik alokasi dan link;
- kapasitas journal habis sebelum alokasi;
- rollback setelah alokasi pertama, alokasi tengah, dan link terakhir;
- verifikasi tidak ada kebocoran halaman dan accounting kembali persis;
- konflik mapping yang sudah ada dan replace yang tidak diizinkan;
- permission efektif di setiap level;
- split 2 MiB dengan verifikasi seluruh 512 PTE dan offset;
- aliasing dan ownership frame;
- unmap tanpa free frame, lalu reclamation yang aman;
- regresi ELF64, Multiboot2, ISO, baseline x86-64, dan QEMU serial sentinel.

Pengujian QEMU tidak menggantikan pengujian SMP atau hardware fisik. Tambahkan uji pada perangkat nyata sebelum klaim kompatibilitas atau kesiapan instalasi.

## Gerbang implementasi

Urutan gerbang yang disarankan:

1. Selesaikan spesifikasi ownership frame dan alias.
2. Tambahkan planner/preflight murni tanpa alokasi.
3. Tambahkan journal bounded dan fault-injection untuk detached-only transaction.
4. Implementasikan split huge-page detached dengan tes lengkap.
5. Implementasikan map/unmap hanya pada root detached.
6. Rancang dan uji aktivasi CR3/TLB serta sinkronisasi.
7. Baru pertimbangkan integrasi root aktif setelah seluruh gerbang terdahulu lulus review dan CI.

**Batas rilis:** dokumen ini tidak menjadikan kernel siap instalasi. Build ISO dan boot QEMU hanya membuktikan jalur validasi yang diuji, bukan dukungan driver, hardware, installer, atau penggunaan harian.


## Implementasi referensi frame data — detached 4 KiB

Tahap eksperimental kini mencatat jumlah referensi untuk frame PMM yang dipasang oleh `page_table_transaction_map_leaf`. Setiap record leaf menyimpan alamat frame fisik; alias didukung dengan penghitung `uint16_t` per frame. Penghitung penuh menyebabkan mapping ditolak sebelum mutasi. Generic PMM free menolak frame yang masih memiliki referensi leaf. Rollback memvalidasi penghitung dan entry yang tepat sebelum menghapus leaf serta menurunkan penghitung. Ini hanya mencakup leaf 4 KiB yang dibangun melalui API transaksi; bukan registry global untuk mapping lama, huge-page, atau pemetaan aktif. Belum ada unmap/commit permanen, dan pemanggil tetap memiliki lifecycle frame data.

## Unmap leaf pada transaksi detached

API eksperimental `page_table_transaction_unmap_leaf` hanya boleh menghapus leaf 4 KiB yang masih tercatat pada journal transaksi yang sama dan berada di page-table milik transaksi. API memvalidasi slot, entry yang diharapkan, ownership/alokasi frame data, status bukan page-table, serta kecukupan penghitung referensi terhadap seluruh alias frame di journal sebelum mutasi. Setelah berhasil, entry dikosongkan, referensi diturunkan satu, dan record leaf dihapus dari journal. Penghapusan ini bersifat final untuk leaf tersebut: rollback berikutnya tidak membuatnya kembali, tetapi tetap melepaskan struktur page-table transaksi yang tersisa. Frame data tidak dibebaskan otomatis; pemanggil dapat melepasnya setelah seluruh referensi yang dikelola API menjadi nol.

Cakupan tetap terbatas pada tabel detached dan eksekusi single-threaded. API ini bukan unmap untuk root aktif, tidak melakukan TLB invalidation/shootdown, dan tidak mendukung mapping yang dibuat di luar transaksi. Belum ada commit/transfer ownership transaksi.
