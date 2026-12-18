# Rancangan lifecycle address space x86-64

## Status

Dokumen ini adalah kontrak desain untuk tahap berikutnya setelah transaksi page-table detached. Ini **belum merupakan implementasi address space**, belum mengaktifkan root baru, dan tidak mengizinkan perubahan CR3. Tujuannya adalah menetapkan ownership dan lifecycle agar API commit/destroy tidak membebaskan tabel yang masih dipakai CPU atau TLB.

## Sasaran tahap pertama

Tahap pertama hanya menargetkan address space kernel x86-64 eksperimental, single-CPU, dengan batas memori fisik yang saat ini dapat diakses. Address space user, isolasi proses, SMP, demand paging, copy-on-write, dan direct map seluruh RAM tetap di luar cakupan.

Sebuah address space harus memiliki satu root PML4 yang lifecycle-nya jelas. Root bootstrap yang sedang aktif adalah resource eksternal/boot-owned sampai ada mekanisme eksplisit untuk mengadopsi atau menggantinya. Jangan mendaftarkan root bootstrap sebagai alokasi transaksi hanya untuk membuat API tampak seragam.

## Model data yang diusulkan

Implementasi berikutnya dapat memperkenalkan objek konseptual berikut (nama field final mengikuti gaya kode):

- **root physical**: alamat fisik PML4, aligned 4 KiB dan berada pada rentang yang dapat diakses.
- **state**: status lifecycle yang tervalidasi.
- **ownership**: apakah root dan seluruh tabel reachable dimiliki objek ini atau dipinjam.
- **generation**: nomor monotonik untuk membedakan versi address space ketika kelak ada aktivasi/TLB.
- **active CPU mask**: belum diperlukan pada single-CPU awal; harus ditambahkan sebelum SMP.
- **accounting**: jumlah halaman page-table yang dimiliki dan status konsistensi registry.

Jangan menyimpan pointer virtual ke tabel sebagai identitas permanen. Identitas utama adalah physical frame yang telah divalidasi; dereference tetap harus melalui pemetaan yang sah.

## State machine

State yang direkomendasikan:

1. **UNINITIALIZED** — objek belum memiliki resource.
2. **BUILDING** — root dan subtree sedang dibangun secara detached.
3. **SEALED** — seluruh graph tervalidasi, satu root, seluruh tabel reachable, tidak ada orphan/duplikasi/cycle, dan tidak ada journal transaksi yang belum diselesaikan.
4. **ACTIVE** — root sedang digunakan CPU. Tahap ini dilarang sampai protokol aktivasi CR3/TLB tersedia.
5. **QUIESCING** — root tidak boleh menerima mutasi; seluruh CPU harus berhenti menggunakannya dan invalidasi translation harus selesai.
6. **DESTROYING** — subtree dilepas dari bawah ke atas setelah tidak aktif dan tidak ada referensi.
7. **DEAD** — seluruh resource milik objek telah dilepas; objek tidak dapat digunakan kembali tanpa inisialisasi baru.

Transisi yang diizinkan untuk implementasi detached awal:

- UNINITIALIZED -> BUILDING
- BUILDING -> SEALED, hanya setelah validasi graph dan accounting lulus
- BUILDING -> DESTROYING, melalui rollback transaksi yang tervalidasi
- SEALED -> DESTROYING, hanya jika belum pernah aktif dan seluruh root/subtree dimiliki objek
- DESTROYING -> DEAD, hanya setelah semua tabel berhasil dilepas

Transisi ke ACTIVE, QUIESCING, atau dari ACTIVE ke DESTROYING memerlukan protokol CPU/TLB terpisah dan tidak boleh disimulasikan dengan perubahan state saja.

## Kontrak kepemilikan root dan subtree

- Root address space harus berupa page-table frame yang dialokasikan melalui allocator khusus, kecuali objek secara eksplisit mencatat root pinjaman dengan aturan destroy yang melarang pelepasan root.
- Setiap page-table frame dalam subtree yang dimiliki harus tercatat pada registry page-table dan PMM.
- Setiap child hanya boleh memiliki satu parent; root tidak boleh memiliki parent.
- Semua entry present yang menunjuk ke tabel perantara harus cocok dengan metadata parent-child yang tercatat.
- Graph harus acyclic dan seluruh page-table allocation yang diklaim objek harus reachable dari root.
- Tidak boleh ada allocation journal terbuka, split journal yang belum diselesaikan, atau leaf journal yang masih berada dalam transaksi yang belum ditutup.
- Frame data bukan page-table harus mengikuti ownership dan mapping-reference contract PMM. Menghancurkan page table tidak otomatis membebaskan frame data.
- Kernel mapping yang dibagi antar address space kelak memerlukan shared ownership/refcount terpisah. Jangan menganggap subtree bersama dapat dilepas dengan aturan single-parent saat ini.

