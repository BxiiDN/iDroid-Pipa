// SPDX-License-Identifier: GPL-3.0-or-later

#include "isa_compat.h"

#include <asm/sigcontext.h>
#include <sys/auxv.h>
#include <sys/random.h>
#include <sys/uio.h>
#include <unistd.h>

#include <sys/mman.h>

#include <array>
#include <atomic>
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "loader.h"
#include "log.h"
#include "vm.h"

namespace idroid { extern char g_exe_path[1024]; }

namespace idroid::isa_compat {
namespace {

bool g_jscvt, g_address_pac, g_generic_pac, g_rcpc, g_sha3;
std::array<uint64_t, 2> g_generic_key;

fpsimd_context* fp_context(mcontext_t& m) {
  auto* p = m.__reserved;
  auto* end = p + sizeof m.__reserved;
  while (static_cast<size_t>(end - p) >= sizeof(_aarch64_ctx)) {
    auto* header = reinterpret_cast<_aarch64_ctx*>(p);
    if (header->size < sizeof *header || (header->size & 15) || header->size > end - p)
      break;
    if (header->magic == FPSIMD_MAGIC && header->size == sizeof(fpsimd_context))
      return reinterpret_cast<fpsimd_context*>(p);
    p += header->size;
  }
  return nullptr;
}

// FJCVTZS truncates toward zero modulo 2^32. The Z flag records whether the
// signed conversion was exact, with negative zero treated as inexact.
bool jscvt(mcontext_t& m, uint32_t insn) {
  auto* fp = fp_context(m);
  if (!fp || (fp->fpcr & 3)) return false;  // Alternate FP modes (AH/FIZ).
  const uint64_t bits = fp->vregs[(insn >> 5) & 31];
  const unsigned exponent = (bits >> 52) & 0x7ff;
  const uint64_t fraction = bits & ((1ull << 52) - 1);
  const bool negative = bits >> 63;
  constexpr uint32_t kInvalid = 1u, kInexact = 1u << 4, kInputDenormal = 1u << 7;
  uint32_t result = 0, exception = 0;
  bool exact = bits == 0;

  if (exponent == 0x7ff) {
    exception = kInvalid;
  } else if (exponent < 1023) {
    if (exponent || fraction)
      exception = exponent == 0 && (fp->fpcr & (1u << 24)) ? kInputDenormal : kInexact;
  } else {
    const unsigned shift = exponent - 1023;
    const uint64_t significand = (1ull << 52) | fraction;
    uint64_t magnitude = 0;
    bool integral = true;
    if (shift < 52) {
      const unsigned right = 52 - shift;
      magnitude = significand >> right;
      integral = (significand & ((1ull << right) - 1)) == 0;
    } else if (shift < 84) {
      magnitude = significand << (shift - 52);
    }
    result = static_cast<uint32_t>(negative ? 0 - magnitude : magnitude);
    const bool in_range = shift <= 31 && magnitude <= (negative ? 0x80000000ull : 0x7fffffffull);
    exception = !in_range ? kInvalid : !integral ? kInexact : 0;
    exact = exception == 0;
  }
  if (fp->fpcr & (exception << 8)) return false;  // Trapping FP exceptions.
  fp->fpsr |= exception;
  if ((insn & 31) != 31) m.regs[insn & 31] = result;
  m.pstate = (m.pstate & ~0xf0000000ull) | (exact ? 1ull << 30 : 0);
  m.pc += 4;
  return true;
}

// Software PACGA yields a keyed 32-bit code in the upper half of the result.
// Keep the key across guest forks so related processes compute the same code.
uint64_t generic_code(uint64_t pointer, uint64_t modifier) {
  const auto [k0, k1] = g_generic_key;
  uint64_t v0 = 0x736f6d6570736575ull ^ k0;
  uint64_t v1 = 0x646f72616e646f6dull ^ k1;
  uint64_t v2 = 0x6c7967656e657261ull ^ k0;
  uint64_t v3 = 0x7465646279746573ull ^ k1;
  // SipHash-2-4 over the two 64-bit operands.
  const auto round = [&] {
    v0 += v1;
    v1 = std::rotl(v1, 13) ^ v0;
    v0 = std::rotl(v0, 32);
    v2 += v3;
    v3 = std::rotl(v3, 16) ^ v2;
    v0 += v3;
    v3 = std::rotl(v3, 21) ^ v0;
    v2 += v1;
    v1 = std::rotl(v1, 17) ^ v2;
    v2 = std::rotl(v2, 32);
  };
  for (const uint64_t word : {pointer, modifier, uint64_t{16} << 56}) {
    v3 ^= word;
    round();
    round();
    v0 ^= word;
  }
  v2 ^= 0xff;
  for (unsigned i = 0; i < 4; ++i) round();
  return (v0 ^ v1 ^ v2 ^ v3) & 0xffffffff00000000ull;
}

// The cache already contains unsigned addresses and ikernel disables guest
// address-authentication keys on hosts that implement them. The shared cache's
// authenticated branches, PAC/AUT, XPACD and most LDRAA are rewritten to plain forms when
// it is prepared, and XPACI and the stubs' BRAA where fwprep ran on a host without PAuth
// (tools/fwprep/cache.go: rewriteCode); what reaches here is the LDRAA whose offset no LDR
// takes, corecrypto, and code outside the cache (dyld, the programs).
bool address_pac(mcontext_t& m, uint32_t insn) {
  const uint32_t op = insn & 0xffffe000u;
  const uint32_t unary = insn & 0xffffffe0u;
  if (op == 0xdac10000u || (op == 0xdac12000u && ((insn >> 5) & 31) == 31) ||
      unary == 0xdac143e0u || unary == 0xdac147e0u) {
    m.pc += 4;  // PAC/AUT, their zero-modifier variants, and XPAC.
    return true;
  }

  const uint32_t branch = insn & 0xffdff800u;
  const bool reg_branch = branch == 0xd71f0800u ||
      (branch == 0xd61f0800u && (insn & 31) == 31);
  const bool ret = insn == 0xd65f0bffu || insn == 0xd65f0fffu;
  if (reg_branch || ret) {
    const unsigned reg = ret ? 30 : (insn >> 5) & 31;
    if (reg == 31) return false;
    const uint64_t target = m.regs[reg];
    if ((target & 3) || !vm::range_in_guest(target, 4)) return false;
    if (!ret && (insn & (1u << 21))) m.regs[30] = m.pc + 4;
    m.pc = target;
    return true;
  }

  if ((insn & 0xff200400u) != 0xf8200400u) return false;  // LDRAA/LDRAB.
  const unsigned rn = (insn >> 5) & 31;
  const unsigned rt = insn & 31;
  const bool write_back = insn & (1u << 11);
  if (write_back && rn == rt && rn != 31) return false;
  if (rn == 31 && (m.sp & 15)) return false;
  const int imm = static_cast<int>((insn >> 12) & 0x1ff) - static_cast<int>((insn >> 13) & 0x200);
  const uint64_t addr = (rn == 31 ? m.sp : m.regs[rn]) + imm * 8;
  uint64_t value;
  if (!vm::range_in_guest(addr, sizeof value)) return false;
  iovec local{&value, sizeof value};
  iovec remote{reinterpret_cast<void*>(addr), sizeof value};
  // A bad guest operand should fail without faulting in the host signal handler.
  const int saved_errno = errno;
  const auto bytes = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
  errno = saved_errno;
  if (bytes != sizeof value) return false;
  if (rt != 31) m.regs[rt] = value;
  if (write_back) {
    if (rn == 31) m.sp = addr;
    else m.regs[rn] = addr;
  }
  m.pc += 4;
  return true;
}

// LDAPR{B,H}: a load-acquire, done as LDAR's stronger one. The shared cache's are LDAR
// already where fwprep ran on a host without RCpc (tools/fwprep/cache.go); this is for the
// rest (corecrypto, dyld, the programs).
bool ldapr(mcontext_t& m, uint32_t insn) {
  const unsigned size = 1u << (insn >> 30);
  const unsigned rn = (insn >> 5) & 31;
  const unsigned rt = insn & 31;
  const uint64_t addr = rn == 31 ? m.sp : m.regs[rn];
  // What the hardware would fault on faults here too: unaligned, or not readable (looked at
  // without touching it, so as not to fault in the signal handler).
  if ((addr & (size - 1)) || !vm::range_in_guest(addr, size)) return false;
  uint64_t probe;
  iovec local{&probe, size};
  iovec remote{reinterpret_cast<void*>(addr), size};
  const int saved_errno = errno;
  const auto bytes = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
  errno = saved_errno;
  if (bytes != static_cast<ssize_t>(size)) return false;
  uint64_t value;
  switch (size) {
    case 1: value = __atomic_load_n(reinterpret_cast<uint8_t*>(addr), __ATOMIC_ACQUIRE); break;
    case 2: value = __atomic_load_n(reinterpret_cast<uint16_t*>(addr), __ATOMIC_ACQUIRE); break;
    case 4: value = __atomic_load_n(reinterpret_cast<uint32_t*>(addr), __ATOMIC_ACQUIRE); break;
    default: value = __atomic_load_n(reinterpret_cast<uint64_t*>(addr), __ATOMIC_ACQUIRE); break;
  }
  if (rt != 31) m.regs[rt] = value;
  m.pc += 4;
  return true;
}


// ---- What macOS's code takes for granted on an Apple M1 (its compiler's baseline) and an
// Armv8.2 core such as the Cortex-A77/A55 of the Snapdragon 865/870 does not have: done here,
// where the host lacks the feature (its HWCAP), one instruction a trap. The commpage and
// sysctl say what the host has, so code that asks first takes its own path; these are for
// code compiled to use them without asking. ----

bool g_ilrcpc, g_flagm, g_flagm2, g_sb, g_dit, g_frint, g_fhm, g_fcma;
thread_local uint64_t t_dit;  // PSTATE.DIT as the guest set it (nothing to do on the host)

uint32_t nzcv(const mcontext_t& m) { return static_cast<uint32_t>(m.pstate >> 28) & 15; }
void set_nzcv(mcontext_t& m, uint32_t f) {
  m.pstate = (m.pstate & ~0xf0000000ull) | (static_cast<uint64_t>(f & 15) << 28);
}

// Guest memory the hardware would fault on faults here too: not readable or writable as a
// whole is refused (the caller then reports the illegal instruction).
bool guest_bytes(uint64_t addr, size_t n) { return vm::range_in_guest(addr, n); }

// LDAPUR{,B,H,SB,SH,SW} and STLUR{,B,H} (RCpc2): LDAPR and STLR with a 9-bit signed offset.
bool rcpc2(mcontext_t& m, uint32_t insn) {
  const unsigned size = insn >> 30, opc = (insn >> 22) & 3;
  const unsigned rn = (insn >> 5) & 31, rt = insn & 31;
  if ((size == 3 && opc >= 2) || (size == 2 && opc == 3)) return false;
  const int64_t imm = static_cast<int64_t>(static_cast<int32_t>(insn << 11) >> 23);
  const uint64_t addr = (rn == 31 ? m.sp : m.regs[rn]) + imm;
  const unsigned bytes = 1u << size;
  if (!guest_bytes(addr, bytes)) return false;
  void* at = reinterpret_cast<void*>(addr);
  const bool aligned = (addr & (bytes - 1)) == 0;
  if (opc == 0) {  // STLUR: a store-release
    const uint64_t v = rt == 31 ? 0 : m.regs[rt];
    if (aligned) {
      switch (bytes) {
        case 1: __atomic_store_n(static_cast<uint8_t*>(at), static_cast<uint8_t>(v), __ATOMIC_RELEASE); break;
        case 2: __atomic_store_n(static_cast<uint16_t*>(at), static_cast<uint16_t>(v), __ATOMIC_RELEASE); break;
        case 4: __atomic_store_n(static_cast<uint32_t*>(at), static_cast<uint32_t>(v), __ATOMIC_RELEASE); break;
        default: __atomic_store_n(static_cast<uint64_t*>(at), v, __ATOMIC_RELEASE); break;
      }
    } else {  // LSE2 lets an M1 do this unaligned: a fence, then the bytes
      __atomic_thread_fence(__ATOMIC_RELEASE);
      memcpy(at, &v, bytes);
    }
    m.pc += 4;
    return true;
  }
  uint64_t v = 0;
  if (aligned) {
    switch (bytes) {
      case 1: v = __atomic_load_n(static_cast<uint8_t*>(at), __ATOMIC_ACQUIRE); break;
      case 2: v = __atomic_load_n(static_cast<uint16_t*>(at), __ATOMIC_ACQUIRE); break;
      case 4: v = __atomic_load_n(static_cast<uint32_t*>(at), __ATOMIC_ACQUIRE); break;
      default: v = __atomic_load_n(static_cast<uint64_t*>(at), __ATOMIC_ACQUIRE); break;
    }
  } else {
    memcpy(&v, at, bytes);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
  }
  if (opc >= 2) {  // sign-extended: to 64 bits (opc 2) or 32 (opc 3)
    const unsigned shift = 64 - 8 * bytes;
    v = static_cast<uint64_t>(static_cast<int64_t>(v << shift) >> shift);
    if (opc == 3) v &= 0xffffffffull;
  }
  if (rt != 31) m.regs[rt] = v;
  m.pc += 4;
  return true;
}

// CFINV, RMIF, SETF8/16 (FlagM) and AXFLAG, XAFLAG (FlagM2).
bool flags(mcontext_t& m, uint32_t insn) {
  uint32_t f = nzcv(m);
  const bool n = f & 8, z = f & 4, c = f & 2, v = f & 1;
  if (g_flagm && insn == 0xd500401fu) {  // CFINV
    set_nzcv(m, f ^ 2);
  } else if (g_flagm2 && insn == 0xd500405fu) {  // AXFLAG
    set_nzcv(m, ((z || v) ? 4 : 0) | ((c && !v) ? 2 : 0));
  } else if (g_flagm2 && insn == 0xd500403fu) {  // XAFLAG
    set_nzcv(m, ((!c && !z) ? 8 : 0) | ((z && c) ? 4 : 0) | ((c || z) ? 2 : 0) | ((!c && z) ? 1 : 0));
  } else if (g_flagm && (insn & 0xffe07c10u) == 0xba000400u) {  // RMIF Xn, #shift, #mask
    const unsigned rn = (insn >> 5) & 31, shift = (insn >> 15) & 63, mask = insn & 15;
    const uint64_t x = rn == 31 ? 0 : m.regs[rn];
    const uint32_t bits = static_cast<uint32_t>(std::rotr(x, static_cast<int>(shift))) & 15;
    set_nzcv(m, (f & ~mask) | (bits & mask));
  } else if (g_flagm && (insn & 0xffffbc1fu) == 0x3a00080du) {  // SETF8 / SETF16 Wn
    const unsigned rn = (insn >> 5) & 31, msb = (insn & (1u << 14)) ? 15 : 7;
    const uint64_t w = rn == 31 ? 0 : m.regs[rn];
    const bool top = (w >> msb) & 1, above = (w >> (msb + 1)) & 1;
    const bool zero = (w & ((2ull << msb) - 1)) == 0;
    set_nzcv(m, (top ? 8 : 0) | (zero ? 4 : 0) | (c ? 2 : 0) | ((above != top) ? 1 : 0));
  } else {
    return false;
  }
  (void)n;
  m.pc += 4;
  return true;
}

// SB (a speculation barrier: ordering enough), and PSTATE.DIT (data-independent timing,
// which the host's own instructions have anyway): MSR DIT, #imm; MSR DIT, Xt; MRS Xt, DIT.
bool barriers(mcontext_t& m, uint32_t insn) {
  if (g_sb && insn == 0xd50330ffu) {
    asm volatile("dsb sy; isb" ::: "memory");
  } else if (g_dit && (insn & 0xfffff0ffu) == 0xd503405fu) {
    t_dit = ((insn >> 8) & 1) << 24;
  } else if (g_dit && (insn & 0xffffffe0u) == 0xd51b42a0u) {
    const unsigned rt = insn & 31;
    t_dit = (rt == 31 ? 0 : m.regs[rt]) & (1ull << 24);
  } else if (g_dit && (insn & 0xffffffe0u) == 0xd53b42a0u) {
    const unsigned rt = insn & 31;
    if (rt != 31) m.regs[rt] = t_dit;
  } else {
    return false;
  }
  m.pc += 4;
  return true;
}

// EOR3, BCAX, RAX1, XAR (SHA3): bitwise, on the 128-bit registers.
bool sha3(mcontext_t& m, uint32_t insn) {
  auto* fp = fp_context(m);
  if (!fp) return false;
  const unsigned rd = insn & 31, rn = (insn >> 5) & 31, rm = (insn >> 16) & 31, ra = (insn >> 10) & 31;
  const __uint128_t vn = fp->vregs[rn], vm = fp->vregs[rm];
  __uint128_t r;
  if ((insn & 0xffe08000u) == 0xce000000u) {
    r = vn ^ vm ^ fp->vregs[ra];  // EOR3
  } else if ((insn & 0xffe08000u) == 0xce200000u) {
    r = vn ^ (vm & ~fp->vregs[ra]);  // BCAX
  } else if ((insn & 0xffe0fc00u) == 0xce608c00u) {  // RAX1
    const uint64_t lo = static_cast<uint64_t>(vn) ^ std::rotl(static_cast<uint64_t>(vm), 1);
    const uint64_t hi = static_cast<uint64_t>(vn >> 64) ^ std::rotl(static_cast<uint64_t>(vm >> 64), 1);
    r = (static_cast<__uint128_t>(hi) << 64) | lo;
  } else if ((insn & 0xffe00000u) == 0xce800000u) {  // XAR #imm6
    const int k = static_cast<int>((insn >> 10) & 63);
    const __uint128_t x = vn ^ vm;
    const uint64_t lo = std::rotr(static_cast<uint64_t>(x), k), hi = std::rotr(static_cast<uint64_t>(x >> 64), k);
    r = (static_cast<__uint128_t>(hi) << 64) | lo;
  } else {
    return false;
  }
  fp->vregs[rd] = r;
  m.pc += 4;
  return true;
}

// FPCR's rounding mode (RMode, bits 23:22): 0 to nearest, 1 up, 2 down, 3 toward zero.
template <typename F>
F round_as(F x, unsigned mode) {
  switch (mode) {
    case 1: return __builtin_ceil(x);
    case 2: return __builtin_floor(x);
    case 3: return __builtin_trunc(x);
    default: return __builtin_roundeven(x);
  }
}

constexpr uint32_t kIoc = 1u, kIxc = 1u << 4;

// FRINT32Z/X, FRINT64Z/X (FRINTTS): to an integral value that fits a 32- or 64-bit integer,
// else the most negative such integer, as floating point.
template <typename F>
F frint_bounded(F x, unsigned mode, unsigned intbits, uint32_t& exc) {
  if (__builtin_isnan(x) || __builtin_isinf(x)) {
    exc |= kIoc;
    return -__builtin_ldexp(F(1), static_cast<int>(intbits - 1));
  }
  const F r = round_as(x, mode);
  const F lim = __builtin_ldexp(F(1), static_cast<int>(intbits - 1));
  if (r >= lim || r < -lim) {
    exc |= kIoc;
    return -lim;
  }
  if (r != x) exc |= kIxc;
  return r;
}

bool frint(mcontext_t& m, uint32_t insn) {
  auto* fp = fp_context(m);
  if (!fp) return false;
  const unsigned rd = insn & 31, rn = (insn >> 5) & 31;
  uint32_t exc = 0;
  const unsigned fpcr_mode = (fp->fpcr >> 22) & 3;
  if ((insn & 0xffbe7c00u) == 0x1e284000u) {  // scalar: ftype (22), op (16:15)
    const unsigned op = (insn >> 15) & 3;      // 0 32Z, 1 32X, 2 64Z, 3 64X
    const unsigned intbits = op >= 2 ? 64 : 32, mode = (op & 1) ? fpcr_mode : 3;
    __uint128_t out = 0;
    if (insn & (1u << 22)) {
      double x;
      memcpy(&x, &fp->vregs[rn], 8);
      const double r = frint_bounded(x, mode, intbits, exc);
      memcpy(&out, &r, 8);
    } else {
      float x;
      memcpy(&x, &fp->vregs[rn], 4);
      const float r = frint_bounded(x, mode, intbits, exc);
      memcpy(&out, &r, 4);
    }
    fp->vregs[rd] = out;
  } else if ((insn & 0x9fbfec00u) == 0x0e21e800u) {  // vector: Q (30), U (29), sz (22), 64 (12)
    const bool q = insn & (1u << 30), x_form = insn & (1u << 29), dbl = insn & (1u << 22);
    const unsigned intbits = (insn & (1u << 12)) ? 64 : 32, mode = x_form ? fpcr_mode : 3;
    if (dbl && !q) return false;
    __uint128_t v = fp->vregs[rn], out = 0;
    const unsigned lanes = (dbl ? 2 : 4) >> (q ? 0 : 1);
    for (unsigned i = 0; i < lanes; ++i) {
      if (dbl) {
        double x;
        memcpy(&x, reinterpret_cast<uint8_t*>(&v) + 8 * i, 8);
        const double r = frint_bounded(x, mode, intbits, exc);
        memcpy(reinterpret_cast<uint8_t*>(&out) + 8 * i, &r, 8);
      } else {
        float x;
        memcpy(&x, reinterpret_cast<uint8_t*>(&v) + 4 * i, 4);
        const float r = frint_bounded(x, mode, intbits, exc);
        memcpy(reinterpret_cast<uint8_t*>(&out) + 4 * i, &r, 4);
      }
    }
    fp->vregs[rd] = out;
  } else {
    return false;
  }
  fp->fpsr |= exc;
  m.pc += 4;
  return true;
}

using half = _Float16;

half lane_h(const __uint128_t& v, unsigned i) {
  half h;
  memcpy(&h, reinterpret_cast<const uint8_t*>(&v) + 2 * i, 2);
  return h;
}

// FMLAL, FMLAL2, FMLSL, FMLSL2 (FHM), vector and by element: half-precision products,
// widened, added to single-precision lanes. The product of two halves is exact in single
// precision, so the one rounding is the sum's, as the fused instruction's.
bool fhm(mcontext_t& m, uint32_t insn) {
  auto* fp = fp_context(m);
  if (!fp) return false;
  const unsigned rd = insn & 31, rn = (insn >> 5) & 31;
  const bool q = insn & (1u << 30);
  bool upper, subtract, by_element = false;
  unsigned rm, index = 0;
  if ((insn & 0xbf60fc00u) == 0x0e20ec00u) {  // FMLAL / FMLSL (vector): S (23) subtracts
    upper = false;
    subtract = insn & (1u << 23);
    rm = (insn >> 16) & 31;
  } else if ((insn & 0xbf60fc00u) == 0x2e20cc00u) {  // FMLAL2 / FMLSL2 (vector)
    upper = true;
    subtract = insn & (1u << 23);
    rm = (insn >> 16) & 31;
  } else if ((insn & 0x9fc03400u) == 0x0f800000u) {  // by element: U (29) and bit 15 the 2 forms, 14 subtracts
    by_element = true;
    upper = insn & (1u << 29);
    subtract = insn & (1u << 14);
    if (upper ? !(insn & (1u << 15)) : (insn & (1u << 15))) return false;
    rm = (insn >> 16) & 15;
    index = (((insn >> 11) & 1) << 2) | (((insn >> 21) & 1) << 1) | ((insn >> 20) & 1);
  } else {
    return false;
  }
  const unsigned lanes = q ? 4 : 2;
  const __uint128_t vn = fp->vregs[rn], vm = fp->vregs[rm];
  __uint128_t acc = fp->vregs[rd];
  for (unsigned i = 0; i < lanes; ++i) {
    const unsigned e = upper ? lanes + i : i;
    float a;
    memcpy(&a, reinterpret_cast<uint8_t*>(&acc) + 4 * i, 4);
    float x = static_cast<float>(lane_h(vn, e));
    const float y = static_cast<float>(lane_h(vm, by_element ? index : e));
    if (subtract) x = -x;
    a = __builtin_fmaf(x, y, a);
    memcpy(reinterpret_cast<uint8_t*>(&acc) + 4 * i, &a, 4);
  }
  if (!q) acc &= ~__uint128_t(0) >> 64;
  fp->vregs[rd] = acc;
  m.pc += 4;
  return true;
}

// FCMLA (vector, by element) and FCADD (FCMA): complex numbers as (real, imaginary) lane
// pairs, in halves, singles or doubles.
template <typename F>
void complex_op(__uint128_t& d, const __uint128_t& n, const __uint128_t& mvec, unsigned lanes, bool add,
                unsigned rot, int element_pair) {
  auto get = [](const __uint128_t& v, unsigned i) {
    F x;
    memcpy(&x, reinterpret_cast<const uint8_t*>(&v) + sizeof(F) * i, sizeof(F));
    return x;
  };
  auto put = [](__uint128_t& v, unsigned i, F x) { memcpy(reinterpret_cast<uint8_t*>(&v) + sizeof(F) * i, &x, sizeof(F)); };
  __uint128_t out = d;
  for (unsigned p = 0; p < lanes / 2; ++p) {
    const unsigned re = 2 * p, im = re + 1;
    const unsigned mre = element_pair >= 0 ? 2 * element_pair : re, mim = mre + 1;
    const F nre = get(n, re), nim = get(n, im), m_re = get(mvec, mre), m_im = get(mvec, mim);
    if (add) {  // FCADD: rot 0 is 90 degrees, 1 is 270
      if (rot == 0) {
        put(out, re, static_cast<F>(nre - m_im));
        put(out, im, static_cast<F>(nim + m_re));
      } else {
        put(out, re, static_cast<F>(nre + m_im));
        put(out, im, static_cast<F>(nim - m_re));
      }
      continue;
    }
    F dre = get(d, re), dim = get(d, im);
    auto fma = [](F a, F b, F c) -> F {
      if constexpr (sizeof(F) == 8) return __builtin_fma(a, b, c);
      else if constexpr (sizeof(F) == 4) return __builtin_fmaf(a, b, c);
      else return static_cast<F>(__builtin_fma(static_cast<double>(a), static_cast<double>(b), static_cast<double>(c)));
    };
    switch (rot) {
      case 0: dre = fma(nre, m_re, dre); dim = fma(nre, m_im, dim); break;
      case 1: dre = fma(-nim, m_im, dre); dim = fma(nim, m_re, dim); break;
      case 2: dre = fma(-nre, m_re, dre); dim = fma(-nre, m_im, dim); break;
      default: dre = fma(nim, m_im, dre); dim = fma(-nim, m_re, dim); break;
    }
    put(out, re, dre);
    put(out, im, dim);
  }
  d = out;
}

bool fcma(mcontext_t& m, uint32_t insn) {
  auto* fp = fp_context(m);
  if (!fp) return false;
  const unsigned rd = insn & 31, rn = (insn >> 5) & 31, size = (insn >> 22) & 3;
  const bool q = insn & (1u << 30);
  bool add = false;
  unsigned rot, rm;
  int pair = -1;
  if ((insn & 0xbf20e400u) == 0x2e00c400u) {  // FCMLA (vector)
    rot = (insn >> 11) & 3;
    rm = (insn >> 16) & 31;
  } else if ((insn & 0xbf20ec00u) == 0x2e00e400u) {  // FCADD
    add = true;
    rot = (insn >> 12) & 1;
    rm = (insn >> 16) & 31;
  } else if ((insn & 0xbf009400u) == 0x2f001000u) {  // FCMLA (by element)
    rot = (insn >> 13) & 3;
    const unsigned h = (insn >> 11) & 1, l = (insn >> 21) & 1, mbit = (insn >> 20) & 1;
    if (size == 1) {
      pair = static_cast<int>((h << 1) | l);
      rm = (mbit << 4) | ((insn >> 16) & 15);
    } else if (size == 2) {
      if (l) return false;
      pair = static_cast<int>(h);
      rm = (mbit << 4) | ((insn >> 16) & 15);
    } else {
      return false;
    }
  } else {
    return false;
  }
  if (size == 0 || (size == 3 && (!q || pair >= 0))) return false;
  const unsigned esize = 1u << size;  // bytes: 2, 4, 8
  const unsigned lanes = (q ? 16 : 8) / esize;
  __uint128_t d = fp->vregs[rd];
  const __uint128_t n = fp->vregs[rn], mv = fp->vregs[rm];
  if (pair >= 0) {
    // By element, the index picks a pair within each 128-bit segment (one segment here).
    if (esize == 2) complex_op<half>(d, n, mv, lanes, false, rot, pair);
    else complex_op<float>(d, n, mv, lanes, false, rot, pair);
  } else if (esize == 2) {
    complex_op<half>(d, n, mv, lanes, add, rot, -1);
  } else if (esize == 4) {
    complex_op<float>(d, n, mv, lanes, add, rot, -1);
  } else {
    complex_op<double>(d, n, mv, lanes, add, rot, -1);
  }
  if (!q) d &= ~__uint128_t(0) >> 64;
  fp->vregs[rd] = d;
  m.pc += 4;
  return true;
}

// ---- sites rewritten after their first trap ------------------------------------------------
// Each emulated instruction is a SIGILL, some microseconds; the M1's acquire and release loads
// and stores at an offset (LDAPUR, STLUR: RCpc2) are compiled into atomics all over macOS, and
// on a core without them (the Cortex-A77 of a Snapdragon 870) the shared cache's hot ones trap
// thousands of times a second. After the first trap a site in the shared cache branches
// instead to three instructions of its own in a page near it, which do it with the core's own:
//   LDAPUR -> LDUR, DMB ISHLD, B back   (a load, then nothing later passes it: acquire)
//   STLUR  -> DMB ISH, STUR, B back     (nothing earlier passes the store: release)
// and a read of the physical counter (which Android does not let EL0 read) becomes a read of
// the virtual one in place, which counts the same ticks (as emulate() answers). corecrypto,
// which hashes its own code, is left alone. Every page here belongs to this process image:
// exec starts again (reset()).
constexpr uint32_t kDmbIshld = 0xD50339BFu, kDmbIsh = 0xD5033BBFu;
constexpr int kMaxTramps = 64;
struct Tramp { uint64_t base, used; };
Tramp g_tramps[kMaxTramps];
int g_ntramps;
bool g_patch_off;  // a page could not be made: trap as before
std::atomic_flag g_patch_lock = ATOMIC_FLAG_INIT;
uint64_t g_keep_lo, g_keep_hi;  // corecrypto's __TEXT
bool g_keep_read;
std::atomic<uint64_t> g_traps{0}, g_patched{0};
bool g_rewrite_pauth;  // --rewrite-pauth
bool g_plain_pacga;    // --plain-pacga (see set_plain_pacga)
uint64_t g_dyld_lo, g_dyld_hi;  // where this program's dyld is, for the log
std::atomic<uint64_t> g_plain_at_load{0};  // words the loader made plain (--plain-load)

bool encode_b(uint64_t from, uint64_t to, uint32_t* out) {
  const int64_t rel = static_cast<int64_t>(to - from) >> 2;
  if ((to - from) & 3 || rel < -(1LL << 25) || rel >= (1LL << 25)) return false;
  *out = 0x14000000u | (static_cast<uint32_t>(rel) & 0x03FFFFFFu);
  return true;
}

void read_keep() {
  g_keep_read = true;
  const uint64_t base = loader::g_cache.base;
  if (!base) return;
  uint32_t images[2];
  memcpy(images, reinterpret_cast<const void*>(base + 0x1c0), sizeof images);
  if (images[1] > 20000) return;
  for (uint32_t i = 0; i < images[1]; ++i) {
    struct { uint64_t address, mod_time, inode; uint32_t path_offset, pad; } info;
    memcpy(&info, reinterpret_cast<const void*>(base + images[0] + i * sizeof info), sizeof info);
    if (strcmp(reinterpret_cast<const char*>(base + info.path_offset), "/usr/lib/system/libcorecrypto.dylib")) continue;
    uint32_t mh[8];
    memcpy(mh, reinterpret_cast<const void*>(info.address), sizeof mh);
    if (mh[0] != 0xFEEDFACFu || mh[5] > (1u << 20)) return;
    const uint8_t* cmds = reinterpret_cast<const uint8_t*>(info.address + 32);
    for (uint32_t at = 0, k = 0; k < mh[4] && at + 8 <= mh[5]; ++k) {
      uint32_t cmd, len;
      memcpy(&cmd, cmds + at, 4);
      memcpy(&len, cmds + at + 4, 4);
      if (len < 8 || len > mh[5] - at) break;
      if (cmd == 0x19 && len >= 72 && !strncmp(reinterpret_cast<const char*>(cmds + at + 8), "__TEXT", 16)) {
        uint64_t vmsize;
        memcpy(&vmsize, cmds + at + 32, 8);
        g_keep_lo = info.address;
        g_keep_hi = info.address + vmsize;
        return;
      }
      at += len;
    }
    return;
  }
}

// Room for one site's 3 instructions within a B's reach of `site`, or 0.
uint64_t slot_near(uint64_t site) {
  constexpr uint64_t kReach = 0x07000000ull;  // 112 MiB, inside the B's 128
  for (int i = 0; i < g_ntramps; ++i) {
    Tramp& t = g_tramps[i];
    const uint64_t at = t.base + t.used;
    if (t.used + 12 <= vm::kPage && (at > site ? at - site : site - at) < kReach) {
      t.used += 12;
      return at;
    }
  }
  if (g_ntramps == kMaxTramps) return 0;
  const uint64_t page = loader::trampoline_near(site, site + 4, vm::kPage);
  if (!page) return 0;
  void* mem = mmap(reinterpret_cast<void*>(page), vm::kPage, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
  if (mem == MAP_FAILED) {
    g_patch_off = true;  // no executable page that can be written: no rewriting in this process
    return 0;
  }
  vm::mark(page, vm::kPage, true);
  g_tramps[g_ntramps++] = {page, 12};
  return page;
}

// One instruction for another in place, anywhere in the guest's code (the cache, dyld, the
// programs, the Metal bundle): for an instruction whose plain form does exactly what the
// software here does for it.
void patch_word(uint64_t site, uint32_t insn, uint32_t plain) {
  // Not in the shared cache's read-only ranges: exec keeps those mapped for the next program
  // unless one was written to, and then maps the whole cache again (and rewrites it), which on
  // every spawn after the first patch held the boot up at the logo. The cache's own are
  // rewritten by fwprep where they can be.
  if (!plain || !vm::range_in_guest(site, 4) || vm::in_ro_cache(site, 4)) return;
  while (g_patch_lock.test_and_set(std::memory_order_acquire)) {
  }
  do {
    if (!g_keep_read) read_keep();
    if (site >= g_keep_lo && site < g_keep_hi) break;
    uint32_t now;
    memcpy(&now, reinterpret_cast<const void*>(site), 4);
    if (now != insn) break;  // another thread was first
    if (vm::write_code(site, &plain, 4)) g_patched.fetch_add(1, std::memory_order_relaxed);
  } while (false);
  g_patch_lock.clear(std::memory_order_release);
}

// The plain form of a pointer-authentication instruction, or 0: with the address keys off
// (as ikernel has them, and as address_pac() does them in software) an authenticated branch
// is the plain branch, PAC/AUT/XPAC leave their register alone and LDRAA is a plain load.
// The same rewrite fwprep makes in the shared cache (tools/fwprep/cache.go: plainPauth), for
// the code it does not reach: dyld, the programs, and the Metal bundle, whose every return
// (RETAB) was a trap.
uint32_t plain_pauth(uint32_t w) {
  if (w == 0xD65F0BFFu || w == 0xD65F0FFFu) return 0xD65F03C0u;  // RETAA/RETAB -> RET
  const uint32_t branch = w & 0xFFDFF800u;
  if (branch == 0xD71F0800u || (branch == 0xD61F0800u && (w & 0x1F) == 0x1F))
    return 0xD61F0000u | (w & (1u << 21)) | (w & (0x1Fu << 5));  // BR/BLR Xn
  if ((w & 0xFFFFE000u) == 0xDAC10000u || ((w & 0xFFFFE000u) == 0xDAC12000u && ((w >> 5) & 0x1F) == 0x1F) ||
      (w & 0xFFFFFFE0u) == 0xDAC143E0u || (w & 0xFFFFFFE0u) == 0xDAC147E0u)
    return 0xD503201Fu;  // PAC*/AUT*/XPAC* -> NOP
  if ((w & 0xFF200400u) == 0xF8200400u) {  // LDRAA/LDRAB Xt, [Xn, #imm]{!}
    const uint32_t rn = (w >> 5) & 0x1F, rt = w & 0x1F;
    const int32_t off = (static_cast<int32_t>((w >> 12) & 0x1FF) - static_cast<int32_t>((w >> 13) & 0x200)) * 8;
    if (w & (1u << 11)) {  // pre-index, written back
      if (rn == rt || off < -256 || off > 255) return 0;
      return 0xF8400C00u | (static_cast<uint32_t>(off) & 0x1FF) << 12 | rn << 5 | rt;
    }
    if (off >= 0) return 0xF9400000u | static_cast<uint32_t>(off / 8) << 10 | rn << 5 | rt;
    if (off >= -256) return 0xF8400000u | (static_cast<uint32_t>(off) & 0x1FF) << 12 | rn << 5 | rt;
  }
  return 0;
}

void patch_site(uint64_t site, uint32_t insn) {
  const uint32_t op = insn & 0xffffffe0u;
  if (op == 0xd53be020u) {  // mrs xN, CNTPCT_EL0 -> mrs xN, CNTVCT_EL0 (in the shared region only)
    if (site >= vm::kSharedRegionBase && site < vm::kNestingStart) patch_word(site, insn, 0xd53be040u | (insn & 31u));
    return;
  }
  if (g_patch_off || site < vm::kSharedRegionBase || site >= vm::kNestingStart || vm::in_ro_cache(site, 4)) return;
  while (g_patch_lock.test_and_set(std::memory_order_acquire)) {
  }
  do {
    if (!g_keep_read) read_keep();
    if (site >= g_keep_lo && site < g_keep_hi) break;
    uint32_t now;
    memcpy(&now, reinterpret_cast<const void*>(site), 4);
    if (now != insn) break;  // another thread was first
    if ((insn & 0x3f200c00u) != 0x19000000u) break;
    const unsigned size = insn >> 30, opc = (insn >> 22) & 3;
    if ((size == 3 && opc >= 2) || (size == 2 && opc == 3)) break;
    const uint32_t plain = (insn & ~0x3f000000u) | 0x38000000u;  // LDUR/STUR, same fields
    const uint64_t slot = slot_near(site);
    if (!slot) break;
    uint32_t w[3], b_site;
    if (opc == 0) {
      w[0] = kDmbIsh;
      w[1] = plain;
    } else {
      w[0] = plain;
      w[1] = kDmbIshld;
    }
    if (!encode_b(slot + 8, site + 4, &w[2]) || !encode_b(site, slot, &b_site)) break;
    memcpy(reinterpret_cast<void*>(slot), w, sizeof w);
    __builtin___clear_cache(reinterpret_cast<char*>(slot), reinterpret_cast<char*>(slot + sizeof w));
    if (vm::write_code(site, &b_site, 4)) g_patched.fetch_add(1, std::memory_order_relaxed);
  } while (false);
  g_patch_lock.clear(std::memory_order_release);
}

// The sites that trap most (an approximate table: a race costs a count, never a crash), for
// the log: which instruction, where, how often.
constexpr int kHotSites = 256;
struct HotSite { std::atomic<uint64_t> pc; std::atomic<uint32_t> insn; std::atomic<uint64_t> hits; };
HotSite g_hot[kHotSites];

// A site that finds its 8 slots taken replaces the one of them counted least, and starts from
// that count plus one (the space-saving count): a site that traps often gets in however late
// it comes, where before the table filled with what ran first (dyld, at every start) and kept
// out the rest.
void note_site(uint64_t pc, uint32_t insn) {
  uint64_t h = (pc >> 2) * 0x9E3779B97F4A7C15ull;
  HotSite* least = nullptr;
  uint64_t least_hits = ~0ull;
  for (int probe = 0; probe < 8; ++probe) {
    HotSite& e = g_hot[(h >> 56 ^ h) % kHotSites];
    uint64_t cur = e.pc.load(std::memory_order_relaxed);
    if (cur == pc) {
      e.hits.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    if (cur == 0 && e.pc.compare_exchange_strong(cur, pc, std::memory_order_relaxed)) {
      e.insn.store(insn, std::memory_order_relaxed);
      e.hits.store(1, std::memory_order_relaxed);
      return;
    }
    const uint64_t hits = e.hits.load(std::memory_order_relaxed);
    if (hits < least_hits) {
      least_hits = hits;
      least = &e;
    }
    h += 0x632BE59BD9B4E019ull;
  }
  if (!least) return;
  least->pc.store(pc, std::memory_order_relaxed);
  least->insn.store(insn, std::memory_order_relaxed);
  least->hits.store(least_hits + 1, std::memory_order_relaxed);
}

// Reads guest memory without faulting here (process_vm_readv): false where nothing is mapped.
bool peek(uint64_t addr, void* to, size_t n) {
  iovec local{to, n};
  iovec remote{reinterpret_cast<void*>(addr), n};
  const int saved = errno;
  const bool ok = process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(n);
  errno = saved;
  return ok;
}

// The Mach-O image an address outside the cache is in, from its header (found by going back
// a page at a time, at most 64 MiB): the program itself, or a library's install name, or a
// bundle.
void image_of(uint64_t pc, char* out, size_t cap) {
  for (uint64_t at = pc & ~(vm::kPage - 1), steps = 0; steps < 4096 && at >= vm::kPage; at -= vm::kPage, ++steps) {
    uint32_t mh[8];
    if (!peek(at, mh, sizeof mh)) return;
    if (mh[0] != 0xFEEDFACFu) continue;
    const char* kind = mh[3] == 2 ? "the program" : mh[3] == 8 ? "a bundle" : mh[3] == 6 ? "a library" : mh[3] == 7 ? "dyld" : "an image";
    char name[200] = "";
    uint8_t cmds[8192];
    const uint32_t size = mh[5] < sizeof cmds ? mh[5] : sizeof cmds;
    if (mh[3] == 6 && peek(at + 32, cmds, size)) {
      for (uint32_t off = 0, k = 0; k < mh[4] && off + 8 <= size; ++k) {
        uint32_t cmd, len;
        memcpy(&cmd, cmds + off, 4);
        memcpy(&len, cmds + off + 4, 4);
        if (len < 8 || len > size - off) break;
        if (cmd == 0xD && len > 24) {  // LC_ID_DYLIB: the name's offset at +8
          uint32_t name_off;
          memcpy(&name_off, cmds + off + 8, 4);
          if (name_off < len) snprintf(name, sizeof name, " %.*s", static_cast<int>(len - name_off), cmds + off + name_off);
          break;
        }
        off += len;
      }
    }
    snprintf(out, cap, " (outside the cache: %s%s%s%s+%#llx)", kind, name, mh[3] == 2 ? " " : "",
             mh[3] == 2 ? g_exe_path : "", (unsigned long long)(pc - at));
    return;
  }
}

// The cache image `pc` is in and its offset (" (QuartzCore+0x1234)"), or where it is otherwise.
void name_site(uint64_t pc, char* out, size_t cap) {
  snprintf(out, cap, " (%s)", vm::in_ro_cache(pc, 4) ? "shared cache" : "outside the cache");
  if (pc >= g_dyld_lo && pc < g_dyld_hi) {
    snprintf(out, cap, " (dyld+%#llx)", (unsigned long long)(pc - g_dyld_lo));
    return;
  }
  if (!vm::in_ro_cache(pc, 4)) {
    // Outside the cache: the file the host maps there, from /proc/self/maps (log time only).
    if (FILE* f = fopen("/proc/self/maps", "re")) {
      char line[512];
      while (fgets(line, sizeof line, f)) {
        unsigned long long lo, hi, off;
        char perms[8];
        int path_at = 0;
        if (sscanf(line, "%llx-%llx %7s %llx %*s %*s %n", &lo, &hi, perms, &off, &path_at) < 4) continue;
        if (pc < lo || pc >= hi) continue;
        char* path = line + path_at;
        path[strcspn(path, "\n")] = 0;
        const char* name = strrchr(path, '/');
        snprintf(out, cap, " (outside the cache: %s+%#llx)", *path ? (name ? name + 1 : path) : "anonymous",
                 (unsigned long long)(pc - lo + off));
        if (!*path) image_of(pc, out, cap);
        break;
      }
      fclose(f);
    }
    return;
  }
  const uint64_t base = loader::g_cache.base;
  if (!base) return;
  uint32_t images[2];
  memcpy(images, reinterpret_cast<const void*>(base + 0x1c0), sizeof images);
  if (images[1] > 20000) return;
  uint64_t best = 0;
  uint32_t best_path = 0;
  for (uint32_t i = 0; i < images[1]; ++i) {
    struct { uint64_t address, mod_time, inode; uint32_t path_offset, pad; } info;
    memcpy(&info, reinterpret_cast<const void*>(base + images[0] + i * sizeof info), sizeof info);
    if (info.address <= pc && info.address > best) {
      best = info.address;
      best_path = info.path_offset;
    }
  }
  if (!best) return;
  const char* path = reinterpret_cast<const char*>(base + best_path);
  const char* name = strrchr(path, '/');
  snprintf(out, cap, " (%s+%#llx)", name ? name + 1 : path, (unsigned long long)(pc - best));
}

// Now and then: how many instructions this process did in software, how many sites were
// rewritten, and the sites that trapped most. Lines at 2^14, 2^16, ... traps.
void count_trap(uint64_t pc, uint32_t insn) {
  note_site(pc, insn);
  const uint64_t n = g_traps.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n >= (1u << 14) && (n & (n - 1)) == 0 && __builtin_ctzll(n) % 2 == 0) {
    const char* exe = strrchr(g_exe_path, '/');
    logf("ikernel: %llu instructions done in software so far, %llu sites rewritten to the core's own, "
         "%llu words made plain at load (%s)",
         (unsigned long long)n, (unsigned long long)g_patched.load(std::memory_order_relaxed),
         (unsigned long long)g_plain_at_load.load(std::memory_order_relaxed), exe ? exe + 1 : g_exe_path);
    if (__builtin_ctzll(n) < 18) return;  // the busiest sites from 2^18 on
    for (int k = 0; k < 6; ++k) {
      int top = -1;
      uint64_t most = 0;
      for (int i = 0; i < kHotSites; ++i) {
        const uint64_t hits = g_hot[i].hits.load(std::memory_order_relaxed);
        if (hits > most) {
          most = hits;
          top = i;
        }
      }
      if (top < 0) break;
      char where[160];
      const uint64_t site = g_hot[top].pc.load(std::memory_order_relaxed);
      name_site(site, where, sizeof where);
      logf("  busiest %d: insn %08x at %#llx%s, %llu times", k + 1, g_hot[top].insn.load(std::memory_order_relaxed),
           (unsigned long long)site, where, (unsigned long long)most);
      g_hot[top].hits.store(0, std::memory_order_relaxed);  // said: counted afresh from here
    }
  }
}

bool m1_baseline(mcontext_t& m, uint32_t insn) {
  if (g_ilrcpc && (insn & 0x3f200c00u) == 0x19000000u) return rcpc2(m, insn);
  if ((g_flagm || g_flagm2) && flags(m, insn)) return true;
  if ((g_sb || g_dit) && barriers(m, insn)) return true;
  if (g_sha3 && (insn & 0xff000000u) == 0xce000000u && sha3(m, insn)) return true;
  if (g_frint && frint(m, insn)) return true;
  if (g_fhm && fhm(m, insn)) return true;
  if (g_fcma && fcma(m, insn)) return true;
  return false;
}
}  // namespace

void reset() {
  // A new program: the cache is mapped again, without these pages or the sites rewritten.
  g_ntramps = 0;
  g_patch_off = false;
  g_keep_read = false;
  g_keep_lo = g_keep_hi = 0;
  g_traps.store(0, std::memory_order_relaxed);
  g_patched.store(0, std::memory_order_relaxed);
  g_plain_at_load.store(0, std::memory_order_relaxed);
  g_dyld_lo = g_dyld_hi = 0;
  for (HotSite& e : g_hot) {
    e.pc.store(0, std::memory_order_relaxed);
    e.hits.store(0, std::memory_order_relaxed);
  }
  g_patch_lock.clear(std::memory_order_release);
}

void set_rewrite_pauth(bool on) { g_rewrite_pauth = on; }
uint32_t plain_word(uint32_t w) { return plain_pauth(w); }
void set_plain_pacga(bool on) { g_plain_pacga = on; }
bool plain_pacga() { return g_plain_pacga && g_generic_pac; }

uint64_t pacga_value(uint64_t n, uint64_t m) {
  uint64_t t = m ^ (n >> 32 | n << 32);
  t ^= 0x5555555555555555ull;
  t ^= t << 32;
  t ^= t >> 19;
  t ^= t << 13;
  return t & 0xffffffff00000000ull;
}

bool pacga_stand_in(uint32_t insn, uint32_t out[6]) {
  if ((insn & 0xffe0fc00u) != 0x9ac03000u) return false;
  const uint32_t d = insn & 31, n = (insn >> 5) & 31, m = (insn >> 16) & 31;
  if (d == 31 || m == 31) return false;  // Xd XZR; Xm SP, which these instructions cannot read
  out[0] = 0xCAC08000u | n << 16 | m << 5 | d;  // eor xd, xm, xn, ror #32 (xn 31: XZR, as PACGA's)
  out[1] = 0xD200F000u | d << 5 | d;            // eor xd, xd, #0x5555555555555555
  out[2] = 0xCA008000u | d << 16 | d << 5 | d;  // eor xd, xd, xd, lsl #32
  out[3] = 0xCA404C00u | d << 16 | d << 5 | d;  // eor xd, xd, xd, lsr #19
  out[4] = 0xCA003400u | d << 16 | d << 5 | d;  // eor xd, xd, xd, lsl #13
  out[5] = 0x92607C00u | d << 5 | d;            // and xd, xd, #0xffffffff00000000
  return true;
}
void note_plain_at_load(uint64_t words) { g_plain_at_load.fetch_add(words, std::memory_order_relaxed); }
void note_dyld(uint64_t lo, uint64_t hi) {
  g_dyld_lo = lo;
  g_dyld_hi = hi;
}

void reset_after_fork() { g_patch_lock.clear(std::memory_order_release); }

void init() {
  const unsigned long hwcap = getauxval(AT_HWCAP);
  g_jscvt = !(hwcap & HWCAP_JSCVT);
  g_address_pac = !(hwcap & HWCAP_PACA);
  g_generic_pac = !(hwcap & HWCAP_PACG);
  g_rcpc = !(hwcap & HWCAP_LRCPC);
  const unsigned long hwcap2 = getauxval(AT_HWCAP2);
  g_ilrcpc = !(hwcap & HWCAP_ILRCPC);
  g_flagm = !(hwcap & HWCAP_FLAGM);
  g_flagm2 = !(hwcap2 & HWCAP2_FLAGM2);
  g_sb = !(hwcap & HWCAP_SB);
  g_dit = !(hwcap & HWCAP_DIT);
  g_sha3 = !(hwcap & HWCAP_SHA3);
  g_frint = !(hwcap2 & HWCAP2_FRINT);
  g_fhm = !(hwcap & HWCAP_ASIMDFHM);
  g_fcma = !(hwcap & HWCAP_FCMA);
  if (g_generic_pac && getrandom(g_generic_key.data(), sizeof g_generic_key, 0) != sizeof g_generic_key)
    fatal("cannot initialize software PACGA key");
  if (g_jscvt || g_address_pac || g_generic_pac || g_rcpc || g_sha3)
    ILOG(kLoad, "software ARM64 instructions:%s%s%s%s%s", g_jscvt ? " JSCVT" : "",
         g_address_pac ? " address PAuth" : "", g_generic_pac ? " PACGA" : "",
         g_rcpc ? " RCpc" : "", g_sha3 ? " SHA3" : "");
}

// The host lets a guest read these counters only where its kernel enables them at EL0 (CNTKCTL_EL1),
// and Android leaves the physical counter off: a guest that times its frames reads CNTPCT_EL0 and
// takes SIGILL. Both counters count the same ticks at the same rate, so the physical one answers
// with the virtual one's reading, and CNTFRQ_EL0 with the host's rate.
static uint64_t host_counter() {
  uint64_t v;
  asm volatile("isb; mrs %0, cntvct_el0" : "=r"(v));
  return v;
}

static uint64_t host_frequency() {
  uint64_t f;
  asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
  return f;
}

bool emulate(ucontext_t* uc) {
  auto& m = uc->uc_mcontext;
  uint32_t insn;
  memcpy(&insn, reinterpret_cast<void*>(m.pc), sizeof insn);
  // Before the feature flags: a host that has all of JSCVT, PAuth and RCpc still traps these.
  const uint32_t op = insn & 0xffffffe0u;
  if (op == 0xd53be000u ||  // mrs xN, CNTFRQ_EL0
      op == 0xd53be020u ||  // mrs xN, CNTPCT_EL0
      op == 0xd53be040u) {  // mrs xN, CNTVCT_EL0
    const unsigned rt = insn & 31;
    if (rt != 31) m.regs[rt] = op == 0xd53be000u ? host_frequency() : host_counter();
    const uint64_t site = m.pc;
    m.pc += 4;
    count_trap(site, insn);
    if (op == 0xd53be020u) patch_site(site, insn);
    return true;
  }
  {
    const uint64_t site = m.pc;
    if (m1_baseline(m, insn)) {
      count_trap(site, insn);
      if (g_ilrcpc && (insn & 0x3f200c00u) == 0x19000000u) patch_site(site, insn);
      return true;
    }
  }
  if (!g_jscvt && !g_address_pac && !g_generic_pac && !g_rcpc) return false;
  const uint64_t at = m.pc;
  if (g_jscvt && (insn & 0xfffffc00u) == 0x1e7e0000u) {
    if (!jscvt(m, insn)) return false;
    count_trap(at, insn);
    return true;
  }
  if (g_sha3 && (insn & 0xff000000u) == 0xce000000u) {
    if (!sha3(m, insn)) return false;
    count_trap(at, insn);
    return true;
  }
  if (g_generic_pac && (insn & 0xffe0fc00u) == 0x9ac03000u) {
    const unsigned rd = insn & 31;
    const unsigned rn = (insn >> 5) & 31;
    const unsigned rm = (insn >> 16) & 31;
    const uint64_t n = rn == 31 ? 0 : m.regs[rn];
    const uint64_t mod = rm == 31 ? m.sp : m.regs[rm];
    if (rd != 31) m.regs[rd] = g_plain_pacga ? pacga_value(n, mod) : generic_code(n, mod);
    m.pc += 4;
    count_trap(at, insn);
    return true;
  }
  if (g_rcpc && (insn & 0x3ffffc00u) == 0x38bfc000u) {
    if (!ldapr(m, insn)) return false;
    count_trap(at, insn);
    return true;
  }
  if (!g_address_pac) return false;
  if (!address_pac(m, insn)) return false;
  count_trap(at, insn);
  // Off by default: with it on, the tablet's boot looped (the logo, a cursor on black, the
  // logo again) after it had reached the desktop without it. Settings turns it on to try.
  if (g_rewrite_pauth) patch_word(at, insn, plain_pauth(insn));
  return true;
}

}  // namespace idroid::isa_compat
