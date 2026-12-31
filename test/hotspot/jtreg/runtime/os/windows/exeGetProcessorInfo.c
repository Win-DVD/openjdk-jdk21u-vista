/*
 * Copyright (c) 2024, Oracle and/or its affiliates. All rights reserved.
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
 */

#include <Windows.h>
#include <malloc.h>
#include <versionhelpers.h>
#include <stdio.h>

// GetActiveProcessorCount
static __inline DWORD WINAPI
CompatGetActiveProcessorCount_Fallback(WORD GroupNumber)
{
    DWORD saved_le = GetLastError();

    if (GroupNumber == ALL_PROCESSOR_GROUPS || GroupNumber == 0) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        SetLastError(saved_le);
        return si.dwNumberOfProcessors;
    }

    SetLastError(ERROR_INVALID_PARAMETER);
    return 0;
}

static __inline DWORD WINAPI
CompatGetActiveProcessorCount(WORD GroupNumber)
{
    typedef DWORD (WINAPI *PFN_GetActiveProcessorCount)(WORD);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_GetActiveProcessorCount pGetActiveProcessorCount = NULL;
    PFN_GetActiveProcessorCount fn =
        __atomic_load_n(&pGetActiveProcessorCount, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_GetActiveProcessorCount resolved = hKernel32
            ? (PFN_GetActiveProcessorCount)(void (*)(void))GetProcAddress(
                  hKernel32, "GetActiveProcessorCount")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatGetActiveProcessorCount_Fallback;
        }

        __atomic_store_n(&pGetActiveProcessorCount, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pGetActiveProcessorCount = NULL;
    PFN_GetActiveProcessorCount fn =
        (PFN_GetActiveProcessorCount)pGetActiveProcessorCount;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "GetActiveProcessorCount")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatGetActiveProcessorCount_Fallback;
        }

        InterlockedExchangePointer(&pGetActiveProcessorCount, resolved);
        fn = (PFN_GetActiveProcessorCount)resolved;
    }
#endif

    return fn(GroupNumber);
}
// end GetActiveProcessorCount

// GetProcessGroupAffinity
static __inline BOOL WINAPI
CompatGetProcessGroupAffinity_Fallback(
    HANDLE hProcess,
    PUSHORT GroupCount,
    PUSHORT GroupArray)
{
    DWORD saved_le;

    (void)hProcess;

    if (GroupCount == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    saved_le = GetLastError();

    if (GroupArray == NULL || *GroupCount < 1) {
        *GroupCount = 1;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    GroupArray[0] = 0;
    *GroupCount = 1;

    SetLastError(saved_le);
    return TRUE;
}

static __inline BOOL WINAPI
CompatGetProcessGroupAffinity(
    HANDLE hProcess,
    PUSHORT GroupCount,
    PUSHORT GroupArray)
{
    typedef BOOL (WINAPI *PFN_GetProcessGroupAffinity)(HANDLE, PUSHORT, PUSHORT);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_GetProcessGroupAffinity pGetProcessGroupAffinity = NULL;
    PFN_GetProcessGroupAffinity fn =
        __atomic_load_n(&pGetProcessGroupAffinity, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_GetProcessGroupAffinity resolved = hKernel32
            ? (PFN_GetProcessGroupAffinity)(void (*)(void))GetProcAddress(
                  hKernel32, "GetProcessGroupAffinity")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatGetProcessGroupAffinity_Fallback;
        }

        __atomic_store_n(&pGetProcessGroupAffinity, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pGetProcessGroupAffinity = NULL;
    PFN_GetProcessGroupAffinity fn =
        (PFN_GetProcessGroupAffinity)pGetProcessGroupAffinity;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "GetProcessGroupAffinity")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatGetProcessGroupAffinity_Fallback;
        }

        InterlockedExchangePointer(&pGetProcessGroupAffinity, resolved);
        fn = (PFN_GetProcessGroupAffinity)resolved;
    }
#endif

    return fn(hProcess, GroupCount, GroupArray);
}
// end GetProcessGroupAffinity

int main()
{
  DWORD active_processor_count = CompatGetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  if (active_processor_count == 0) {
    printf("GetActiveProcessorCount failed with error: %x\n", GetLastError());
    return 1;
  }

  printf("IsWindowsServer: %d\n", IsWindowsServer() ? 1 : 0);
  printf("Active processor count across all processor groups: %d\n", active_processor_count);

  USHORT group_count = 0;

  if (CompatGetProcessGroupAffinity(GetCurrentProcess(), &group_count, NULL) == 0) {
    DWORD last_error = GetLastError();
    if (last_error == ERROR_INSUFFICIENT_BUFFER) {
      if (group_count == 0) {
        printf("Unexpected group count of 0 from GetProcessGroupAffinity.\n");
        return 1;
      }
    } else {
      printf("GetActiveProcessorCount failed with error: %x\n", GetLastError());
      return 1;
    }
  } else {
    printf("Unexpected GetProcessGroupAffinity success result.\n");
    return 1;
  }

  PUSHORT group_array = (PUSHORT)malloc(group_count * sizeof(USHORT));
  if (group_array == NULL) {
    printf("malloc failed.\n");
    return 1;
  }

  printf("Active processors per group: ");
  for (USHORT i=0; i < group_count; i++) {
    DWORD active_processors_in_group = GetActiveProcessorCount(i);
    if (active_processors_in_group == 0) {
      printf("GetActiveProcessorCount(%d) failed with error: %x\n", i, GetLastError());
      return 1;
    }

    printf("%d,", active_processors_in_group);
  }

  free(group_array);
  return 0;
}
