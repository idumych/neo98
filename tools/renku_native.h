// SPDX-License-Identifier: GPL-2.0-or-later
// The Linux interfaces of the direct CPU backend (tools/host_native_cpu.cpp,
// tools/host_direct_cpu.inc) and of its tests, on Renku OS x86_64. The
// headers of tools/renku_linux/ stand in for the Linux ones and include
// this; the Renku build puts that directory first on the include path.
//
// Linux                                  Renku
// modify_ldt(0x11, user_desc)            THREAD_SET_LDT_ENTRY, raw descriptor
// prctl(PR_SET_SYSCALL_USER_DISPATCH)    THREAD_SET_SYSCALL_DISPATCH
// prctl(PR_SET_TSC), PR_GET_TSC          THREAD_SET_TSC_TRAP; the state is
//                                        kept per thread here (no getter)
// arch_prctl(ARCH_SET_CPUID)             THREAD_SET_CPUID_FAULTING
// memfd_create                           shm_open + shm_unlink (a ramfs file)
// gettid, tgkill                         find_thread, send_signal
// clock_gettime syscall                  _kern_get_clock (no RDTSC in userland)
// timer_create(SIGEV_THREAD_ID)          Renku::CreateThreadTimer (renku_kernel.h)
// ucontext gregs, REG_TRAPNO, fpregs     vregs + Renku::Tail (renku_kernel.h),
//                                        in host_direct_cpu_renku.inc
// rdfsbase/wrfsbase in the bridge        the kernel gives a signal handler its
//                                        TLS; THREAD_SET_FS_BASE after a gate
//                                        (tools/direct_bridge_renku.S)
//
// What only the ptrace mode uses (ptrace, waitpid with __WALL, the syscalls
// it injects into its child, PR_SET_PDEATHSIG) fails with ENOSYS: Renku has
// no ptrace, and MakeNative refuses that mode there. getauxval and fallocate
// report nothing and fail, as on a Linux without them.
#pragma once
#include "renku_kernel.h"
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x20 // libroot of the user-low-mappings work
#endif

// <sys/user.h>
struct user_regs_struct
{
    unsigned long long r15, r14, r13, r12, rbp, rbx, r11, r10, r9, r8, rax, rcx, rdx, rsi, rdi, orig_rax, rip, cs,
        eflags, rsp, ss, fs_base, gs_base, ds, es, fs, gs;
};
// The FXSAVE image.
struct user_fpregs_struct
{
    unsigned short cwd, swd, ftw, fop;
    unsigned long long rip, rdp;
    unsigned mxcsr, mxcr_mask;
    unsigned st_space[32], xmm_space[64], padding[24];
};
static_assert(sizeof(user_fpregs_struct) == 512);
struct user
{
    user_regs_struct regs;
    int u_fpvalid;
    user_fpregs_struct i387;
    unsigned long u_tsize, u_dsize, u_ssize, start_code, start_stack;
    long signal;
    int reserved;
    user_regs_struct *u_ar0;
    user_fpregs_struct *u_fpstate;
    unsigned long magic;
    char u_comm[32];
    unsigned long u_debugreg[8];
};

// <asm/ldt.h>
struct user_desc
{
    unsigned entry_number, base_addr, limit;
    unsigned seg_32bit : 1, contents : 2, read_exec_only : 1, limit_in_pages : 1, seg_not_present : 1, useable : 1,
        lm : 1;
};

// <sys/prctl.h>
#define PR_SET_PDEATHSIG 1
#define PR_GET_TSC 25
#define PR_SET_TSC 26
#define PR_TSC_ENABLE 1
#define PR_TSC_SIGSEGV 2
#define PR_SET_SYSCALL_USER_DISPATCH 59
#define PR_SYS_DISPATCH_OFF 0
#define PR_SYS_DISPATCH_ON 1
#define SYSCALL_DISPATCH_FILTER_ALLOW 0
#define SYSCALL_DISPATCH_FILTER_BLOCK 1

// <sys/syscall.h>: Linux's numbers.
#define SYS_close 3
#define SYS_mmap 9
#define SYS_mprotect 10
#define SYS_munmap 11
#define SYS_setitimer 38
#define SYS_modify_ldt 154
#define SYS_arch_prctl 158
#define SYS_gettid 186
#define SYS_clock_gettime 228
#define SYS_tgkill 234
#define SYS_openat 257
#define SYS_rt_tgsigqueueinfo 297
#define SYS_memfd_create 319

// <linux/memfd.h>, <linux/falloc.h>, <sys/auxv.h>, <asm/hwcap2.h>
#define MFD_CLOEXEC 1u
#define FALLOC_FL_KEEP_SIZE 1
#define FALLOC_FL_PUNCH_HOLE 2
#define AT_HWCAP2 26
#define HWCAP2_FSGSBASE 2
// Clocks Renku does not have: never asked for.
#define CLOCK_MONOTONIC_COARSE (-100)
#define CLOCK_REALTIME_COARSE (-101)

// <sys/ptrace.h>, <sys/wait.h>
#define PTRACE_TRACEME 0
#define PTRACE_POKEUSER 6
#define PTRACE_CONT 7
#define PTRACE_GETREGS 12
#define PTRACE_SETREGS 13
#define PTRACE_GETFPREGS 14
#define PTRACE_SETFPREGS 15
#define PTRACE_SETOPTIONS 0x4200
#define PTRACE_GETSIGINFO 0x4202
#define PTRACE_SYSEMU 31
#define PTRACE_SYSEMU_SINGLESTEP 32
#define PTRACE_O_TRACESYSGOOD 1
#define PTRACE_O_EXITKILL 0x100000
#define __WALL 0x40000000
#define TRAP_HWBKPT 4 // Renku reports a hardware breakpoint as TRAP_BRKPT

