# Gerbang Validasi Kernel dan Rilis MSM OS

Dokumen ini menetapkan bukti minimum sebelum suatu komponen atau image disebut berfungsi.

## Gerbang 0 — Integritas sumber

- Commit sumber dan versi toolchain dipatok.
- Working tree bersih saat build.
- Dependensi terkunci dan dapat diunduh dari sumber tepercaya.
- Lisensi dan atribusi komponen diketahui.
- Artefak build tidak diambil dari cache yang tidak tervalidasi.

## Gerbang 1 — Build kernel

- Build dilakukan dari checkout bersih.
- Compiler dan linker target tercatat.
- Kernel menghasilkan format executable yang ditentukan.
- Entry point, section, alignment, relocasi, dan simbol linker divalidasi.
- Tidak ada unresolved symbol yang tidak dijelaskan.
- Tidak ada asumsi bahwa build aplikasi host membuktikan build kernel freestanding.

## Gerbang 2 — Validasi boot

- Image boot dibuat dari hasil build yang sama.
- Format partisi dan boot protocol diperiksa.
- QEMU dijalankan dengan mesin, firmware, CPU, memori, dan perangkat yang dicatat.
- Serial log disimpan.
- Sentinel boot berurutan digunakan untuk membuktikan tahap yang benar-benar tercapai.
- Timeout, exit code, dan log kegagalan dipertahankan.
- Boot sukses hanya berlaku untuk konfigurasi uji yang dicatat.

## Gerbang 3 — Uji subsistem

Minimal, sesuai tahap implementasi:
- allocator fisik dan virtual;
- interrupt dan timer;
- scheduler dan context switch;
- isolasi proses dan user mode;
- syscall dan ABI;
- VFS dan driver penyimpanan;
- jaringan;
- keamanan dan permission boundary.

Setiap pengujian harus menguji perilaku, bukan sekadar keberadaan file atau string.

## Gerbang 4 — Validasi image ISO

- ISO dihasilkan secara deterministik dari commit yang dipatok.
- Struktur ISO dan entri boot diperiksa.
- File kernel dan bootloader di dalam ISO dicocokkan checksum-nya dengan hasil build.
- ISO diuji boot di QEMU dengan log dan exit code yang dapat diperiksa.
- SHA-256 dicatat dan diverifikasi.
- Artifact diunggah hanya jika berasal dari run yang dapat ditelusuri.

## Gerbang 5 — Uji perangkat fisik

Sebelum rilis perangkat:
- daftar model dan revisi perangkat dicatat;
- firmware/UEFI dan pengaturan Secure Boot dicatat;
- media USB dan prosedur instalasi diuji;
- input, tampilan, penyimpanan, jaringan, dan pemulihan diuji;
- prosedur rollback dan pemulihan data dijelaskan.

Satu perangkat yang berhasil boot tidak membuktikan kompatibilitas universal.

## Status hasil

Gunakan label terpisah:
- DIRANCANG
- DIIMPLEMENTASIKAN
- LULUS UJI OTOMATIS
- TERUJI QEMU/EMULATOR
- TERUJI PERANGKAT FISIK
- SIAP RILIS

Jangan menaikkan status berdasarkan dokumentasi, nomor fase, badge README, atau workflow yang hanya terdefinisi. Status harus menunjuk commit, workflow/run, konfigurasi, dan artefak yang menjadi bukti.

## Kebijakan ISO

MSM OS belum boleh disebut siap instalasi atau diberikan sebagai ISO rilis sampai Gerbang 0–4 lulus untuk target x86-64. Status ARM64, tablet, dan ponsel dicatat terpisah. Image eksperimental boleh diterbitkan dengan label jelas bahwa image tersebut bukan rilis stabil dan dapat merusak data.
