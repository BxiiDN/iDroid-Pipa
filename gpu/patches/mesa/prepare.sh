#!/bin/bash
# SPDX-License-Identifier: MIT
# (MIT, as the Mesa files it changes: the code it puts into them is under their license.)
#
# Turnip on the Adreno 6xx without 8-bit storage access (the a650 of the Snapdragon 865/870,
# Xiaomi Pad 6): VK_KHR_8bit_storage, emulated. Mesa gives storageBuffer8BitAccess only where
# the hardware loads and stores single bytes of a storage buffer (fd_dev_info's storage_8bit,
# the a7xx), and metal2vulkan's floor needs it, so the a650 was refused and macOS drew on the
# CPU. Here the feature is reported on every Adreno, and where the hardware has no such access
# tu_lower_nir turns each SSBO access that ir3 would make 8 bits wide into 32-bit ones before
# the descriptors are chosen: a load reads the aligned word and shifts the byte out, a store
# becomes two 32-bit atomics on that word (AND with the byte's bits cleared, then OR with the
# byte), which change no other byte of it, so neighbours written by other invocations are
# kept. Accesses of 16 bits and more go to the hardware as before. The descriptors stay as
# Mesa lays them out (no 8-bit one: storage_8bit itself is unchanged).
#
# A prepare step (scripts/gpu-sources.sh): run in the Mesa working copy at the pinned commit,
# it fails where a line it looks for is not there, rather than building a Turnip without it.
set -euo pipefail
python3 - <<'PY'
import re, sys

def edit(path, fn):
    with open(path, encoding="utf-8") as f:
        s = f.read()
    t = fn(s)
    if t == s:
        sys.exit(f"prepare.sh: {path}: nothing changed")
    with open(path, "w", encoding="utf-8") as f:
        f.write(t)

def once(s, pattern, repl, path):
    t, n = re.subn(pattern, repl, s, count=1, flags=re.M)
    if n != 1:
        sys.exit(f"prepare.sh: {path}: not found: {pattern}")
    return t

DEV = "src/freedreno/vulkan/tu_device.cc"
def device(s):
    s = once(s, r"(\.KHR_8bit_storage\s*=\s*)device->info->props\.storage_8bit,",
             r"\1true, /* emulated without storage_8bit (tu_lower_nir) */", DEV)
    s = once(s, r"(features->storageBuffer8BitAccess\s*=\s*)pdevice->info->props\.storage_8bit;",
             r"\1true; /* emulated without storage_8bit */", DEV)
    s = once(s, r"(features->uniformAndStorageBuffer8BitAccess\s*=\s*)pdevice->info->props\.storage_8bit;",
             r"\1true; /* UBOs: 32-bit loads (ir3_mem_access_size_align) */", DEV)
    return s
edit(DEV, device)

SH = "src/freedreno/vulkan/tu_shader.cc"
CALLBACK = r'''/* Emulated 8-bit storage (prepare.sh of iDroid-Pipa's gpu/patches/mesa): where the
 * hardware has no 8-bit SSBO access (storage_8bit), an access ir3 would make 8 bits wide is
 * made of 32-bit ones instead: whole words where it covers them, else one word, which
 * nir_lower_mem_access_bit_sizes loads aligned down and shifts, or stores as a pair of
 * 32-bit atomics (may_lower_unaligned_stores_to_atomics). Wider accesses are ir3's own.
 */
static nir_mem_access_size_align
tu_emulated_8bit_ssbo_size_align(nir_intrinsic_op intrin, uint8_t bytes,
                                 uint8_t bit_size, uint32_t align,
                                 uint32_t align_offset, bool offset_is_const,
                                 enum gl_access_qualifier access,
                                 const void *cb_data)
{
   nir_mem_access_size_align r =
      ir3_mem_access_size_align(intrin, bytes, bit_size, align, align_offset,
                                offset_is_const, access, cb_data);
   if (r.bit_size != 8)
      return r;

   const uint32_t combined = nir_combined_align(align, align_offset);
   nir_mem_access_size_align words = {};
   words.bit_size = 32;
   words.align = 4;
   words.shift = nir_mem_access_shift_method_scalar;
   words.num_components =
      (bytes >= 4 && combined >= 4) ? MIN2(bytes / 4, 4) : 1;
   return words;
}

'''
PASS = r'''
   if (!dev->physical_device->info->props.storage_8bit) {
      /* VK_KHR_8bit_storage without 8-bit SSBO access: 32-bit accesses
       * (tu_emulated_8bit_ssbo_size_align), before the SSBO descriptors are
       * chosen for the access sizes (tu_nir_lower_ssbo_descriptor).
       */
      nir_lower_mem_access_bit_sizes_options ssbo_options = {};
      ssbo_options.callback = tu_emulated_8bit_ssbo_size_align;
      ssbo_options.modes = nir_var_mem_ssbo;
      ssbo_options.may_lower_unaligned_stores_to_atomics = true;
      NIR_PASS(_, nir, nir_lower_mem_access_bit_sizes, &ssbo_options);
   }
'''
def shader(s):
    # The callback, before the function that runs it (tu_lower_nir and its return type's line).
    at = s.find("\ntu_lower_nir(struct tu_device *dev,")
    if at < 0:
        sys.exit(f"prepare.sh: {SH}: no tu_lower_nir")
    line = s.rfind("\n", 0, at) + 1
    s = s[:line] + CALLBACK + s[line:]
    # The pass, after the push-constant and UBO sizes are lowered and before ir3_nir_lower_io.
    s = once(s, r"(   NIR_PASS\(_, nir, nir_lower_mem_access_bit_sizes, &options\);\n   \}\n)(\n   ir3_nir_lower_io\(nir\);)",
             lambda m: m.group(1) + PASS + m.group(2), SH)
    return s
edit(SH, shader)
PY