namespace RenkuNative
{
inline int Fail(int error)
{
    errno = error;
    return -1;
}
inline int Result(status_t status) { return status == B_OK ? 0 : Fail(status); }
// The policy PR_SET_TSC gave this thread. A new thread starts without the
// trap, as on Renku.
inline thread_local int tsc_policy = PR_TSC_ENABLE;

// Linux's fill_ldt(): the descriptor modify_ldt() writes. Its empty entry
// (not present, read-only, nothing else) clears the slot.
inline int ModifyLdt(const user_desc &desc)
{
    const bool empty = !desc.base_addr && !desc.limit && !desc.contents && desc.read_exec_only && !desc.seg_32bit &&
                       !desc.limit_in_pages && desc.seg_not_present && !desc.useable && !desc.lm;
    uint64 value = 0;
    if (!empty)
    {
        if (desc.seg_not_present || desc.contents == 3)
            return Fail(EINVAL);
        const uint64 type = ((desc.read_exec_only ^ 1u) << 1) | (desc.contents << 2) | 1u;
        value = (desc.limit & 0xffffu) | (uint64(desc.base_addr & 0xffffffu) << 16) | (type << 40) |
                (1ull << 44) | (3ull << 45) | (1ull << 47) | (uint64(desc.limit & 0xf0000u) << 32) |
                (uint64(desc.useable) << 52) | (uint64(desc.lm) << 53) | (uint64(desc.seg_32bit) << 54) |
                (uint64(desc.limit_in_pages) << 55) | (uint64(desc.base_addr >> 24) << 56);
    }
    return Result(Renku::SetDescriptor(desc.entry_number, value));
}
// An anonymous file of the ramfs behind shm_open. Its size is committed
// memory (ramfs reserves it at ftruncate) and its pages stay in RAM.
inline int MemoryFile()
{
    static std::atomic<unsigned> serial{0};
    char name[64];
    snprintf(name, sizeof name, "/neo98-%ld-%u", long(getpid()), serial.fetch_add(1));
    // shortcut: the direct CPU keeps a descriptor for every guest mapping
    // (DirectCpu::MapHost duplicates one per mapping of a shared file), far
    // more than the 256 a Renku team starts with. Raise to the 8192 the
    // kernel allows before the first file; a merged backing would need no
    // descriptors at all.
    static const bool raised = [] {
        rlimit files;
        if (getrlimit(RLIMIT_NOFILE, &files) || files.rlim_cur >= files.rlim_max) return false;
        files.rlim_cur = files.rlim_max;
        return !setrlimit(RLIMIT_NOFILE, &files);
    }();
    (void)raised;
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0)
        shm_unlink(name);
    return fd;
}
} // namespace RenkuNative

inline int prctl(int option, ...)
{
    va_list arguments;
    va_start(arguments, option);
    const unsigned long a = va_arg(arguments, unsigned long), b = va_arg(arguments, unsigned long),
                        c = va_arg(arguments, unsigned long), d = va_arg(arguments, unsigned long);
    va_end(arguments);
    using namespace RenkuNative;
    switch (option)
    {
    case PR_SET_TSC:
        if (a != PR_TSC_ENABLE && a != PR_TSC_SIGSEGV)
            return Fail(EINVAL);
        if (Result(Renku::Flag(Renku::SetTscTrap, a == PR_TSC_SIGSEGV)))
            return -1;
        tsc_policy = int(a);
        return 0;
    case PR_GET_TSC:
        *reinterpret_cast<int *>(a) = tsc_policy;
        return 0;
    case PR_SET_SYSCALL_USER_DISPATCH:
    {
        Renku::SyscallDispatch dispatch = {};
        if (a == PR_SYS_DISPATCH_ON)
            dispatch = {1, 0, b, c, d};
        else if (a != PR_SYS_DISPATCH_OFF)
            return Fail(EINVAL);
        return Result(Renku::Thread(Renku::SetSyscallDispatch, &dispatch, sizeof dispatch));
    }
    default:
        return Fail(ENOSYS);
    }
}

inline long syscall(long number, ...)
{
    va_list arguments;
    va_start(arguments, number);
    const unsigned long a = va_arg(arguments, unsigned long), b = va_arg(arguments, unsigned long),
                        c = va_arg(arguments, unsigned long);
    va_end(arguments);
    using namespace RenkuNative;
    switch (number)
    {
    case SYS_gettid:
        return find_thread(nullptr);
    case SYS_tgkill: // (process, thread, signal)
        return Result(send_signal(thread_id(b), unsigned(c)));
    case SYS_modify_ldt:
        if (a != 0x11 || c != sizeof(user_desc))
            return Fail(EINVAL);
        return ModifyLdt(*reinterpret_cast<const user_desc *>(b));
    case SYS_arch_prctl:
        if (a != 0x1012) // ARCH_SET_CPUID: 1 lets CPUID run, 0 makes it fault
            return Fail(EINVAL);
        return Result(Renku::Flag(Renku::SetCpuidFaulting, !b));
    case SYS_clock_gettime:
    {
        bigtime_t microseconds = 0;
        if (Result(_kern_get_clock(clockid_t(a), &microseconds)))
            return -1;
        auto *out = reinterpret_cast<timespec *>(b);
        out->tv_sec = microseconds / 1000000;
        out->tv_nsec = (microseconds % 1000000) * 1000;
        return 0;
    }
    case SYS_memfd_create:
        return MemoryFile();
    default:
        return Fail(ENOSYS);
    }
}
inline long ptrace(int, ...) { return RenkuNative::Fail(ENOSYS); }
inline int fallocate(int, int, off_t, off_t) { return RenkuNative::Fail(EOPNOTSUPP); }
inline unsigned long getauxval(unsigned long) { return 0; }
