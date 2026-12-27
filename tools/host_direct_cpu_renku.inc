// SPDX-License-Identifier: GPL-2.0-or-later
// The signal handler of the direct CPU backend on Renku OS x86_64, included
// by tools/host_direct_cpu.inc in place of the Linux one. The rest of the
// backend is the Linux code over tools/renku_native.h; this is the map of
// what differs:
//
//   Linux                                Renku
//   gregs[REG_RIP...], REG_EFL           uc_mcontext.rip..., rflags (vregs)
//   REG_CSGSFS, REG_TRAPNO, REG_ERR      Renku::Tail: cs, ss, ds, es, fs, gs,
//                                        trap_number, error_code,
//                                        fault_address (FXSAVE bytes 464-511)
//   fpregs (FXSAVE image)                uc_mcontext.fpu: XSAVE format, a
//                                        component in its initial state has
//                                        its XSTATE_BV bit clear and no bytes
//   #GP: SIGSEGV, trap 13                SIGILL ILL_PRVOPC, trap 13: taken as
//                                        the SIGSEGV of Linux for Run (faulting
//                                        segment loads, IN/OUT, CLI/STI, INT n
//                                        incl. INT 80h, trapped RDTSC/CPUID)
//   guest INT 80h: SIGSYS (dispatch)     #GP, error code 0x402 (above)
//   syscall from low code: SIGSYS        SIGSYS, si_code 80, trap 99
//   wrapper restores host FS/GS bases    the kernel enters the handler with the
//                                        TLS in FS; sigreturn loads the
//                                        context's selectors
//   sigreturn to 64-bit host code        cs/ss/ds/es/fs/gs in Renku::Tail
//   timer signal value: the late flag    no value; the flag is thread_local
//   memfd of 4 GiB per guest             a ramfs file per mapping (Map), a
//                                        reserved 4 GiB host view (Open)
//   gettid/tgkill                        find_thread/send_signal (renku_native.h)
static_assert(sizeof(Neo98DirectFrame::guest_fp) == 512);

// Fault signals run again because they came late (neo98_direct_handle_signal).
static std::atomic<unsigned long long> direct_late_faults{0};
static struct DirectLateFaultStats
{
    ~DirectLateFaultStats()
    {
        if (getenv("NEO98_NATIVE_STATS"))
            fprintf(stderr, "DIRECT STATS late_faults=%llu\n", direct_late_faults.load());
    }
} direct_late_fault_stats;

// The FXSAVE image of the signal context as XSAVE left it: the x87 and SSE
// state in their initial form where XSTATE_BV says they were.
static void TakeFpu(ucontext_t &context, user_fpregs_struct &out)
{
    memcpy(&out, &context.uc_mcontext.fpu, sizeof out);
    const uint64_t present = Renku::XstateBv(context);
    if (!(present & 1))
    {
        out.cwd = 0x37f;
        out.swd = out.ftw = out.fop = 0;
        out.rip = out.rdp = 0;
        memset(out.st_space, 0, sizeof out.st_space);
    }
    if (!(present & 2))
        memset(out.xmm_space, 0, sizeof out.xmm_space);
    // Bytes 464-511 are the kernel's (Renku::FpuTail), not the guest's.
    memset(out.padding, 0, sizeof out.padding);
}
// The host's FXSAVE image into the context, for sigreturn to load: the x87
// and SSE parts only (the tail holds the selectors), with their XSTATE_BV
// bits set, as XRSTOR loads the initial state for a clear bit.
static void GiveFpu(ucontext_t &context, const user_fpregs_struct &in)
{
    memcpy(&context.uc_mcontext.fpu, &in, Renku::FpuTailOffset);
    Renku::XstateBv(context) |= 3;
}