## Seal / validasi graph

Sebelum objek berubah menjadi SEALED, jalankan validasi read-only menyeluruh:

1. Validasi root: alignment, rentang fisik, status page-table registry, PMM allocated/owned, dan level PML4.
2. Walk semua entry present pada level yang didukung.
3. Untuk setiap child table, validasi alamat, alignment, registry, PMM ownership, dan edge parent/slot yang tepat.
4. Tolak large-page pada level yang tidak mendukungnya; untuk PDE 2 MiB, validasi format dan batas sesuai kontrak walker.
5. Tolak reserved/unsupported bits dan flag yang tidak didukung CPU.
6. Deteksi siklus, child ganda, parent ganda, serta page-table allocation yang tidak reachable.
7. Verifikasi seluruh allocation milik objek terhitung tepat satu kali.
8. Verifikasi leaf data mapping-reference accounting untuk mapping yang dibuat oleh API transaksi; jangan mengklaim cakupan mapping lama atau huge-page yang belum diregistrasikan.
9. Pastikan seluruh journal transaksi telah diselesaikan dan tidak ada operasi yang masih berlangsung.

Validasi gagal harus meninggalkan objek dalam BUILDING atau mengembalikannya melalui rollback yang aman; jangan mengubah status menjadi SEALED.

## Kontrak destroy detached

Destroy hanya diperbolehkan untuk address space yang belum pernah aktif, tidak dipinjam, dan seluruh subtree-nya dimiliki objek.

Urutan:

1. Validasi state dan ownership object.
2. Validasi ulang root dan seluruh graph sebelum perubahan destruktif.
3. Pastikan tidak ada parent eksternal, mapping journal terbuka, atau transaksi aktif.
4. Telusuri graph dari bawah ke atas.
5. Hapus leaf/table entries sesuai ownership contract; jangan free frame data hanya karena PTE dihapus.
6. Unlink child dengan identitas parent, child, dan slot yang tepat.
7. Pastikan setiap tabel kosong dan tidak direferensikan.
8. Lepaskan setiap page-table frame melalui API khusus.
9. Verifikasi registry dan PMM accounting kembali tepat.
10. Set state DEAD hanya setelah seluruh resource benar-benar dilepas.

Jika salah satu validasi atau release gagal, hentikan proses. Jangan memaksa counter, menghapus metadata untuk menutupi kegagalan, atau melanjutkan melepas ancestor yang mungkin masih memiliki child.

## Batas aktivasi dan TLB

Sebelum state ACTIVE diimplementasikan, desain terpisah wajib mencakup:

- pemeriksaan CPUID dan mode paging aktual (LA48/LA57);
- validasi root CR3 dan PCID bila digunakan;
- critical section terhadap interrupt/preemption;
- aturan memory ordering dan atomicity update entry;
- reload CR3 atau INVLPG/INVPCID dengan scope yang tepat;
- generation tracking untuk translation;
- shootdown dan acknowledgement dari setiap CPU yang pernah menjalankan address space;
- larangan reclamation sampai semua CPU mengonfirmasi quiescence;
- pemulihan jika invalidasi TLB gagal atau CPU tidak merespons.

QEMU single-vCPU tidak memvalidasi protokol SMP. Sampai seluruh butir ini memiliki implementasi dan tes, objek address space hanya boleh detached.

## API yang boleh dipertimbangkan setelah kontrak ini direview

- `page_table_address_space_initialize(...)`: membuat objek kosong; tidak mengalokasikan resource secara tersembunyi.
- `page_table_address_space_create_detached(...)`: membangun root milik objek melalui allocator khusus.
- `page_table_address_space_seal(...)`: validasi graph dan ownership tanpa mutasi mapping.
- `page_table_address_space_destroy_detached(...)`: menghancurkan objek yang belum pernah aktif.
- `page_table_address_space_translate(...)`: wrapper walker read-only yang mengikat lookup ke root objek tervalidasi.

API commit transaksi harus menerima objek BUILDING yang valid dan membuktikan bahwa semua allocation transaksi menjadi bagian graph reachable tepat satu kali. Jangan menambahkan API commit hanya dengan mengosongkan journal: itu akan kehilangan ownership dan membuat resource orphan.

