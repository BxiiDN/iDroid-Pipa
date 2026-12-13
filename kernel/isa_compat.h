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
// --plain-load: on a core without PACGA, every PACGA in the guest (done here, or rewritten by
// the loader) gives Xn's low half in its high half (LSL Xd, Xn, #32) instead of a keyed hash.
// A signature and its check agree as before (one function in every program); the low half is
// 0, as PACGA's is. What it gives up is the key, which no software here could keep secret.
void set_plain_pacga(bool on);
bool plain_pacga();  // on, and the core has no PACGA of its own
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