extern "C" int neo98_direct_handle_signal(int signal, siginfo_t *info, void *opaque, Neo98DirectFrame *live)
{
    auto &context = *static_cast<ucontext_t *>(opaque);
    auto &r = context.uc_mcontext;
    auto &tail = Renku::Tail(context);
    const uint64_t ip = r.rip;
    const unsigned cs = tail.cs, trap = tail.trap_number;
    // A fault signal that came late: the kernel fills the trap number and
    // error code from the frame it delivers on, and a kernel without
    // "fault signals first" (RenkuOS #2264) delivers a pending timer signal
    // before the fault signal of the exception just raised, which then comes
    // on the sigreturn of the timer's handler (the syscall frame, vector 99)
    // with the trap and error code of that frame. The instruction faults
    // again at once with the right ones, so it is simply run again. Faults
    // put the instruction pointer on the faulting instruction; SIGTRAP,
    // which does not, is not among these.
    if ((signal == SIGILL || signal == SIGSEGV || signal == SIGBUS || signal == SIGFPE) && trap >= 32 &&
        info->si_code >= ILL_ILLOPC && info->si_code < TRAP_BRKPT)
    {
        direct_late_faults.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    // A general protection fault: Linux's SIGSEGV with trap 13.
    const bool protection = signal == SIGILL && trap == 13;
    if (live && direct_arena && signal == int(direct_arena->signal_number) && !live->want_slice &&
        (!live->stop_requested || !live->stop_requested->load(std::memory_order_relaxed)))
        return 0;
    // Renku delivers a pending realtime signal before the fault signal of
    // the exception the guest has just raised (Linux: the fault first). Were
    // the tick to end the run, the fault signal would come in the host. So
    // the guest goes on to it, which ends the run, and Run takes the tick
    // after the fault (deferred_tick). The tick blocks the fault signals (DirectArena) for
    // sigpending() to show them.
    if (live && direct_arena && signal == int(direct_arena->signal_number) && cs != DIRECT_HOST_CS)
    {
        sigset_t pending;
        sigpending(&pending);
        for (int fault : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGSYS})
            if (sigismember(&pending, fault))
            {
                DirectThread().deferred_tick = 1;
                return 0;
            }
    }
    // A host library may read TSC without calling the interposed clock:
    // libroot's system_time() does. The real counter for it.
    if (protection && ip >= AddressBytes && neo98_direct_clock_trap)
    {
        const auto *op = reinterpret_cast<const unsigned char *>(ip);
        if (op[0] == 0x0f && (op[1] == 0x31 || (op[1] == 1 && op[2] == 0xf9)))
        {
            direct_host_tsc_traps.fetch_add(1, std::memory_order_relaxed);
            unsigned low, high, aux = 0;
            GuestTraps(false);
            if (op[1] == 0x31)
                asm volatile("rdtsc" : "=a"(low), "=d"(high));
            else
                asm volatile("rdtscp" : "=a"(low), "=d"(high), "=c"(aux));
            GuestTraps(true);
            r.rax = low;
            r.rdx = high;
            if (op[1] == 1)
                r.rcx = aux;
            r.rip += op[1] == 0x31 ? 2 : 3;
            return 0;
        }
        if (op[0] == 0x0f && op[1] == 0xa2)
        {
            unsigned a, b, c, d;
            Renku::Flag(Renku::SetCpuidFaulting, false);
            __cpuid_count(unsigned(r.rax), unsigned(r.rcx), a, b, c, d);
            Renku::Flag(Renku::SetCpuidFaulting, true);
            r.rax = a;
            r.rbx = b;
            r.rcx = c;
            r.rdx = d;
            r.rip += 2;
            return 0;
        }
    }
    const bool entry_failure = live && (signal == SIGSEGV || signal == SIGBUS || signal == SIGILL) &&
                               cs == DIRECT_HOST_CS && ip >= reinterpret_cast<uintptr_t>(neo98_direct_enter) &&
                               ip < reinterpret_cast<uintptr_t>(neo98_direct_enter_end);
    if (live && (cs != DIRECT_HOST_CS || entry_failure))
    {
        if (!entry_failure)
        {
            const unsigned long registers[] = {r.rax, r.rcx, r.rdx, r.rbx, r.rsp, r.rbp, r.rsi, r.rdi};
            for (unsigned i = 0; i < 8; ++i)
                live->gpr[i] = unsigned(registers[i]);
            live->ip = unsigned(ip);
            live->flags = r.rflags;
            live->segments[0] = tail.es;
            live->segments[1] = cs;
            live->segments[2] = tail.ss;
            live->segments[3] = tail.ds;
            live->segments[4] = tail.fs;
            live->segments[5] = tail.gs;
            TakeFpu(context, live->guest_fp);
        }
        live->event = entry_failure ? 3 : 2;
        live->signal = protection ? SIGSEGV : signal;
        live->signal_code = info->si_code;
        live->trap = trap;
        live->error = tail.error_code;
        live->address = trap == 14 ? tail.fault_address : reinterpret_cast<uintptr_t>(info->si_addr);
        r.rip = reinterpret_cast<uintptr_t>(neo98_direct_finish);
        r.rsp = live->host_sp;
        r.r12 = reinterpret_cast<uintptr_t>(live);
        r.rflags = 0x202;
        tail.cs = DIRECT_HOST_CS;
        tail.ss = uint16_t(live->host_ss);
        tail.ds = uint16_t(live->host_ds);
        tail.es = uint16_t(live->host_es);
        tail.fs = uint16_t(live->host_fss);
        tail.gs = uint16_t(live->host_gss);
        GiveFpu(context, live->host_fp);
        return 1;
    }
    if (direct_arena && signal == int(direct_arena->signal_number))
    {
        // A tick in the host during a Run is Run's too: Renku's CPU time
        // timer fires where the time ran out, and a guest that single-steps
        // spends almost all of it in the host and the kernel.
        auto &thread = DirectThread();
        if (info->si_code == SI_TIMER)
            thread.late_tick = thread.deferred_tick = 1;
        return 0;
    }
    if (direct_arena)
    {
        const auto &before = direct_arena->previous[signal];
        if (before.sa_handler == SIG_IGN)
            return 0;
        if (before.sa_handler != SIG_DFL && before.sa_handler)
        {
            if (before.sa_flags & SA_SIGINFO)
                before.sa_sigaction(signal, info, opaque);
            else
                before.sa_handler(signal);
            return 0;
        }
        // A fault the host cannot take: say where, as Renku's debug server
        // may be set to kill without a report.
        if (signal == SIGILL || signal == SIGSEGV || signal == SIGBUS || signal == SIGFPE)
        {
            // The thread-local first, in a statement of its own: GCC may put
            // its __tls_get_addr call between the stack arguments of
            // snprintf, at rsp % 16 == 8, and Renku's runtime_loader faults
            // there on a thread's first TLS access (a runtime_loader bug).
            const int traps = *static_cast<volatile bool *>(&neo98_direct_clock_trap);
            char line[200];
            const int length = snprintf(line, sizeof line,
                "neo98: signal %d code %d trap %u error %#lx at %#lx cs %#x address %p traps %d\n", signal,
                info->si_code, trap, (unsigned long)tail.error_code, (unsigned long)ip, cs, info->si_addr,
                traps);
            if (length > 0)
                write(2, line, size_t(length));
        }
        sigaction(signal, &before, nullptr);
        send_signal(find_thread(nullptr), signal);
        return 0;
    }
    _exit(128 + signal);
}
// Linux needs an assembly wrapper to give C++ its TLS back; Renku's kernel
// has done that. The frame is the active one only on the thread that runs it.
extern "C" void neo98_direct_signal(int signal, siginfo_t *info, void *context)
{
    Neo98DirectFrame *live = neo98_direct_active_frame;
    if (live && neo98_direct_active_tid != uint64_t(find_thread(nullptr)))
        live = nullptr;
    neo98_direct_handle_signal(signal, info, context, live);
}
// The guest's addresses for neo98-host, taken before its BApplication: the
// Interface Kit reserves 128 MiB from 0x60000000 up for the memory it shares
// with app_server, which then lies in the guest's 4 GiB, and the arena's
// reservation of them fails. Taken first, the Kit's areas go above them.
// (A kernel that keeps the low 4 GiB free, RenkuOS #2266, does that too.)
extern "C" bool neo98_direct_reserve()
{
    std::lock_guard<std::recursive_mutex> lock(Arena().mutex);
    return Arena().Initialize();
}