## Gerbang pengujian

Sebelum implementasi dianggap layak:

- root salah alignment, di luar rentang, bukan page-table, atau tidak allocated;
- root dengan parent, root ganda, dan root kosong;
- child hilang dari registry, parent/slot mismatch, child ganda, cycle, dan orphan allocation;
- graph dengan tabel perantara malformed atau reserved bits;
- graph yang memuat PDE 2 MiB valid dan tidak valid;
- leaf alias dengan mapping-reference count benar, kurang, dan berlebih;
- kapasitas registry/journal habis tanpa perubahan state;
- fault injection pada setiap alokasi, link, unlink, dan release;
- destroy detached membuktikan tidak ada page-table leak dan tidak membebaskan frame data;
- percobaan destroy pada state ACTIVE/borrowed ditolak tanpa mutasi;
- regresi build ELF64, Multiboot2, ISO, baseline x86-64, dan QEMU serial sentinel.

Setiap test negatif harus membuktikan bukan hanya return code gagal, tetapi juga bahwa root, entry, metadata parent, registry, journal, dan accounting tidak berubah.

## Keputusan yang belum boleh diasumsikan

- Apakah root kernel baru akan menggantikan bootstrap root atau mengadopsi subtree tertentu.
- Bagaimana kernel mapping dibagi antar address space.
- Bagaimana direct map RAM dibangun dan dipertahankan.
- Bagaimana frame data dimiliki oleh proses, file cache, atau subsistem lain.
- Apakah target paging menggunakan LA48 atau LA57.
- Bagaimana aktivasi dan TLB shootdown berjalan pada SMP.

Keputusan tersebut harus dibuat dari bukti kode dan dukungan hardware, bukan ditebak dalam implementasi.

## Status rilis

Dokumen ini hanya menambah kontrak desain. Kernel tetap eksperimental. Lulus build/ISO/QEMU tidak berarti address-space management, GUI, driver, installer, dukungan ARM64/mobile, atau kesiapan instalasi fisik telah tersedia.


## Implementasi awal yang telah ditambahkan

Tahap implementasi awal memperkenalkan objek address space yang dapat mengadopsi satu transaksi detached secara eksplisit. Cakupan saat ini dibatasi sebagai berikut:

- Root PML4 harus menjadi alokasi pertama dalam transaksi dan tidak boleh memiliki parent.
- Setiap page-table allocation lain harus memiliki tepat satu parent yang tercatat.
- Urutan alokasi dan link harus parent-before-child agar rollback dapat melepas tabel dari bawah ke atas.
- Seluruh entry nonzero pada setiap tabel yang diadopsi harus cocok dengan tepat satu child link atau leaf 4 KiB yang tercatat.
- Leaf 4 KiB hanya diterima pada tabel PT di kedalaman tiga tingkat dari PML4.
- Frame data harus allocated, owned, bukan page-table, dan memiliki mapping-reference count yang cukup untuk semua alias transaksi.
- Adopsi menolak split 2 MiB pada versi awal; dukungan split memerlukan kontrak terpisah untuk menghitung dan melepas 512 leaf turunan tanpa salah membebaskan frame data.
- Jika validasi gagal, objek address space dan transaksi sumber tidak berubah.
- Jika adopsi berhasil, journal transaksi dipindahkan ke objek address space dan transaksi sumber dikosongkan.
- Destroy detached menggunakan rollback tervalidasi untuk melepas leaf, link, dan page-table allocation; frame data tetap dimiliki pemanggil dan tidak otomatis dibebaskan.

Tahap ini tetap detached dan single-CPU. Belum ada CR3 activation, TLB invalidation, shared kernel subtree, SMP shootdown, atau user process isolation. Pengujian harus membuktikan graph malformed ditolak tanpa mutasi, translasi 4 KiB berhasil, dan destroy mengembalikan seluruh page-table allocation serta mapping reference ke kondisi awal.


## Implementasi split 2 MiB pada adopsi address space

Tahap lanjutan memperluas validasi graph agar dapat menerima transaksi yang memiliki satu atau lebih record split 2 MiB, selama setiap split dibuat oleh API transaksi detached dan seluruh prasyarat berikut terpenuhi:

