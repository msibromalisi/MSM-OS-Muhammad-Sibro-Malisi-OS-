# Kontrak hierarki page table detached x86-64

## Status

Fondasi VMM saat ini menyediakan allocator halaman khusus page-table, walker translasi read-only, serta API untuk membangun hierarki page-table **detached** (belum terpasang pada root aktif). Implementasi masih eksperimental, single-CPU, dan dibatasi oleh identity map bootstrap 0–1 GiB.

Dokumen ini mencatat kontrak yang harus dipertahankan sebelum implementasi map/unmap aktif dimulai.

## Model kepemilikan

- Halaman tabel harus berasal dari `page_table_page_allocate()` dan tercatat pada registry khusus page-table.
- Pelepasan tabel hanya melalui `page_table_page_release()`. API PMM generik `physical_page_free()` menolak frame yang masih tercatat sebagai page-table; jalur internal khusus hanya dipakai setelah seluruh pemeriksaan release page-table lolos.
- Setiap child hanya boleh memiliki satu parent pada hierarki detached.
- Metadata relasi menyimpan indeks parent + 1 (nol berarti tidak ada parent) dan slot parent.
- Bitmap referensi cepat harus konsisten dengan metadata parent eksak. Operasi link, unlink, dan release menolak metadata yang tidak konsisten.
- Link memvalidasi bahwa parent dan child terdaftar, dimiliki PMM, masih dialokasikan, slot tujuan kosong, dan child belum direferensikan.
- Sebelum link, rantai ancestor ditelusuri. Relasi yang membentuk siklus atau memiliki edge/metadata ancestor yang tidak cocok ditolak.
- Unlink wajib cocok pada identitas parent, child, dan slot; entry parent harus benar-benar menunjuk ke child.
- Child harus kosong sebelum unlink. Subtree dilepas dari bawah ke atas; tabel non-kosong tidak boleh dilepas.
- Release hanya berlaku untuk halaman page-table terdaftar, tidak direferensikan, metadata konsisten, dimiliki PMM, dan seluruh 512 entry bernilai nol.

## Invarian penting

1. **Tidak ada child yatim:** child yang terhubung tidak dapat dilepas.
2. **Tidak ada parent palsu:** bitmap referensi dan metadata parent tidak boleh berbeda.
3. **Tidak ada siklus:** ancestor child tidak boleh menjadi parent baru.
4. **Tidak ada unlink lintas-slot:** parent, child, dan slot harus cocok persis.
5. **Tidak ada pelepasan tabel berisi entry:** seluruh entry harus nol.
6. **Kegagalan bersifat fail-closed:** jika metadata rusak atau tidak lengkap, operasi menolak perubahan.

## Validasi boot yang sudah tersedia

Smoke test allocator/hierarki menguji alokasi halaman berbeda dan bersih, penolakan halaman PMM biasa, link dan unlink, penolakan link ganda, indeks di luar batas, penolakan release saat child direferensikan, penolakan siklus ancestor, penolakan subtree non-kosong, ketepatan identitas parent/slot, ketidaksesuaian bitmap/metadata, dan accounting PMM.

CI tetap harus meluluskan seluruh gerbang: build ELF64, validasi Multiboot2, pembuatan ISO, pemeriksaan baseline instruksi x86-64, serta boot QEMU dengan serial sentinel.

## Batasan yang belum diselesaikan

- Hierarki detached belum dipasang ke CR3 dan tidak mengubah page table aktif.
- Belum ada API map/unmap virtual aktif, rollback transaksi alokasi, atau pemecahan leaf 2 MiB menjadi tabel 4 KiB.
- Belum ada invalidasi TLB lokal maupun shootdown lintas-CPU.
- Belum ada address space per proses, kernel/user isolation, guard page, demand paging, atau copy-on-write.
- Belum ada sinkronisasi SMP. Registry dan allocator tidak boleh dianggap thread-safe.
- Akses tabel bergantung pada identity map bootstrap; belum tersedia direct map umum untuk seluruh RAM.
- Dukungan NX, PAT/cache policy lengkap, dan validasi fitur paging perangkat keras belum menjadi kontrak yang selesai.

## Urutan pekerjaan sebelum map/unmap aktif

1. Selesaikan dan integrasikan validasi rentang alamat virtual canonical sesuai mode paging yang benar-benar diaktifkan.
2. Tetapkan API lookup/translation dengan kontrak status dan validasi entry untuk 4 KiB serta 2 MiB.
3. Rancang pemecahan huge-page secara transactional, termasuk rollback jika alokasi tabel gagal.
4. Tambahkan pemetaan detached dan validasi seluruh jalur sebelum ada commit ke root aktif.
5. Rancang aktivasi root/CR3 dan invalidasi TLB, dengan larangan melepas tabel yang masih aktif atau ter-cache.
6. Tambahkan tes fault-injection, boundary, permission, alias, dan regresi boot sebelum mengaktifkan penggunaan umum.

**Larangan rilis:** keberhasilan build ISO dan boot QEMU bukan bukti bahwa OS siap dipasang atau digunakan pada perangkat fisik. Klaim tersebut memerlukan uji boot dan instalasi pada perangkat yang didukung serta dokumentasi kompatibilitas.

## Kontrak transaksi detached (pembaruan)

Transaksi page-table detached menggunakan journal berbatas tetap untuk tiga jenis perubahan:

- **Allocation journal:** halaman page-table yang dialokasikan oleh transaksi.
- **Link journal:** edge parent-child yang berhasil dipasang oleh transaksi.
- **Leaf journal:** entry leaf 4 KiB yang berhasil ditulis ke tabel yang dialokasikan transaksi.

