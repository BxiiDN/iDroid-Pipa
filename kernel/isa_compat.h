// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <sys/ucontext.h>

namespace idroid::isa_compat {

void init();
// --rewrite-pauth: rewrite a trapping pointer-authentication instruction outside the shared
// cache to its plain form after its first trap (experimental, off by default).
void set_rewrite_pauth(bool on);
// A new program (exec): the sites rewritten and their pages were the last one's.
void reset();
// The child of a fork: a lock another thread held is not held here.
void reset_after_fork();
bool emulate(ucontext_t* uc);

}  // namespace idroid::isa_compat
