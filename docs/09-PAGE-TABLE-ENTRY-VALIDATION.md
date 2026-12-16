# Validasi Entry Page Table x86-64

## Cakupan

Tahap ini menambahkan pembentuk nilai entry leaf 4 KiB untuk format page table x86-64. Helper hanya membangun nilai 64-bit dan tidak menulis ke tabel halaman aktif, tidak mengalokasikan tabel, serta tidak mengubah CR3 atau TLB.

## Kontrak helper

- Alamat fisik harus page-aligned 4 KiB dan berada di bawah batas PMM eksperimental 1 GiB.
- Bit Present wajib aktif.
- Hanya flag Present, Writable, User, Write-through, Cache-disable, Accessed, Dirty, dan Global yang diterima.
- Bit PAT (bit 7), NX, large-page, dan bit yang belum didukung ditolak. NX belum diterima karena aktivasi EFER.NXE belum menjadi bagian bootstrap.
- Jika input tidak valid atau output null, helper mengembalikan gagal dan tidak mengubah output.

## Pengujian

Smoke test kernel memeriksa dua kombinasi entry valid, lalu menolak entry tanpa Present, alamat tidak sejajar, alamat di luar rentang fisik, dan flag PAT yang belum didukung. Sentinel `MSM_OS_X86_64_VMM_ENTRY_OK` diwajibkan oleh skrip boot QEMU.

## Batasan

Page-table walk read-only kini tersedia untuk root tabel aktif yang diekspor bootstrap. Walker memeriksa alamat canonical, status Present, batas alamat fisik setiap tabel, dan leaf 2 MiB; leaf 1 GiB sengaja ditolak karena belum dibuat bootstrap. Smoke test memeriksa beberapa alamat identity-mapped, batas 1 GiB, alamat non-canonical, dan output yang tidak berubah saat unmapped.\n\nIni belum VMM lengkap. Belum ada alokasi/pelepasan tabel, map/unmap, proteksi halaman, invalidasi TLB, address space proses, atau direct map. Implementasi mapping harus menunggu desain kepemilikan tabel dan validasi jalur akses fisik yang aman.
