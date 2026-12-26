// SPDX-License-Identifier: GPL-2.0-or-later
// What the direct CPU backend uses of the Renku OS x86_64 kernel that libroot
// does not declare: the private "thread" subsystem of _kern_generic_syscall
// (headers/private/system/arch/x86/arch_thread_defs.h in Renku's tree), its
// user timers, and the fields Renku keeps in the unused tail of the FXSAVE
// image of a signal context (headers/posix/arch/x86_64/signal.h). Copied
// here so the build needs no private Renku headers; the numbers are an ABI.
#pragma once
#if !defined(__HAIKU__) || !defined(__x86_64__)
#error Renku OS x86_64 only
#endif
#include <OS.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

extern "C" status_t _kern_generic_syscall(const char *subsystem, uint32 function, void *buffer, size_t size);
extern "C" int32 _kern_create_timer(clockid_t clock, thread_id thread, uint32 flags, const struct sigevent *event,
                                    const void *thread_attributes);
extern "C" status_t _kern_delete_timer(int32 timer, thread_id thread);
extern "C" status_t _kern_set_timer(int32 timer, thread_id thread, bigtime_t start, bigtime_t interval, uint32 flags,
                                    void *old_info);
extern "C" status_t _kern_get_clock(clockid_t clock, bigtime_t *microseconds);

namespace Renku
{
// The selectors of Renku's GDT (arch/x86/64/descriptors.h). Linux has
// 0x23, 0x2b and 0x33 for the same three.
constexpr unsigned Code32 = 0x1b, Data = 0x23, Code64 = 0x2b;

constexpr uint32 SetLdtEntry = 2, SetFsBase = 3, SetSyscallDispatch = 7, SetTscTrap = 8, SetCpuidFaulting = 9;
struct LdtEntry
{
    uint32 index;
    uint32 descriptor[2]; // raw; all zeros clears the entry
};
struct SyscallDispatch
{
    uint32 mode, reserved;
    uint64 allowed_start, allowed_length, selector;
};
// The SIGSYS of a dispatched syscall: si_code SYS_USER_DISPATCH, trap 99.
constexpr int DispatchCode = 80;
constexpr unsigned DispatchTrap = 99;

inline status_t Thread(uint32 function, void *buffer, size_t size)
{
    return _kern_generic_syscall("thread", function, buffer, size);
}
inline status_t SetDescriptor(unsigned index, uint64 value)
{
    LdtEntry entry = {index, {uint32(value), uint32(value >> 32)}};
    return Thread(SetLdtEntry, &entry, sizeof entry);
}
inline status_t Flag(uint32 function, bool on)
{
    uint32 value = on;
    return Thread(function, &value, sizeof value);
}

// The tail of the FXSAVE image in a signal context, bytes 464 to 511, which
// FXSAVE and XSAVE leave alone: the fault and the interrupted segment
// registers. sigreturn loads CS, SS, DS, ES, FS and GS from it.
struct FpuTail
{
    uint64 fault_address, error_code;
    uint16 cs, ss;
    uint8 trap_number, reserved;
    uint16 fs;
    uint64 dr6;
    uint16 ds, es, gs;
};
constexpr size_t FpuTailOffset = 464, XstateBvOffset = 512;
static_assert(offsetof(FpuTail, ds) == 496 - FpuTailOffset && offsetof(FpuTail, gs) == 500 - FpuTailOffset);
static_assert(offsetof(struct fpu_state, fault_address) == FpuTailOffset &&
              offsetof(struct fpu_state, trap_number) == 484 && offsetof(struct fpu_state, fs) == 486);
inline FpuTail &Tail(ucontext_t &context)
{
    return *reinterpret_cast<FpuTail *>(reinterpret_cast<unsigned char *>(&context.uc_mcontext.fpu) + FpuTailOffset);
}
// XSTATE_BV of the context. The kernel saves with XSAVE(C): a component in
// its initial state has its bit clear and its bytes not written (zero), and
// sigreturn loads the initial state for a clear bit whatever the bytes say.
inline uint64 &XstateBv(ucontext_t &context)
{
    return *reinterpret_cast<uint64 *>(reinterpret_cast<unsigned char *>(&context.uc_mcontext.fpu) + XstateBvOffset);
}

// A timer of the calling thread's CPU time whose signal goes to that thread
// (Linux: timer_create with SIGEV_THREAD_ID). Its signal carries SI_TIMER and
// no value.
constexpr uint32 TimerSignalThread = 1;
inline int32 CreateThreadTimer(int signal)
{
    struct sigevent event = {};
    event.sigev_notify = SIGEV_SIGNAL;
    event.sigev_signo = signal;
    return _kern_create_timer(CLOCK_THREAD_CPUTIME_ID, find_thread(nullptr), TimerSignalThread, &event, nullptr);
}
// interval 0 disarms it.
inline status_t SetThreadTimer(int32 timer, bigtime_t interval)
{
    return _kern_set_timer(timer, find_thread(nullptr), interval ? interval : B_INFINITE_TIMEOUT, interval,
                           B_RELATIVE_TIMEOUT, nullptr);
}
inline void DeleteThreadTimer(int32 timer) { _kern_delete_timer(timer, find_thread(nullptr)); }
} // namespace Renku
