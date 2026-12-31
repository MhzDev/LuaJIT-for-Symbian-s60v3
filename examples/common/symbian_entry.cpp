/*
 * Shared EKA2 process/thread startup boilerplate for standalone
 * arm-none-eabi-gcc + elf2e32_next builds.
 *
 * If you build with the standard S60v3 SDK (MMP / abld / Carbide.c++),
 * the SDK provides this entry point automatically and you do not need
 * this file.
 */
#include <e32base.h>
#include <e32std.h>

extern TInt E32Main();

extern "C" {
void __DLL_Export_Table__();
void __cpp_initialize__aeabi_();
void _ZN23TCppRTExceptionsGlobalsC1Ev(void *);
/* Keep drtaeabi.dso anchored when building with -fno-exceptions -funwind-tables. */
void *__cxa_allocate_exception(unsigned long);
}

void operator delete(void *p) { if (p) User::Free(p); }

void *(*volatile const lj_drtaeabi_anchor)(unsigned long) = &__cxa_allocate_exception;

extern "C" void symbian_start_c(TInt aNotFirst, SStdEpocThreadCreateInfo *aInfo) {
    TInt r = UserHeap::SetupThreadHeap(aNotFirst, *aInfo);
    if (r != KErrNone) {
        User::Exit(r);
        return;
    }
    unsigned char exc_globals[256] __attribute__((aligned(16)));
    _ZN23TCppRTExceptionsGlobalsC1Ev((void *)exc_globals);
    if (!aNotFirst) {
        User::InitProcess();
        __DLL_Export_Table__();
        __cpp_initialize__aeabi_();
        r = E32Main();
    } else {
        const TUint32 *raw = reinterpret_cast<const TUint32 *>(aInfo);
        TThreadFunction fn = reinterpret_cast<TThreadFunction>(raw[2]);
        TAny *arg = reinterpret_cast<TAny *>(raw[3]);
        r = fn ? fn(arg) : KErrNone;
    }
    User::Exit(r);
}

extern "C" __attribute__((naked, section(".emb_text"))) void _E32Startup(void) {
    __asm__ volatile (
        "cmp r4, #1\n"
        "movls r0, r4\n"
        "movls r1, sp\n"
        "bls symbian_start_c\n"
        "bx lr\n"
    );
}

__asm__(
    ".section .rodata\n"
    ".balign 4\n"
    ".global Symbian$$CPP$$Exception$$Descriptor\n"
    "Symbian$$CPP$$Exception$$Descriptor:\n"
    ".word .ARM.exidx$$Base\n"
    ".word .ARM.exidx$$Limit\n"
    ".word Image$$ER_RO$$Base\n"
    ".word Image$$ER_RO$$Limit\n"
);
