#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# isa_compat's software M1 instructions against the real ones, under qemu-user: each line of
# m1-baseline.s runs natively (-cpu max) and, on a core without them (-cpu cortex-a76),
# trapped and emulated; the registers and memory after must agree. Needs llvm-mc,
# aarch64-linux-gnu-g++ and qemu-aarch64 (Debian/Ubuntu: llvm, g++-aarch64-linux-gnu, qemu-user).
# qemu's own LDAPUR/STLUR take a negative offset as positive: those lines are left out of the
# comparison (the emulation adds the offset signed, as the architecture says).
set -eu
cd "$(dirname "$0")"
O=${TMPDIR:-/tmp}/isa-test
mkdir -p "$O"
llvm-mc -triple=aarch64 -mattr=+v8.5a,+sha3,+fp16fml,+complxnum,+fullfp16,+rcpc-immo,+flagm,+altnzcv,+fptoint,+sb,+dit \
  -show-encoding m1-baseline.s | grep encoding |
  sed -E 's/^\s*(.*)\s*\/\/ encoding: \[0x(..),0x(..),0x(..),0x(..)\]/{0x\5\4\3\2u, "\1"},/' | sed 's/\t/ /g' > "$O/m1-baseline.inc"
aarch64-linux-gnu-g++ -w -std=c++20 -O1 -static -march=armv8.2-a+fp16 -I ../../kernel -I "$O" \
  m1_baseline_test.cpp ../../kernel/isa_compat.cpp -o "$O/t"
qemu-aarch64 -cpu max "$O/t" > "$O/native.txt"
qemu-aarch64 -cpu cortex-a76 "$O/t" > "$O/emulated.txt"
clean() { grep -v -E '#-[0-9]+\]' "$1" | sed 's/ fpsr=[0-9a-f]*//; s/ \[emulated\]//'; }
n=$(grep -c emulated "$O/emulated.txt" || true)
if diff <(clean "$O/native.txt") <(clean "$O/emulated.txt"); then
  echo "isa: $n instructions emulated, all as the hardware does them"
else
  echo "isa: the emulation differs (above)"; exit 1
fi
