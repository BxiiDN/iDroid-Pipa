// SPDX-License-Identifier: GPL-3.0-or-later
// Runs each instruction of cases.inc: natively (qemu -cpu max) or through isa_compat's
// emulation (qemu -cpu cortex-a76, where it is illegal), printing the state after.
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "isa_compat.h"
namespace idroid {
uint32_t g_log_mask = 0;
char g_exe_path[1024] = "isa-test";
char g_log_only[256];
void logf(const char* fmt, ...) { va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a); fputc('\n', stderr); }
[[noreturn]] void fatal(const char* fmt, ...) { va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a); abort(); }
}
// What isa_compat rewrites sites with: here no site is in the guest's shared region, so none
// is rewritten and every case is emulated.
#include "loader.h"
#include "vm.h"
namespace idroid::loader {
SharedCache g_cache;
uint64_t trampoline_near(uint64_t, uint64_t, uint64_t) { return 0; }
}
namespace idroid::vm {
bool in_ro_cache(uint64_t, uint64_t) { return false; }
bool write_code(uint64_t, const void*, size_t) { return false; }
void mark(uint64_t, uint64_t, bool) {}
}
struct Case { uint32_t insn; const char* text; };
static const Case kCases[] = {
#include "m1-baseline.inc"
};
struct State { uint64_t x[8]; __uint128_t v[16]; uint64_t nzcv, fpsr, fpcr; };
extern "C" void run_one(State* s, void* code);
asm(R"(
.global run_one
run_one:
  stp x29, x30, [sp, #-48]!
  stp x19, x20, [sp, #16]
  mov x19, x0
  mov x16, x1
  add x9, x19, #64
  ldp q0, q1, [x9], #32
  ldp q2, q3, [x9], #32
  ldp q4, q5, [x9], #32
  ldp q6, q7, [x9], #32
  ldp q8, q9, [x9], #32
  ldp q10, q11, [x9], #32
  ldp q12, q13, [x9], #32
  ldp q14, q15, [x9], #32
  ldr x9, [x19, #320]
  msr nzcv, x9
  ldr x9, [x19, #336]
  msr fpcr, x9
  msr fpsr, xzr
  ldp x0, x1, [x19]
  ldp x2, x3, [x19, #16]
  ldp x4, x5, [x19, #32]
  ldp x6, x7, [x19, #48]
  blr x16
  stp x0, x1, [x19]
  stp x2, x3, [x19, #16]
  stp x4, x5, [x19, #32]
  stp x6, x7, [x19, #48]
  mrs x9, nzcv
  str x9, [x19, #320]
  mrs x9, fpsr
  str x9, [x19, #328]
  add x9, x19, #64
  stp q0, q1, [x9], #32
  stp q2, q3, [x9], #32
  stp q4, q5, [x9], #32
  stp q6, q7, [x9], #32
  stp q8, q9, [x9], #32
  stp q10, q11, [x9], #32
  stp q12, q13, [x9], #32
  stp q14, q15, [x9], #32
  ldp x19, x20, [sp, #16]
  ldp x29, x30, [sp], #48
  ret
)");
static int g_emulated;
static void on_ill(int, siginfo_t*, void* ctx) {
  if (idroid::isa_compat::emulate(static_cast<ucontext_t*>(ctx))) { ++g_emulated; return; }
  fprintf(stdout, "UNHANDLED\n"); fflush(stdout); _exit(3);
}
static __uint128_t u128(uint64_t hi, uint64_t lo) { return (static_cast<__uint128_t>(hi) << 64) | lo; }
int main() {
  idroid::isa_compat::init();
  struct sigaction sa{}; sa.sa_sigaction = on_ill; sa.sa_flags = SA_SIGINFO; sigaction(SIGILL, &sa, nullptr);
  uint8_t* mem = static_cast<uint8_t*>(mmap(reinterpret_cast<void*>(0x200000000ull), 0x10000, PROT_READ | PROT_WRITE,
                                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0));
  uint32_t* code = static_cast<uint32_t*>(mmap(reinterpret_cast<void*>(0x300000000ull), 0x4000, PROT_READ | PROT_WRITE | PROT_EXEC,
                                               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0));
  for (const Case& c : kCases) {
    for (int i = 0; i < 64; ++i) mem[0x100 + i] = static_cast<uint8_t>(0x81 + i * 37);
    State s{};
    s.x[1] = 0x1234567890abcdefull; s.x[2] = 0xfedcba9876543210ull; s.x[3] = 0x100; s.x[5] = 0x200000108ull;
    // halves 1.5,-2.25,0.75,3,... singles, doubles
    _Float16 hv[8] = {1.5, -2.25, 0.75, 3.0, -0.125, 7.5, 2.5, -1.0};
    _Float16 hw[8] = {0.5, 1.25, -3.5, 2.0, 4.0, -0.75, 1.0, 6.25};
    float sv[4] = {1.5f, -2.75f, 3.25f, 0.5f}, sw[4] = {-0.25f, 2.0f, 1.75f, -3.0f}, sa4[4] = {10.0f, -4.0f, 0.125f, 2.5f};
    memcpy(&s.v[1], (c.text[0]=='f' && (strstr(c.text,"h") && (strstr(c.text,".4h")||strstr(c.text,".8h")||strstr(c.text,".2h")))) ? (void*)hv : (void*)sv, 16);
    memcpy(&s.v[2], (strstr(c.text,".4h")||strstr(c.text,".8h")||strstr(c.text,".2h")||strstr(c.text,".h[")) ? (void*)hw : (void*)sw, 16);
    memcpy(&s.v[0], sa4, 16);
    memcpy(&s.v[3], sa4, 16);
    memcpy(&s.v[15], hw, 16);
    if (strstr(c.text, ".2d") || strstr(c.text, " d0")) {
      double dv[2] = {2.5e9, -1234.7}, dw[2] = {-3.25, 0.5}, da[2] = {1.0, 9.75};
      memcpy(&s.v[1], dv, 16); memcpy(&s.v[2], dw, 16); memcpy(&s.v[0], da, 16);
      double d4[2] = {-9.3e18, 4.5}; memcpy(&s.v[4], d4, 16);
    } else {
      float f4[4] = {3.0e9f, -2.5f, 2147483520.0f, -0.5f}; memcpy(&s.v[4], f4, 16);
    }
    float f5[4] = {2.5f, 0, 0, 0}; memcpy(&s.v[5], f5, 16);
    if (strstr(c.text, "eor3") || strstr(c.text, "bcax") || strstr(c.text, "rax1") || strstr(c.text, "xar")) {
      s.v[1] = u128(0x0123456789abcdefull, 0xf0e1d2c3b4a59687ull); s.v[2] = u128(0xdeadbeefcafebabeull, 0x1122334455667788ull);
      s.v[3] = u128(0x99aabbccddeeff00ull, 0x0f0f0f0ff0f0f0f0ull);
    }
    s.nzcv = 0x6ull << 28;  // Z and C
    if (strstr(c.text, "setf8 w3")) s.x[3] = 0x80;
    if (strstr(c.text, "frint32x s0, s5")) s.fpcr = 1ull << 22;  // round up
    code[0] = c.insn; code[1] = 0xd65f03c0u;  // ret
    __builtin___clear_cache(reinterpret_cast<char*>(code), reinterpret_cast<char*>(code + 2));
    g_emulated = 0;
    run_one(&s, code);
    printf("%-40s x0=%016llx nzcv=%llx", c.text, (unsigned long long)s.x[0], (unsigned long long)(s.nzcv >> 28));
    for (int i = 0; i < 4; ++i) printf(" v%d=%016llx%016llx", i, (unsigned long long)(s.v[i] >> 64), (unsigned long long)s.v[i]);
    printf(" v15=%016llx", (unsigned long long)(s.v[15]));
    unsigned long h = 0; for (int i = 0; i < 64; ++i) h = h * 131 + mem[0x100 + i];
    printf(" mem=%lx fpsr=%llx%s\n", h, (unsigned long long)s.fpsr, g_emulated ? " [emulated]" : "");
  }
}
