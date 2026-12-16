# Fondasi Validasi Alamat Virtual x86-64

## Cakupan

Tahap pertama VMM ini hanya menyediakan validasi alamat virtual untuk paging empat tingkat (4-level paging) dengan alamat canonical 48-bit. Tahap ini belum melakukan pemetaan atau pelepasan halaman.

## Aturan alamat canonical

Pada mode 48-bit, bit 63 sampai 48 harus merupakan salinan bit 47:

- Jika bit 47 bernilai 0, 16 bit teratas harus 0.
- Jika bit 47 bernilai 1, 16 bit teratas harus 0xffff.

Rentang canonical yang diterima:
- `0x0000000000000000` sampai `0x00007fffffffffff`
- `0xffff800000000000` sampai `0xffffffffffffffff`

Rentang di antara kedua wilayah tersebut non-canonical dan harus ditolak sebelum digunakan sebagai alamat virtual.

## Pemeriksaan alignment

Helper alignment memeriksa bahwa 12 bit terbawah bernilai nol untuk halaman 4 KiB. Pemeriksaan ini terpisah dari validasi canonical; alamat dapat canonical tetapi tetap tidak page-aligned.

## Pengujian boot

Smoke test memeriksa:
- Alamat nol dan kedua batas rentang canonical.
- Alamat non-canonical tepat di sisi atas wilayah rendah dan sisi bawah wilayah tinggi.
- Alamat page-aligned dan alamat yang bergeser satu byte.
- Sentinel `MSM_OS_X86_64_VMM_ADDRESS_OK` harus muncul sebelum pengujian allocator PMM dinyatakan lulus.

## Batasan dan langkah berikutnya

- Bootstrap masih memakai identity mapping 0–1 GiB dengan page besar 2 MiB.
- Belum ada API untuk walk, create, map, unmap, atau destroy page table.
- Belum ada direct-map/higher-half layout, address space per proses, TLB shootdown, atau proteksi user/supervisor.
- Alamat fisik yang dapat dialokasikan masih dibatasi PMM sampai 1 GiB.
- Tahap berikutnya harus mendesain representasi entry PML4/PDPT/PD/PT, validasi alamat fisik dan flags, serta mekanisme akses tabel halaman yang aman sebelum mengaktifkan mutasi page table.
- Pengujian QEMU tidak membuktikan kompatibilitas perangkat fisik.

