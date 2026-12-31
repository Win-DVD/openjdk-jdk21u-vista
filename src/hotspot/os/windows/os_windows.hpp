/*
 * Copyright (c) 1997, 2023, Oracle and/or its affiliates. All rights reserved.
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

#ifndef OS_WINDOWS_OS_WINDOWS_HPP
#define OS_WINDOWS_OS_WINDOWS_HPP

#include "runtime/os.hpp"

// Condition Variable API stuff
#if !defined(_WIN32_WINNT) || (_WIN32_WINNT < 0x0600)
#ifndef COMPAT_CV_DEFINED
#define COMPAT_CV_DEFINED
typedef struct _RTL_CONDITION_VARIABLE {
    PVOID Ptr;
} RTL_CONDITION_VARIABLE, *PRTL_CONDITION_VARIABLE;
typedef RTL_CONDITION_VARIABLE CONDITION_VARIABLE, *PCONDITION_VARIABLE;
#ifndef CONDITION_VARIABLE_INIT
#define CONDITION_VARIABLE_INIT {0}
#endif
#endif
#endif

typedef struct _COMPAT_CV_NODE {
    struct _COMPAT_CV_NODE *prev;
    struct _COMPAT_CV_NODE *next;
    HANDLE event;
    int woken;
} COMPAT_CV_NODE;

static __inline COMPAT_CV_NODE *
CompatCvLock(PCONDITION_VARIABLE cv)
{
    unsigned int spins = 0;

    for (;;) {
        ULONG_PTR cur = (ULONG_PTR)InterlockedCompareExchangePointer(&cv->Ptr, NULL, NULL);
        while ((cur & (ULONG_PTR)1) == 0) {
            ULONG_PTR prev = (ULONG_PTR)InterlockedCompareExchangePointer(
                &cv->Ptr, (PVOID)(cur | (ULONG_PTR)1), (PVOID)cur);
            if (prev == cur) {
                return (COMPAT_CV_NODE *)cur;
            }
            cur = prev;
        }
        if (spins < 32) {
            spins++;
            YieldProcessor();
        } else if (!SwitchToThread()) {
            Sleep(1);
        }
    }
}

static __inline void
CompatCvUnlock(PCONDITION_VARIABLE cv, COMPAT_CV_NODE *head)
{
    InterlockedExchangePointer(&cv->Ptr, (PVOID)head);
}

// InitializeConditionVariable
static __inline VOID WINAPI
CompatInitializeConditionVariable_Fallback(PCONDITION_VARIABLE ConditionVariable)
{
    if (ConditionVariable != NULL) {
        ConditionVariable->Ptr = NULL;
    }
}

static __inline VOID WINAPI
CompatInitializeConditionVariable(PCONDITION_VARIABLE ConditionVariable)
{
    typedef VOID (WINAPI *PFN_InitializeConditionVariable)(PCONDITION_VARIABLE);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_InitializeConditionVariable pInitializeConditionVariable = NULL;
    PFN_InitializeConditionVariable fn =
        __atomic_load_n(&pInitializeConditionVariable, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_InitializeConditionVariable resolved = hKernel32
            ? (PFN_InitializeConditionVariable)(void (*)(void))GetProcAddress(
                  hKernel32, "InitializeConditionVariable")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatInitializeConditionVariable_Fallback;
        }

        __atomic_store_n(&pInitializeConditionVariable, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pInitializeConditionVariable = NULL;
    PFN_InitializeConditionVariable fn =
        (PFN_InitializeConditionVariable)pInitializeConditionVariable;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "InitializeConditionVariable")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatInitializeConditionVariable_Fallback;
        }

        InterlockedExchangePointer(&pInitializeConditionVariable, resolved);
        fn = (PFN_InitializeConditionVariable)resolved;
    }
#endif

    fn(ConditionVariable);
}
// end InitializeConditionVariable

// WakeConditionVariable
static __inline VOID WINAPI
CompatWakeConditionVariable_Fallback(PCONDITION_VARIABLE ConditionVariable)
{
    COMPAT_CV_NODE *head;

    if (ConditionVariable == NULL) {
        return;
    }

    if (InterlockedCompareExchangePointer(&ConditionVariable->Ptr, NULL, NULL) == NULL) {
        return;
    }

    head = CompatCvLock(ConditionVariable);
    if (head != NULL) {
        COMPAT_CV_NODE *node = head;
        head = node->next;
        if (head != NULL) {
            head->prev = NULL;
        }
        node->prev = NULL;
        node->next = NULL;
        node->woken = 1;
        SetEvent(node->event);
    }
    CompatCvUnlock(ConditionVariable, head);
}

static __inline VOID WINAPI
CompatWakeConditionVariable(PCONDITION_VARIABLE ConditionVariable)
{
    typedef VOID (WINAPI *PFN_WakeConditionVariable)(PCONDITION_VARIABLE);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_WakeConditionVariable pWakeConditionVariable = NULL;
    PFN_WakeConditionVariable fn =
        __atomic_load_n(&pWakeConditionVariable, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_WakeConditionVariable resolved = hKernel32
            ? (PFN_WakeConditionVariable)(void (*)(void))GetProcAddress(
                  hKernel32, "WakeConditionVariable")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatWakeConditionVariable_Fallback;
        }

        __atomic_store_n(&pWakeConditionVariable, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pWakeConditionVariable = NULL;
    PFN_WakeConditionVariable fn =
        (PFN_WakeConditionVariable)pWakeConditionVariable;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "WakeConditionVariable")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatWakeConditionVariable_Fallback;
        }

        InterlockedExchangePointer(&pWakeConditionVariable, resolved);
        fn = (PFN_WakeConditionVariable)resolved;
    }
#endif

    fn(ConditionVariable);
}
// end WakeConditionVariable

// WakeAllConditionVariable
static __inline VOID WINAPI
CompatWakeAllConditionVariable_Fallback(PCONDITION_VARIABLE ConditionVariable)
{
    COMPAT_CV_NODE *node;

    if (ConditionVariable == NULL) {
        return;
    }

    if (InterlockedCompareExchangePointer(&ConditionVariable->Ptr, NULL, NULL) == NULL) {
        return;
    }

    node = CompatCvLock(ConditionVariable);
    while (node != NULL) {
        COMPAT_CV_NODE *next = node->next;
        node->prev = NULL;
        node->next = NULL;
        node->woken = 1;
        SetEvent(node->event);
        node = next;
    }
    CompatCvUnlock(ConditionVariable, NULL);
}

static __inline VOID WINAPI
CompatWakeAllConditionVariable(PCONDITION_VARIABLE ConditionVariable)
{
    typedef VOID (WINAPI *PFN_WakeAllConditionVariable)(PCONDITION_VARIABLE);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_WakeAllConditionVariable pWakeAllConditionVariable = NULL;
    PFN_WakeAllConditionVariable fn =
        __atomic_load_n(&pWakeAllConditionVariable, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_WakeAllConditionVariable resolved = hKernel32
            ? (PFN_WakeAllConditionVariable)(void (*)(void))GetProcAddress(
                  hKernel32, "WakeAllConditionVariable")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatWakeAllConditionVariable_Fallback;
        }

        __atomic_store_n(&pWakeAllConditionVariable, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pWakeAllConditionVariable = NULL;
    PFN_WakeAllConditionVariable fn =
        (PFN_WakeAllConditionVariable)pWakeAllConditionVariable;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "WakeAllConditionVariable")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatWakeAllConditionVariable_Fallback;
        }

        InterlockedExchangePointer(&pWakeAllConditionVariable, resolved);
        fn = (PFN_WakeAllConditionVariable)resolved;
    }
#endif

    fn(ConditionVariable);
}
// end WakeAllConditionVariable

// SleepConditionVariableCS
static __inline BOOL WINAPI
CompatSleepConditionVariableCS_Fallback(
    PCONDITION_VARIABLE ConditionVariable,
    PCRITICAL_SECTION CriticalSection,
    DWORD dwMilliseconds)
{
    COMPAT_CV_NODE node;
    COMPAT_CV_NODE *head;
    DWORD waitResult;
    DWORD waitError = ERROR_SUCCESS;
    int wasWoken;

    if (ConditionVariable == NULL || CriticalSection == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (dwMilliseconds == 0) {
        LeaveCriticalSection(CriticalSection);
        EnterCriticalSection(CriticalSection);
        SetLastError(ERROR_TIMEOUT);
        return FALSE;
    }

    node.event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (node.event == NULL) {
        return FALSE;
    }
    node.woken = 0;

    head = CompatCvLock(ConditionVariable);
    node.prev = NULL;
    node.next = head;
    if (head != NULL) {
        head->prev = &node;
    }
    CompatCvUnlock(ConditionVariable, &node);

    LeaveCriticalSection(CriticalSection);

    waitResult = WaitForSingleObject(node.event, dwMilliseconds);
    if (waitResult == WAIT_FAILED) {
        waitError = GetLastError();
    }

    head = CompatCvLock(ConditionVariable);
    wasWoken = node.woken;
    if (!wasWoken) {
        if (node.prev != NULL) {
            node.prev->next = node.next;
        } else {
            head = node.next;
        }
        if (node.next != NULL) {
            node.next->prev = node.prev;
        }
    }
    CompatCvUnlock(ConditionVariable, head);

    CloseHandle(node.event);
    EnterCriticalSection(CriticalSection);

    if (wasWoken || waitResult == WAIT_OBJECT_0) {
        return TRUE;
    }
    if (waitResult == WAIT_TIMEOUT) {
        SetLastError(ERROR_TIMEOUT);
    } else if (waitResult == WAIT_FAILED) {
        SetLastError(waitError);
    }
    return FALSE;
}

static __inline BOOL WINAPI
CompatSleepConditionVariableCS(
    PCONDITION_VARIABLE ConditionVariable,
    PCRITICAL_SECTION CriticalSection,
    DWORD dwMilliseconds)
{
    typedef BOOL (WINAPI *PFN_SleepConditionVariableCS)(
        PCONDITION_VARIABLE, PCRITICAL_SECTION, DWORD);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_SleepConditionVariableCS pSleepConditionVariableCS = NULL;
    PFN_SleepConditionVariableCS fn =
        __atomic_load_n(&pSleepConditionVariableCS, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_SleepConditionVariableCS resolved = hKernel32
            ? (PFN_SleepConditionVariableCS)(void (*)(void))GetProcAddress(
                  hKernel32, "SleepConditionVariableCS")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatSleepConditionVariableCS_Fallback;
        }

        __atomic_store_n(&pSleepConditionVariableCS, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pSleepConditionVariableCS = NULL;
    PFN_SleepConditionVariableCS fn =
        (PFN_SleepConditionVariableCS)pSleepConditionVariableCS;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "SleepConditionVariableCS")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatSleepConditionVariableCS_Fallback;
        }

        InterlockedExchangePointer(&pSleepConditionVariableCS, resolved);
        fn = (PFN_SleepConditionVariableCS)resolved;
    }
#endif

    return fn(ConditionVariable, CriticalSection, dwMilliseconds);
}
// end SleepConditionVariableCS
// end Condition Variable API stuff

// Win32_OS defines the interface to windows operating systems

class outputStream;
class Thread;

typedef void (*signal_handler_t)(int);

class os::win32 {
  friend class os;

 protected:
  static int                       _processor_type;
  static int                       _processor_level;
  static physical_memory_size_type _physical_memory;
  static bool                      _is_windows_server;
  static bool                      _has_exit_bug;
  static bool                      _processor_group_warning_displayed;
  static bool                      _job_object_processor_group_warning_displayed;

  static int                       _major_version;
  static int                       _minor_version;
  static int                       _build_number;
  static int                       _build_minor;

  static void print_windows_version(outputStream* st);
  static void print_uptime_info(outputStream* st);

  static bool platform_print_native_stack(outputStream* st, const void* context,
                                          char *buf, int buf_size, address& lastpc);

  static bool register_code_area(char *low, char *high);

 public:
  // Windows-specific interface:
  static void   initialize_system_info();
  static void   setmode_streams();
  static bool   is_windows_11_or_greater();
  static bool   is_windows_server_2022_or_greater();
  static bool   request_lock_memory_privilege();
  static size_t large_page_init_decide_size();
  static int windows_major_version() {
    assert(_major_version > 0, "windows version not initialized.");
    return _major_version;
  }
  static int windows_minor_version() {
    assert(_major_version > 0, "windows version not initialized.");
    return _minor_version;
  }
  static int windows_build_number() {
    assert(_major_version > 0, "windows version not initialized.");
    return _build_number;
  }
  static int windows_build_minor() {
    assert(_major_version > 0, "windows version not initialized.");
    return _build_minor;
  }

  static void set_processor_group_warning_displayed(bool displayed)  {
    _processor_group_warning_displayed = displayed;
  }
  static bool processor_group_warning_displayed() {
    return _processor_group_warning_displayed;
  }
  static void set_job_object_processor_group_warning_displayed(bool displayed)  {
    _job_object_processor_group_warning_displayed = displayed;
  }
  static bool job_object_processor_group_warning_displayed() {
    return _job_object_processor_group_warning_displayed;
  }

  // Processor info as provided by NT
  static int processor_type()  { return _processor_type;  }
  static int processor_level() {
    return _processor_level;
  }
  static bool available_memory(physical_memory_size_type& value);
  static bool free_memory(physical_memory_size_type& value);
  static physical_memory_size_type physical_memory() { return _physical_memory; }

  // load dll from Windows system directory or Windows directory
  static HINSTANCE load_Windows_dll(const char* name, char *ebuf, int ebuflen);

 private:
  // The handler passed to _beginthreadex().
  // Called with the associated Thread* as the argument.
  static unsigned __stdcall thread_native_entry(void*);

  enum Ept { EPT_THREAD, EPT_PROCESS, EPT_PROCESS_DIE };
  // Wrapper around _endthreadex(), exit() and _exit()
  static int exit_process_or_thread(Ept what, int exit_code);

  static void initialize_performance_counter();
  static void initialize_windows_version();
  static DWORD active_processors_in_job_object(DWORD* active_processor_groups = nullptr);

 public:
  // Generic interface:

  // Tells whether this is a server version of Windows
  static bool is_windows_server() { return _is_windows_server; }

  // Tells whether there can be the race bug during process exit on this platform
  static bool has_exit_bug() { return _has_exit_bug; }

  // Read the headers for the executable that started the current process into
  // the structure passed in (see winnt.h).
  static void read_executable_headers(PIMAGE_NT_HEADERS);

  static bool get_frame_at_stack_banging_point(JavaThread* thread,
                          struct _EXCEPTION_POINTERS* exceptionInfo,
                          address pc, frame* fr);

  struct mapping_info_t {
    // Start of allocation (AllocationBase)
    address base;
    // Total size of allocation over all regions
    size_t size;
    // Total committed size
    size_t committed_size;
    // Number of regions
    int regions;
  };
  // Given an address p which points into an area allocated with VirtualAlloc(),
  // return information about that area.
  static bool find_mapping(address p, mapping_info_t* mapping_info);

#ifndef _WIN64
  // A wrapper to install a structured exception handler for fast JNI accessors.
  static address fast_jni_accessor_wrapper(BasicType);
#endif

  // Fast access to current thread
protected:
  static int _thread_ptr_offset;
private:
  static void initialize_thread_ptr_offset();
public:
  static inline void set_thread_ptr_offset(int offset) {
    _thread_ptr_offset = offset;
  }
  static inline int get_thread_ptr_offset() { return _thread_ptr_offset; }

  // signal support
  static void* install_signal_handler(int sig, signal_handler_t handler);
  static void* user_handler();
};

#endif // OS_WINDOWS_OS_WINDOWS_HPP
