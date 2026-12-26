// SPDX-License-Identifier: GPL-2.0-or-later
// Renku OS has no <execinfo.h>. The tests print a backtrace with it when a
// check fails; there it prints none.
#pragma once
inline int backtrace(void **, int) { return 0; }
inline void backtrace_symbols_fd(void *const *, int, int) {}