Kapasitas setiap journal dibatasi oleh konstanta implementasi. Kapasitas bukan alasan untuk melakukan truncation: operasi yang melampaui batas harus ditolak tanpa mengubah entry maupun metadata journal.

### Kepemilikan dan batas API

- Parent, child, dan tabel leaf harus tercatat sebagai alokasi page-table dalam transaksi yang sama.
- Frame fisik leaf bukan milik transaksi. Sebelum menulis leaf, API memverifikasi bahwa frame berada pada rentang yang dikelola, aligned 4 KiB, berstatus allocated, dan tercatat owned oleh PMM. Frame tetap milik pemanggil; transaksi hanya mengubah entry page-table dan tidak membebaskan frame data saat rollback. Pemanggil bertanggung jawab atas lifetime serta pelepasannya.
- API leaf saat ini hanya membangun entry 4 KiB pada tabel PT yang dialokasikan transaksi; API menolak frame reserved, free, unowned, serta frame yang sudah diregistrasikan sebagai page-table backing. Ini bukan pemetaan virtual aktif dan bukan pengganti validasi jalur lengkap.
- Transaksi hanya boleh mengubah hierarki detached. Root aktif, CR3, TLB, dan tabel yang digunakan CPU tidak disentuh.

### Status transaksi dan rollback

Belum ada API commit transaksi yang memindahkan ownership hierarki detached ke pemanggil. API yang tersedia saat ini adalah konstruksi dan rollback; jangan menganggap transaksi telah memiliki lifecycle commit yang siap dipakai.

Rollback melakukan validasi seluruh kapasitas dan catatan journal sebelum perubahan destruktif pertama. Untuk setiap leaf, nilai entry saat ini harus sama persis dengan nilai yang dicatat ketika entry dibuat. Jika ada perubahan eksternal, rollback berhenti (fail-closed) dan tidak menghapus entry yang tidak lagi dimiliki transaksi.

Jika validasi awal lolos, urutan rollback wajib:

1. Hapus leaf entry yang dicatat, urut terbalik.
2. Lepas link parent-child yang dicatat, urut terbalik.
3. Lepas halaman page-table yang dialokasikan, urut terbalik.

Urutan ini menjaga syarat bahwa child harus kosong sebelum unlink dan tabel harus tidak direferensikan sebelum release. Frame data tetap berada di bawah kepemilikan pemanggil.

### Batas yang masih berlaku

Journal ini belum merupakan API map/unmap virtual yang siap dipakai kernel. Belum ada pemetaan aktif, penggantian CR3, invalidasi TLB, sinkronisasi SMP, pemecahan huge-page, atau manajemen lifetime frame data. Sebelum fitur tersebut tersedia, jangan gunakan transaksi detached sebagai mekanisme pemetaan proses atau heap.

## Pemecahan huge-page 2 MiB secara detached dan transactional

Tahap eksperimental berikutnya menyediakan pemecahan satu PDE 2 MiB di dalam page-directory detached yang dimiliki transaksi:

- PDE harus present dan memiliki bit large.
- Physical base harus aligned 2 MiB dan seluruh rentang 2 MiB harus berada di bawah `PHYSICAL_LIMIT`.
- Reserved low bits, unsupported high bits, dan PAT pada huge-page ditolak. PAT sengaja ditolak karena pemetaan PAT 2 MiB ke PAT 4 KiB belum menjadi kontrak yang didukung.
- Tabel PT baru disiapkan lengkap dengan 512 leaf 4 KiB sebelum parent PDE diganti.
- Journal split mencatat parent, child, slot, PDE asli, physical base, dan flags leaf.
- Rollback memverifikasi seluruh 512 leaf sama persis dengan hasil yang diharapkan sebelum perubahan, membersihkan leaf, melepas link child, lalu melepaskan seluruh tabel yang dialokasikan transaksi. Karena parent PD juga merupakan alokasi transaksi, slot PDE split dibiarkan kosong; PDE 2 MiB lama tidak dipulihkan ke tabel yang akan segera dilepas.

Setelah rollback berhasil, seluruh penghitung dan record journal harus dikosongkan agar tidak menyimpan alamat halaman yang sudah dilepas. Split ini hanya berlaku pada hierarki detached dan transaksi single-threaded. Tidak ada perubahan root aktif, CR3, atau TLB. Frame fisik yang ditunjuk oleh leaf tetap berada di luar kepemilikan transaksi; split hanya mengubah representasi page-table, bukan mengalokasikan atau membebaskan frame data.

**Belum didukung:** PAT, NX, 1 GiB huge-page, splitting pada root aktif, TLB invalidation/shootdown, serta sinkronisasi SMP. QEMU CI tidak membuktikan kompatibilitas hardware fisik.


## Referensi frame data pada leaf detached

API transaksi leaf 4 KiB mempertahankan penghitung referensi per frame fisik yang dikelola PMM. Setiap leaf yang berhasil dipasang menaikkan penghitung; alias diperbolehkan selama penghitung tidak melampaui `UINT16_MAX`. Journal leaf menyimpan alamat frame data yang tepat. Rollback terlebih dahulu memvalidasi entry dan penghitung, lalu menghapus leaf dan menurunkan referensi satu per satu. `physical_page_free()` menolak frame dengan penghitung referensi bukan nol. Dengan demikian frame tidak dapat dilepas saat masih ditunjuk oleh leaf yang dibuat melalui API transaksi ini. Frame tetap milik pemanggil; rollback tidak membebaskan frame data. Penghitung ini belum mencakup mapping huge-page yang sudah ada dan hanya melacak leaf 4 KiB yang dibuat melalui API transaksi.
