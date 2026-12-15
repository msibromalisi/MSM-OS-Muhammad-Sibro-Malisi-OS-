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
  -no-shutdown \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -d guest_errors,cpu_reset \
  -D "$DEBUG"
status=$?
set -e

cat "$LOG" 2>/dev/null || true
if [ "$status" -ne 33 ]; then
  echo "[GAGAL] QEMU exit code $status; diharapkan 33 dari isa-debug-exit."
  tail -n 100 "$DEBUG" 2>/dev/null || true
  exit 1
fi

if ! grep -Fq "MSM_OS_X86_64_BOOT_OK" "$LOG"; then
  echo "[GAGAL] Sentinel kernel tidak ditemukan pada serial log aktual."
  exit 1
fi

echo "[LULUS] Kernel MSM OS x86-64 mencapai sentinel boot pada QEMU."
