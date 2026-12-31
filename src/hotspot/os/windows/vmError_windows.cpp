/*
 * Copyright (c) 2003, 2023, Oracle and/or its affiliates. All rights reserved.
 * DO NOT ALTER OR REMOVE COPYRIGHT NOTICES OR THIS FILE HEADER.
 *
 * This code is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 only, as
 * published by the Free Software Foundation.
 *
 * This code is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
 * version 2 for more details (a copy is included in the LICENSE file that
 * accompanied this code).
 *
 * You should have received a copy of the GNU General Public License version
 * 2 along with this work; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * Please contact Oracle, 500 Oracle Parkway, Redwood Shores, CA 94065 USA
 * or visit www.oracle.com if you need additional information or have any
 * questions.
 *
 */

#include "precompiled.hpp"
#include "cds/metaspaceShared.hpp"
#include "runtime/arguments.hpp"
#include "runtime/javaThread.hpp"
#include "runtime/os.hpp"
#include "utilities/vmError.hpp"

// RaiseFailFastException
#ifndef FAIL_FAST_GENERATE_EXCEPTION_ADDRESS
#define FAIL_FAST_GENERATE_EXCEPTION_ADDRESS 0x00000001u
#endif

#ifndef STATUS_FAIL_FAST_EXCEPTION
#define STATUS_FAIL_FAST_EXCEPTION ((DWORD)0xC0000409u)
#endif

#if defined(_MSC_VER)
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)
static __forceinline void* CompatReturnAddress(void) { return _ReturnAddress(); }
#elif defined(__GNUC__) || defined(__clang__)
static __inline__ void* CompatReturnAddress(void) { return __builtin_return_address(0); }
#else
static __inline__ void* CompatReturnAddress(void) { return NULL; }
#endif

#if defined(_M_IX86) && defined(_MSC_VER)
static __forceinline void CompatCaptureContextX86(PCONTEXT ctx)
{
    ZeroMemory(ctx, sizeof(*ctx));
    ctx->ContextFlags = CONTEXT_CONTROL;
    __asm {
        mov eax, ctx
        mov [eax]CONTEXT.Ebp, ebp
        mov [eax]CONTEXT.Esp, esp
        call $+5
        pop edx
        mov [eax]CONTEXT.Eip, edx
    }
}
#endif

static __inline VOID WINAPI
CompatRtlCaptureContext_Stub(PCONTEXT ctx)
{
    (void)ctx;
}

static __inline VOID WINAPI
CompatResolveRtlCaptureContext(PCONTEXT ctx)
{
    typedef VOID (WINAPI *PFN_RtlCaptureContext)(PCONTEXT);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_RtlCaptureContext pRtlCaptureContext = NULL;
    PFN_RtlCaptureContext fn = __atomic_load_n(&pRtlCaptureContext, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_RtlCaptureContext resolved = hKernel32
            ? (PFN_RtlCaptureContext)(void (*)(void))GetProcAddress(hKernel32, "RtlCaptureContext")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatRtlCaptureContext_Stub;
        }

        __atomic_store_n(&pRtlCaptureContext, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pRtlCaptureContext = NULL;
    PFN_RtlCaptureContext fn = (PFN_RtlCaptureContext)pRtlCaptureContext;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "RtlCaptureContext")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatRtlCaptureContext_Stub;
        }

        InterlockedExchangePointer(&pRtlCaptureContext, resolved);
        fn = (PFN_RtlCaptureContext)resolved;
    }
#endif

    fn(ctx);
}

static __inline LONG NTAPI
CompatNtRaiseException_Stub(PEXCEPTION_RECORD er, PCONTEXT ctx, BOOLEAN firstChance)
{
    (void)er;
    (void)ctx;
    (void)firstChance;
    return (LONG)0xC0000002L;
}

static __inline LONG NTAPI
CompatResolveNtRaiseException(PEXCEPTION_RECORD er, PCONTEXT ctx, BOOLEAN firstChance)
{
    typedef LONG (NTAPI *PFN_NtRaiseException)(PEXCEPTION_RECORD, PCONTEXT, BOOLEAN);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_NtRaiseException pNtRaiseException = NULL;
    PFN_NtRaiseException fn = __atomic_load_n(&pNtRaiseException, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
        PFN_NtRaiseException resolved = hNtdll
            ? (PFN_NtRaiseException)(void (*)(void))GetProcAddress(hNtdll, "NtRaiseException")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatNtRaiseException_Stub;
        }

        __atomic_store_n(&pNtRaiseException, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pNtRaiseException = NULL;
    PFN_NtRaiseException fn = (PFN_NtRaiseException)pNtRaiseException;

    if (fn == NULL) {
        HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
        PVOID resolved = hNtdll
            ? (PVOID)GetProcAddress(hNtdll, "NtRaiseException")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatNtRaiseException_Stub;
        }

        InterlockedExchangePointer(&pNtRaiseException, resolved);
        fn = (PFN_NtRaiseException)resolved;
    }
#endif

    return fn(er, ctx, firstChance);
}

