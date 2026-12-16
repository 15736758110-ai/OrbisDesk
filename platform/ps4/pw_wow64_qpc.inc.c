/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* The launcher supplies the measured platform TSC frequency for the opt-in
 * experiment. Keep the Wine clock as the reference and periodically refresh
 * the calibration. A busy or interrupted calibration takes the normal path. */
static RTL_SRWLOCK pw_qpc_lock;
static ULONGLONG pw_qpc_hz, pw_qpc_tsc, pw_qpc_clock;
static BOOL pw_qpc_checked, pw_qpc_verified;
static LONG64 pw_qpc_last;

static ULONGLONG pw_qpc_read_tsc(void)
{
    unsigned int lo, hi;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(lo), "=d"(hi) :: "memory");
    return ((ULONGLONG)hi << 32) | lo;
}

static void pw_qpc_read_setting(void)
{
    static const WCHAR key[] = L"PW_WOW64_FAST_QPC_HZ";
    UNICODE_STRING name, value;
    WCHAR buffer[16];
    ULONGLONG hz = 0;
    unsigned int i;

    RtlInitUnicodeString( &name, key );
    value.Buffer = buffer;
    value.Length = 0;
    value.MaximumLength = sizeof(buffer);
    if (RtlQueryEnvironmentVariable_U( NULL, &name, &value )) return;
    if (!value.Length || value.Length > 10 * sizeof(WCHAR)) return;
    for (i = 0; i < value.Length / sizeof(WCHAR); ++i)
    {
        if (buffer[i] < '0' || buffer[i] > '9') return;
        hz = hz * 10 + buffer[i] - '0';
    }
    if (hz >= 1000000 && hz <= 10000000000ull) pw_qpc_hz = hz;
}

static BOOL pw_wow64_fast_crossings(void)
{
    if (!__atomic_load_n( &pw_qpc_checked, __ATOMIC_ACQUIRE ))
    {
        RtlAcquireSRWLockExclusive( &pw_qpc_lock );
        if (!pw_qpc_checked)
        {
            pw_qpc_read_setting();
            __atomic_store_n( &pw_qpc_checked, TRUE, __ATOMIC_RELEASE );
        }
        RtlReleaseSRWLockExclusive( &pw_qpc_lock );
    }
    return pw_qpc_hz != 0;
}

static BOOL pw_wow64_qpc( LARGE_INTEGER *counter, LARGE_INTEGER *frequency )
{
    LARGE_INTEGER native, native_frequency;
    ULONGLONG before, after;
    LONG64 previous;
    NTSTATUS status;

    if (!counter || !pw_wow64_fast_crossings()) return FALSE;
    RtlAcquireSRWLockExclusive( &pw_qpc_lock );

    before = pw_qpc_read_tsc();
    if (pw_qpc_verified && before >= pw_qpc_tsc && before - pw_qpc_tsc <= pw_qpc_hz / 4)
        native.QuadPart = pw_qpc_clock + (before - pw_qpc_tsc) * 10000000ull / pw_qpc_hz;
    else
    {
        status = NtQueryPerformanceCounter( &native, &native_frequency );
        after = pw_qpc_read_tsc();
        if (status || native_frequency.QuadPart != 10000000)
        {
            RtlReleaseSRWLockExclusive( &pw_qpc_lock );
            return FALSE;
        }
        if (after >= before && after - before < pw_qpc_hz / 10000)
        {
            /* Discard a TSC whose rate or core synchronization diverges from Wine. */
            const ULONGLONG midpoint = before + (after - before) / 2;
            if (pw_qpc_tsc && midpoint < pw_qpc_tsc)
            {
                pw_qpc_verified = FALSE;
                pw_qpc_tsc = 0;
            }
            if (!pw_qpc_tsc || midpoint - pw_qpc_tsc >= pw_qpc_hz / 10)
            {
                const ULONGLONG elapsed = pw_qpc_tsc ? midpoint - pw_qpc_tsc : 0;
                if (elapsed && elapsed <= pw_qpc_hz * 4)
                {
                    const LONGLONG predicted = pw_qpc_clock + elapsed * 10000000ull / pw_qpc_hz;
                    const LONGLONG error = predicted - native.QuadPart;
                    pw_qpc_verified = error >= -1000 && error <= 1000;
                }
                else pw_qpc_verified = FALSE;
                pw_qpc_tsc = midpoint;
                pw_qpc_clock = native.QuadPart;
            }
        }
    }
    previous = pw_qpc_last;
    if (native.QuadPart < previous) native.QuadPart = previous;
    else pw_qpc_last = native.QuadPart;
    RtlReleaseSRWLockExclusive( &pw_qpc_lock );
    counter->QuadPart = native.QuadPart;
    if (frequency) frequency->QuadPart = 10000000;
    return TRUE;
}

/* The PS4's native syscall ABI returns an error in CF. Reload SS after SYSRET:
 * on Jaguar its hidden attributes may be stale before entering compat mode.
 * This is the same ABI as the native WoW64 provider's FS syscalls. */
static BOOL pw_wow64_host_call( ULONG_PTR number, ULONG_PTR arg0, void *arg1 )
{
    unsigned char failed;
    __asm__ volatile("syscall; mov %%ss, %%dx; mov %%dx, %%ss; setc %0"
                     : "=q"(failed), "+a"(number) : "D"(arg0), "S"(arg1)
                     : "rcx", "rdx", "r11", "memory", "cc");
    return !failed;
}

static BOOL pw_wow64_yield( NTSTATUS *status )
{
    /* Mirror Wine's GetThreadRusage check, including STATUS_NO_YIELD_PERFORMED.
     * The SDK layout is verified by the native launcher at compile time. */
    struct { LONGLONG fields[16], voluntary, involuntary, reserved[16]; } before, after;
    BOOL measured_before;

    if (!pw_wow64_fast_crossings()) return FALSE;
    measured_before = pw_wow64_host_call( 117 /* getrusage */, 1 /* RUSAGE_THREAD */, &before );
    if (!pw_wow64_host_call( 331 /* sched_yield */, 0, NULL )) return FALSE;
    *status = STATUS_SUCCESS;
    if (measured_before && pw_wow64_host_call( 117, 1, &after ) &&
            before.voluntary == after.voluntary && before.involuntary == after.involuntary)
        *status = STATUS_NO_YIELD_PERFORMED;
    return TRUE;
}
