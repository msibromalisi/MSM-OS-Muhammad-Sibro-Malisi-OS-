# Page Table Walk x86-64 (Read-only)

## Tujuan

Menyediakan translasi alamat virtual ke alamat fisik melalui root PML4 yang dibuat bootstrap. Tahap ini hanya membaca struktur page table; tidak mengubah entry, CR3, atau TLB.

## Kontrak dan batas keamanan

- Hanya alamat virtual canonical 48-bit yang diterima.
- Root PML4 diekspor oleh bootstrap dan harus berada di rentang identity-mapped 0–1 GiB serta page-aligned.
- Setiap alamat tabel turunan diperiksa agar berada di bawah batas identity map 1 GiB sebelum dereference.
- Entry non-present menghasilkan status unmapped; metadata tidak valid menghasilkan status error.
- Leaf 2 MiB didukung sesuai format bootstrap. Leaf 1 GiB ditolak eksplisit karena belum dibentuk bootstrap.
- Leaf 4 KiB dapat dibaca bila struktur PT tersedia, walaupun bootstrap saat ini hanya membentuk leaf 2 MiB.
- Output fisik hanya ditulis ketika translasi berhasil dan hasil harus berada dalam rentang identity map.
- Walker mengasumsikan page-table pages yang dirujuk tetap berada dalam identity map bootstrap. Ini bukan primitive untuk tabel arbitrer atau address space proses.

## Pengujian boot

Smoke test memeriksa translasi identity-map pada batas 2 MiB dan beberapa lokasi hingga byte terakhir di bawah 1 GiB. Ia juga memeriksa alamat tepat 1 GiB sebagai unmapped, alamat non-canonical sebagai error, pointer output null, serta sentinel output yang harus tetap tidak berubah ketika translasi gagal. Sentinel `MSM_OS_X86_64_VMM_WALK_OK` diwajibkan oleh skrip QEMU.

## Batasan

Belum ada page-table allocation, create, map, unmap, free, permission management, TLB invalidation, SMP shootdown, direct map, higher-half mapping, atau address space per proses. Jangan gunakan walker ini untuk mengakses tabel yang belum dipastikan berada di identity map.