- Record split harus menunjuk parent PD dan child PT yang keduanya dimiliki transaksi.
- Parent harus berada tepat dua edge di bawah root PML4; child PT berada pada kedalaman tiga.
- Entry parent harus tepat sama dengan alamat child dan flag intermediate yang diturunkan dari PDE 2 MiB asal.
- PDE asal harus present, large, aligned, berada dalam batas fisik, serta tidak mengandung reserved bit atau PAT-large yang belum didukung.
- Seluruh 512 PTE hasil split harus cocok persis dengan base fisik, offset 4 KiB, dan flag yang dicatat pada journal.
- Tidak boleh ada record split ganda untuk parent/slot yang sama.
- Seluruh entry nonzero pada graph tetap harus terhitung tepat satu kali: link, leaf eksplisit, atau satu set 512 PTE yang dimiliki satu split record.

PTE turunan split mewarisi mapping huge-page yang sudah ada. PTE tersebut tidak menambah physical_page_mapping_references, karena registry referensi saat ini hanya mencakup leaf 4 KiB yang dibuat melalui page_table_transaction_map_leaf. Karena itu, dukungan ini tidak boleh ditafsirkan sebagai ownership/refcount global untuk frame yang dipetakan oleh huge page.

Pengujian QEMU menambahkan kasus adopsi graph PML4→PDPT→PD→PT hasil split, memodifikasi satu PTE untuk memastikan adopsi menolak graph yang rusak tanpa mengosongkan transaksi, memverifikasi translasi pada dua offset dalam rentang 2 MiB, lalu menghancurkan address space dan memeriksa PMM accounting kembali ke baseline.

Batas tetap: seluruh operasi detached dan single-CPU. Tidak ada aktivasi CR3, TLB invalidation, SMP shootdown, shared subtree, atau pemetaan aktif.

## Operasi leaf 4 KiB pada address space BUILDING

Address space yang masih berstatus BUILDING kini menyediakan wrapper map dan unmap 4 KiB yang memakai journal transaksi milik address space sebagai sumber kebenaran.

- Operasi hanya menerima tabel PT biasa yang terdaftar dalam graph milik address space dan tepat berada tiga parent-edge di bawah root PML4. PT hasil split 2 MiB sengaja ditolak: 512 entry warisannya masih dimiliki oleh split journal dan belum memiliki mekanisme overlay leaf yang aman.
- Map melakukan validasi graph sebelum mutasi, memeriksa kapasitas journal, slot kosong, validitas entry, ownership/alokasi frame data, larangan memakai frame page-table, dan batas mapping-reference sebelum meneruskan ke API transaksi.
- Unmap hanya menghapus leaf yang tercatat dalam journal. Referensi frame dikurangi melalui jalur transaksi yang sudah memeriksa entry dan konsistensi alias.
- Graph divalidasi kembali setelah operasi. Kegagalan preflight tidak mengubah page table maupun journal.
- Operasi ini menolak address space SEALED. Setelah seal, interface map/unmap BUILDING tidak dapat mengubah mapping.

Pengujian QEMU memperluas skenario adopsi: unmap leaf awal, map ulang, menambahkan alias ke frame yang sama, menghapus alias, memeriksa reference count pada setiap langkah, lalu seal, translate, destroy, dan memastikan accounting kembali ke baseline.

Cakupan masih terbatas pada leaf 4 KiB yang dikelola journal. Ini bukan interface untuk mengubah mapping aktif, bukan unmap dari split-generated PTE yang diwarisi, dan tidak menambah CR3/TLB/SMP support.

## Pembangunan subtree langsung dari root BUILDING

API `page_table_address_space_create_child_table` membangun satu edge pada satu waktu tanpa transaksi eksternal/adopsi. API hanya menerima parent yang telah tervalidasi dan dimiliki address space; kedalaman parent dibatasi PML4, PDPT, atau PD sehingga PT tidak dapat memiliki child table. Slot harus kosong, flags harus sesuai format intermediate entry, dan kapasitas allocation/link journal harus tersedia sebelum alokasi.

Alokasi child dicatat parent-before-child, kemudian dihubungkan dan dimasukkan ke journal edge. Jika link gagal, child yang masih terlepas dilepas melalui allocator page-table sebelum allocation journal dikurangi. Graph dan accounting diuji kembali setelah tiap operasi. Kapasitas tetap dibatasi konstanta journal yang ada (maksimal empat page-table allocations dalam tahap ini).

Regresi membangun PML4→PDPT→PD→PT dari root baru, menolak parent PT, slot di luar rentang, dan flags reserved tanpa mengubah output/owned-page count, lalu memetakan frame 4 KiB, seal, translate, destroy, serta memverifikasi PMM kembali ke baseline. Implementasi tetap detached; aktivasi CR3, TLB, SMP, dan shared subtree belum tersedia.
