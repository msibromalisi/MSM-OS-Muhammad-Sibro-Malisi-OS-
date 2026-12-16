#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail

ISO="build/msm-os-x86_64.iso"
LOG="build/qemu-serial.log"
DEBUG="build/qemu-debug.log"

command -v qemu-system-x86_64 >/dev/null
test -s "$ISO"
rm -f "$LOG" "$DEBUG"

set +e
timeout --kill-after=2s 15s qemu-system-x86_64 \
  -machine pc,accel=tcg \
  -cpu qemu64 \
  -m 256M \
  -cdrom "$ISO" \
  -boot d \
  -display none \
  -monitor none \
  -serial "file:$LOG" \
  -no-reboot \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -d int,guest_errors,cpu_reset \
  -D "$DEBUG"
status=$?
set -e

cat "$LOG" 2>/dev/null || true

for sentinel in MSM_OS_X86_64_MEMORY_MAP_OK MSM_OS_X86_64_VMM_ADDRESS_OK MSM_OS_X86_64_VMM_ENTRY_OK MSM_OS_X86_64_VMM_WALK_OK MSM_OS_X86_64_PMM_FREE_OK MSM_OS_X86_64_PAGE_TABLE_ALLOC_OK MSM_OS_X86_64_PMM_ACCOUNTING_OK MSM_OS_X86_64_PMM_OK MSM_OS_X86_64_BOOT_OK; do
  if ! grep -Fq "$sentinel" "$LOG"; then
    echo "[GAGAL] Sentinel $sentinel tidak ditemukan (exit code $status)."
    tail -n 100 "$DEBUG" 2>/dev/null || true
    exit 1
  fi
done

if grep -Fq "MSM_OS_X86_64_PMM_FAIL" "$LOG" ||
   grep -Fq "MSM_OS_X86_64_MEMORY_MAP_FAIL" "$LOG"; then
  echo "[GAGAL] Kernel melaporkan kegagalan subsistem."
  exit 1
fi

if [ "$status" -ne 33 ]; then
  echo "[GAGAL] Sentinel tercapai, tetapi debug-exit mengembalikan kode $status; diharapkan 33."
  tail -n 100 "$DEBUG" 2>/dev/null || true
  exit 1
fi

echo "[LULUS] Kernel MSM OS x86-64 mencapai sentinel memory map, PMM, dan debug-exit QEMU."
