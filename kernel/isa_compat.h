// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <sys/ucontext.h>

#include <cstdint>

namespace idroid::isa_compat {

void init();
// --rewrite-pauth: rewrite a trapping pointer-authentication instruction outside the shared
// cache to its plain form after its first trap (experimental, off by default).
void set_rewrite_pauth(bool on);
// The plain form of a pointer-authentication instruction (what the software here does for
// it, as one instruction), or 0: for the loader's --plain-load.
uint32_t plain_word(uint32_t w);
// --plain-pacga: on a core without PACGA, every PACGA in the guest (done here, or by the
// loader's stand-in in the cache) gives pacga_value() instead of a keyed hash: both inputs
// mixed into the high half, the low half 0, as PACGA's is. A signature and its check agree as
// before (one function in every program). (Xn << 32 alone, which left the modifier out, had a
// Settings extension spin in libobjc for minutes.)
void set_plain_pacga(bool on);
bool plain_pacga();  // on, and the core has no PACGA of its own
uint64_t pacga_value(uint64_t n, uint64_t m);
// The 6 instructions that compute pacga_value() into PACGA insn's Xd, or false (not a PACGA,
// or one whose Xd is XZR or Xm is SP).
bool pacga_stand_in(uint32_t insn, uint32_t out[6]);
// The loader made `words` instructions plain in this program (for the log).
void note_plain_at_load(uint64_t words);
// Where the program's dyld is (for the log's busiest sites).
void note_dyld(uint64_t lo, uint64_t hi);
// A new program (exec): the sites rewritten and their pages were the last one's.
void reset();
// The child of a fork: a lock another thread held is not held here.
void reset_after_fork();
bool emulate(ucontext_t* uc);

}  // namespace idroid::isa_compat
