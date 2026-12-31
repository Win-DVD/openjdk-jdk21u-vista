/*
 * Copyright (c) 2001, 2023, Oracle and/or its affiliates. All rights reserved.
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
#include "runtime/atomic.hpp"
#include "runtime/javaThread.hpp"
#include "runtime/threadCritical.hpp"

// OS-includes here
# include <windows.h>
# include <winbase.h>

// InitOnceExecuteOnce
#if !defined(_WIN32_WINNT) || (_WIN32_WINNT < 0x0600)
#ifndef COMPAT_INIT_ONCE_DEFINED
#define COMPAT_INIT_ONCE_DEFINED
typedef union _RTL_RUN_ONCE {
    PVOID Ptr;
} RTL_RUN_ONCE, *PRTL_RUN_ONCE;
typedef RTL_RUN_ONCE INIT_ONCE, *PINIT_ONCE, *LPINIT_ONCE;
typedef BOOL (WINAPI *PINIT_ONCE_FN)(PINIT_ONCE InitOnce, PVOID Parameter, PVOID *Context);
#ifndef INIT_ONCE_STATIC_INIT
#define INIT_ONCE_STATIC_INIT {0}
#endif
#endif
#endif

static __inline ULONG_PTR
CompatInitOnceLoadAcquire(PINIT_ONCE InitOnce)
{
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    return (ULONG_PTR)__atomic_load_n(&InitOnce->Ptr, __ATOMIC_ACQUIRE);
#else
    return (ULONG_PTR)(*(PVOID volatile *)&InitOnce->Ptr);
#endif
}

static __inline BOOL WINAPI
CompatInitOnceExecuteOnce_Fallback(
    PINIT_ONCE InitOnce,
    PINIT_ONCE_FN InitFn,
    PVOID Parameter,
    LPVOID *Context)
{
    unsigned int spins = 0;

    if (InitOnce == NULL || InitFn == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    for (;;) {
        ULONG_PTR val = CompatInitOnceLoadAcquire(InitOnce);

        switch (val & (ULONG_PTR)3) {
        case 2:
            if (Context != NULL) {
                *Context = (PVOID)(val & ~(ULONG_PTR)3);
            }
            return TRUE;

        case 0:
            if (val != 0) {
                SetLastError(ERROR_INVALID_PARAMETER);
                return FALSE;
            }
            if (InterlockedCompareExchangePointer(
                    &InitOnce->Ptr, (PVOID)(ULONG_PTR)1, NULL) == NULL) {
                PVOID ctx = NULL;
                BOOL ok = InitFn(InitOnce, Parameter, &ctx);

                if (ok) {
                    if (((ULONG_PTR)ctx & (ULONG_PTR)3) != 0) {
                        InterlockedExchangePointer(&InitOnce->Ptr, NULL);
                        SetLastError(ERROR_INVALID_PARAMETER);
                        return FALSE;
                    }
                    InterlockedExchangePointer(
                        &InitOnce->Ptr, (PVOID)((ULONG_PTR)ctx | (ULONG_PTR)2));
                    if (Context != NULL) {
                        *Context = ctx;
                    }
                    return TRUE;
                } else {
                    DWORD err = GetLastError();
                    InterlockedExchangePointer(&InitOnce->Ptr, NULL);
                    SetLastError(err != ERROR_SUCCESS ? err : ERROR_GEN_FAILURE);
                    return FALSE;
                }
            }
            break;

        case 1:
            if (val != 1) {
                SetLastError(ERROR_INVALID_PARAMETER);
                return FALSE;
            }
            if (spins < 32) {
                spins++;
                YieldProcessor();
            } else if (!SwitchToThread()) {
                Sleep(1);
            }
            break;

        default:
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
    }
}

static __inline BOOL WINAPI
CompatInitOnceExecuteOnce(
    PINIT_ONCE InitOnce,
    PINIT_ONCE_FN InitFn,
    PVOID Parameter,
    LPVOID *Context)
{
    typedef BOOL (WINAPI *PFN_InitOnceExecuteOnce)(
        PINIT_ONCE, PINIT_ONCE_FN, PVOID, LPVOID *);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_InitOnceExecuteOnce pInitOnceExecuteOnce = NULL;
    PFN_InitOnceExecuteOnce fn =
        __atomic_load_n(&pInitOnceExecuteOnce, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_InitOnceExecuteOnce resolved = hKernel32
            ? (PFN_InitOnceExecuteOnce)(void (*)(void))GetProcAddress(
                  hKernel32, "InitOnceExecuteOnce")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatInitOnceExecuteOnce_Fallback;
        }

        __atomic_store_n(&pInitOnceExecuteOnce, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pInitOnceExecuteOnce = NULL;
    PFN_InitOnceExecuteOnce fn =
        (PFN_InitOnceExecuteOnce)pInitOnceExecuteOnce;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "InitOnceExecuteOnce")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatInitOnceExecuteOnce_Fallback;
        }

        InterlockedExchangePointer(&pInitOnceExecuteOnce, resolved);
        fn = (PFN_InitOnceExecuteOnce)resolved;
    }
#endif

    return fn(InitOnce, InitFn, Parameter, Context);
}
// end InitOnceExecuteOnce

//
// See threadCritical.hpp for details of this class.
//

static INIT_ONCE initialized = INIT_ONCE_STATIC_INIT;
static int lock_count = 0;
static HANDLE lock_event;
static DWORD lock_owner = 0;

//
// Note that Microsoft's critical region code contains a race
// condition, and is not suitable for use. A thread holding the
// critical section cannot safely suspend a thread attempting
// to enter the critical region. The failure mode is that both
// threads are permanently suspended.
//
// I experiemented with the use of ordinary windows mutex objects
// and found them ~30 times slower than the critical region code.
//

static BOOL WINAPI initialize(PINIT_ONCE InitOnce, PVOID Parameter, PVOID *Context) {
  lock_event = CreateEvent(nullptr, false, true, nullptr);
  assert(lock_event != nullptr, "unexpected return value from CreateEvent");
  return true;
}

ThreadCritical::ThreadCritical() {
  CompatInitOnceExecuteOnce(&initialized, &initialize, nullptr, nullptr);

  DWORD current_thread = GetCurrentThreadId();
  if (lock_owner != current_thread) {
    // Grab the lock before doing anything.
    DWORD ret = WaitForSingleObject(lock_event,  INFINITE);
    assert(ret == WAIT_OBJECT_0, "unexpected return value from WaitForSingleObject");
    lock_owner = current_thread;
  }
  // Atomicity isn't required. Bump the recursion count.
  lock_count++;
}

ThreadCritical::~ThreadCritical() {
  assert(lock_owner == GetCurrentThreadId(), "unlock attempt by wrong thread");
  assert(lock_count >= 0, "Attempt to unlock when already unlocked");

  lock_count--;
  if (lock_count == 0) {
    // We're going to unlock
    lock_owner = 0;
    // No lost wakeups, lock_event stays signaled until reset.
    DWORD ret = SetEvent(lock_event);
    assert(ret != 0, "unexpected return value from SetEvent");
  }
}