static __inline VOID WINAPI
CompatRaiseFailFastException_Fallback(
    PEXCEPTION_RECORD pExceptionRecord,
    PCONTEXT          pContextRecord,
    DWORD             dwFlags)
{
    EXCEPTION_RECORD localEr;
    CONTEXT          localCtx;
    PEXCEPTION_RECORD er  = pExceptionRecord ? pExceptionRecord : &localEr;
    PCONTEXT          ctx = pContextRecord   ? pContextRecord   : &localCtx;

    if (pExceptionRecord == NULL) {
        ZeroMemory(&localEr, sizeof(localEr));
        er->ExceptionCode = STATUS_FAIL_FAST_EXCEPTION;
        er->ExceptionFlags = EXCEPTION_NONCONTINUABLE;
        er->NumberParameters = 1;
        er->ExceptionInformation[0] = 0;
    }

    if ((dwFlags & FAIL_FAST_GENERATE_EXCEPTION_ADDRESS) != 0) {
        if (er->ExceptionAddress == NULL) {
            er->ExceptionAddress = CompatReturnAddress();
        }
    }

    if (pContextRecord == NULL) {
        ZeroMemory(&localCtx, sizeof(localCtx));
        CompatResolveRtlCaptureContext(&localCtx);
#if defined(_M_IX86) && defined(_MSC_VER)
        if (localCtx.ContextFlags == 0) {
            CompatCaptureContextX86(&localCtx);
        }
#endif
#if defined(_M_X64)
        if (er->ExceptionAddress != NULL) localCtx.Rip = (DWORD64)(ULONG_PTR)er->ExceptionAddress;
#elif defined(_M_IX86)
        if (er->ExceptionAddress != NULL) localCtx.Eip = (DWORD)(ULONG_PTR)er->ExceptionAddress;
#endif
    }

    if (CompatResolveNtRaiseException(er, ctx, FALSE) == (LONG)0xC0000002L) {
        __try {
            RaiseException(er->ExceptionCode,
                           EXCEPTION_NONCONTINUABLE,
                           er->NumberParameters,
                           (er->NumberParameters ? (ULONG_PTR*)er->ExceptionInformation : NULL));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }

    TerminateProcess(GetCurrentProcess(), (UINT)er->ExceptionCode);
}

static __inline VOID WINAPI
CompatRaiseFailFastException(
    PEXCEPTION_RECORD pExceptionRecord,
    PCONTEXT          pContextRecord,
    DWORD             dwFlags)
{
    typedef VOID (WINAPI *PFN_RaiseFailFastException)(PEXCEPTION_RECORD, PCONTEXT, DWORD);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_RaiseFailFastException pRaiseFailFastException = NULL;
    PFN_RaiseFailFastException fn =
        __atomic_load_n(&pRaiseFailFastException, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_RaiseFailFastException resolved = hKernel32
            ? (PFN_RaiseFailFastException)(void (*)(void))GetProcAddress(
                  hKernel32, "RaiseFailFastException")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatRaiseFailFastException_Fallback;
        }

        __atomic_store_n(&pRaiseFailFastException, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pRaiseFailFastException = NULL;
    PFN_RaiseFailFastException fn =
        (PFN_RaiseFailFastException)pRaiseFailFastException;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "RaiseFailFastException")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatRaiseFailFastException_Fallback;
        }

        InterlockedExchangePointer(&pRaiseFailFastException, resolved);
        fn = (PFN_RaiseFailFastException)resolved;
    }
#endif

    fn(pExceptionRecord, pContextRecord, dwFlags);
    TerminateProcess(GetCurrentProcess(),
                     pExceptionRecord ? (UINT)pExceptionRecord->ExceptionCode
                                      : (UINT)STATUS_FAIL_FAST_EXCEPTION);
}
// end RaiseFailFastException

LONG WINAPI crash_handler(struct _EXCEPTION_POINTERS* exceptionInfo) {
  DWORD exception_code = exceptionInfo->ExceptionRecord->ExceptionCode;
  VMError::report_and_die(nullptr, exception_code, nullptr, exceptionInfo->ExceptionRecord,
                          exceptionInfo->ContextRecord);
  return EXCEPTION_CONTINUE_SEARCH;
}

void VMError::install_secondary_signal_handler() {
  SetUnhandledExceptionFilter(crash_handler);
}

// Write a hint to the stream in case siginfo relates to a segv/bus error
// and the offending address points into CDS archive.
void VMError::check_failing_cds_access(outputStream* st, const void* siginfo) {
#if INCLUDE_CDS
  if (siginfo && UseSharedSpaces) {
    const EXCEPTION_RECORD* const er = (const EXCEPTION_RECORD*)siginfo;
    if (er->ExceptionCode == EXCEPTION_IN_PAGE_ERROR &&
        er->NumberParameters >= 2) {
      const void* const fault_addr = (const void*) er->ExceptionInformation[1];
      if (fault_addr != nullptr) {
        if (MetaspaceShared::is_in_shared_metaspace(fault_addr)) {
          st->print("Error accessing class data sharing archive. "
            "Mapped file inaccessible during execution, possible disk/network problem.");
        }
      }
    }
  }
#endif
}

// Error reporting cancellation: there is no easy way to implement this on Windows, because we do
// not have an easy way to send signals to threads (aka to cause a win32 Exception in another
// thread). We would need something like "RaiseException(HANDLE thread)"...
void VMError::reporting_started() {}
void VMError::interrupt_reporting_thread() {}

void VMError::raise_fail_fast(void* exrecord, void* context) {
  DWORD flags = (exrecord == nullptr) ? FAIL_FAST_GENERATE_EXCEPTION_ADDRESS : 0;
  CompatRaiseFailFastException(static_cast<PEXCEPTION_RECORD>(exrecord),
                         static_cast<PCONTEXT>(context),
                         flags);
}
