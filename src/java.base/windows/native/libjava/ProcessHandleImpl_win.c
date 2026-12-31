/*
 * Copyright (c) 2014, 2022, Oracle and/or its affiliates. All rights reserved.
 * DO NOT ALTER OR REMOVE COPYRIGHT NOTICES OR THIS FILE HEADER.
 *
 * This code is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 only, as
 * published by the Free Software Foundation.  Oracle designates this
 * particular file as subject to the "Classpath" exception as provided
 * by Oracle in the LICENSE file that accompanied this code.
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


#include "jni.h"
#include "jvm.h"
#include "jni_util.h"
#include "java_lang_ProcessHandleImpl.h"
#include "java_lang_ProcessHandleImpl_Info.h"

#include <windows.h>
#include <tlhelp32.h>
#include <sddl.h>

#ifndef PROCESS_NAME_NATIVE
#define PROCESS_NAME_NATIVE 0x00000001
#endif

static BOOL
CompatDevicePathToWin32Path(LPCWSTR devicePath, LPWSTR outPath, DWORD outCch)
{
    WCHAR drives[512];
    DWORD n;

    if (devicePath == NULL || outPath == NULL || outCch == 0) {
        return FALSE;
    }

    if (_wcsnicmp(devicePath, L"\\Device\\Mup\\", 12) == 0) {
        const WCHAR* tail = devicePath + 12;
        size_t tailLen = wcslen(tail);
        if (2 + tailLen + 1 > (size_t)outCch) {
            return FALSE;
        }
        outPath[0] = L'\\';
        outPath[1] = L'\\';
        memcpy(outPath + 2, tail, (tailLen + 1) * sizeof(WCHAR));
        return TRUE;
    }

    if (_wcsnicmp(devicePath, L"\\Device\\LanmanRedirector\\", 25) == 0) {
        const WCHAR* tail = devicePath + 25;
        size_t tailLen;
        if (tail[0] == L';') {
            const WCHAR* slash = wcschr(tail, L'\\');
            if (slash != NULL) {
                tail = slash + 1;
            }
        }
        tailLen = wcslen(tail);
        if (2 + tailLen + 1 > (size_t)outCch) {
            return FALSE;
        }
        outPath[0] = L'\\';
        outPath[1] = L'\\';
        memcpy(outPath + 2, tail, (tailLen + 1) * sizeof(WCHAR));
        return TRUE;
    }

    n = GetLogicalDriveStringsW((DWORD)(sizeof(drives) / sizeof(drives[0]) - 1), drives);
    if (n == 0 || n >= (DWORD)(sizeof(drives) / sizeof(drives[0]))) {
        return FALSE;
    }

    for (WCHAR* p = drives; *p; p += wcslen(p) + 1) {
        WCHAR drive[3];
        WCHAR dev[512];
        DWORD dn;
        size_t devlen;

        if (p[0] == 0 || p[1] != L':') {
            continue;
        }

        drive[0] = p[0];
        drive[1] = L':';
        drive[2] = 0;

        dn = QueryDosDeviceW(drive, dev, (DWORD)(sizeof(dev) / sizeof(dev[0])));
        if (dn == 0) {
            continue;
        }

        devlen = wcslen(dev);
        if (_wcsnicmp(devicePath, dev, devlen) == 0 &&
            (devicePath[devlen] == L'\\' || devicePath[devlen] == 0)) {

            size_t restlen = wcslen(devicePath + devlen);
            size_t need = 2 + restlen + 1;
            if (need > (size_t)outCch) {
                return FALSE;
            }

            outPath[0] = drive[0];
            outPath[1] = L':';
            memcpy(outPath + 2, devicePath + devlen, (restlen + 1) * sizeof(WCHAR));
            return TRUE;
        }
    }

    return FALSE;
}

static BOOL
CompatWin32PathToDevicePath(LPCWSTR win32Path, LPWSTR outPath, DWORD outCch)
{
    WCHAR drive[3];
    WCHAR dev[512];
    DWORD dn;
    size_t devlen;
    size_t restlen;
    size_t need;

    if (win32Path == NULL || win32Path[0] == 0 || win32Path[1] != L':') {
        return FALSE;
    }

    drive[0] = win32Path[0];
    drive[1] = L':';
    drive[2] = 0;

    dn = QueryDosDeviceW(drive, dev, (DWORD)(sizeof(dev) / sizeof(dev[0])));
    if (dn == 0) {
        return FALSE;
    }

    devlen = wcslen(dev);
    restlen = wcslen(win32Path + 2);
    need = devlen + restlen + 1;
    if (need > (size_t)outCch) {
        return FALSE;
    }

    memcpy(outPath, dev, devlen * sizeof(WCHAR));
    memcpy(outPath + devlen, win32Path + 2, (restlen + 1) * sizeof(WCHAR));
    return TRUE;
}

// QueryFullProcessImageNameW
static __inline BOOL WINAPI
CompatQueryFullProcessImageNameW_Fallback(
    HANDLE hProcess,
    DWORD dwFlags,
    LPWSTR lpExeName,
    PDWORD lpdwSize)
{
    typedef BOOL (WINAPI *PFN_EnumProcessModules)(HANDLE, HMODULE*, DWORD, LPDWORD);
    typedef DWORD (WINAPI *PFN_GetModuleFileNameExW)(HANDLE, HMODULE, LPWSTR, DWORD);
    typedef DWORD (WINAPI *PFN_GetProcessImageFileNameW)(HANDLE, LPWSTR, DWORD);

    static HMODULE hPsapi = NULL;
    static PFN_EnumProcessModules pEnumProcessModules = NULL;
    static PFN_GetModuleFileNameExW pGetModuleFileNameExW = NULL;
    static PFN_GetProcessImageFileNameW pGetProcessImageFileNameW = NULL;
    static volatile LONG psapi_init_state = 0;

    DWORD saved_le;
    DWORD want;
    WCHAR* buf;
    WCHAR* tmp;
    WCHAR* tmp2;
    BOOL ok = FALSE;
    size_t len;

    if (lpdwSize == NULL || lpExeName == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if ((dwFlags & ~PROCESS_NAME_NATIVE) != 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    saved_le = GetLastError();

    if (psapi_init_state != 2) {
        if (InterlockedCompareExchange(&psapi_init_state, 1, 0) == 0) {
            hPsapi = GetModuleHandleW(L"psapi.dll");
            if (hPsapi == NULL) {
                hPsapi = LoadLibraryW(L"psapi.dll");
            }
            if (hPsapi != NULL) {
                pEnumProcessModules = (PFN_EnumProcessModules)
                    GetProcAddress(hPsapi, "EnumProcessModules");
                pGetModuleFileNameExW = (PFN_GetModuleFileNameExW)
                    GetProcAddress(hPsapi, "GetModuleFileNameExW");
                pGetProcessImageFileNameW = (PFN_GetProcessImageFileNameW)
                    GetProcAddress(hPsapi, "GetProcessImageFileNameW");
            }
            InterlockedExchange(&psapi_init_state, 2);
        } else {
            unsigned int spins = 0;
            while (psapi_init_state != 2) {
                if (spins < 32) {
                    spins++;
                    YieldProcessor();
                } else if (!SwitchToThread()) {
                    Sleep(1);
                }
            }
        }
    }

    want = *lpdwSize;
    if (want == 0) {
        *lpdwSize = 1;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    buf = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, 65536 * sizeof(WCHAR));
    if (buf == NULL) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    tmp = buf;
    tmp2 = buf + 32768;
    tmp[0] = 0;
    tmp2[0] = 0;

    if ((dwFlags & PROCESS_NAME_NATIVE) != 0) {
        if (pGetProcessImageFileNameW != NULL) {
            DWORD n = pGetProcessImageFileNameW(hProcess, tmp, 32768);
            if (n != 0 && n < 32768) {
                ok = TRUE;
            }
        }

        if (!ok) {
            if (hProcess == GetCurrentProcess()) {
                DWORD n = GetModuleFileNameW(NULL, tmp2, 32768);
                if (n != 0 && n < 32768) {
                    ok = CompatWin32PathToDevicePath(tmp2, tmp, 32768);
                }
            } else if (pEnumProcessModules != NULL && pGetModuleFileNameExW != NULL) {
                HMODULE hm = NULL;
                DWORD cbNeeded = 0;
                if (pEnumProcessModules(hProcess, &hm, sizeof(hm), &cbNeeded) && hm != NULL) {
                    DWORD n = pGetModuleFileNameExW(hProcess, hm, tmp2, 32768);
                    if (n != 0 && n < 32768) {
                        ok = CompatWin32PathToDevicePath(tmp2, tmp, 32768);
                    }
                }
            }
        }
    } else {
        if (hProcess == GetCurrentProcess()) {
            DWORD n = GetModuleFileNameW(NULL, tmp, 32768);
            if (n != 0 && n < 32768) {
                ok = TRUE;
            }
        } else if (pEnumProcessModules != NULL && pGetModuleFileNameExW != NULL) {
            HMODULE hm = NULL;
            DWORD cbNeeded = 0;
            if (pEnumProcessModules(hProcess, &hm, sizeof(hm), &cbNeeded) && hm != NULL) {
                DWORD n = pGetModuleFileNameExW(hProcess, hm, tmp, 32768);
                if (n != 0 && n < 32768) {
                    ok = TRUE;
                }
            }
        }

        if (!ok && pGetProcessImageFileNameW != NULL) {
            DWORD n = pGetProcessImageFileNameW(hProcess, tmp2, 32768);
            if (n != 0 && n < 32768) {
                ok = CompatDevicePathToWin32Path(tmp2, tmp, 32768);
            }
        }
    }

    if (!ok || tmp[0] == 0) {
        DWORD le = GetLastError();
        HeapFree(GetProcessHeap(), 0, buf);
        if (le == 0) {
            SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        }
        return FALSE;
    }

    len = wcslen(tmp);

    if (want <= (DWORD)len) {
        *lpdwSize = (DWORD)(len + 1);
        HeapFree(GetProcessHeap(), 0, buf);
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    memcpy(lpExeName, tmp, (len + 1) * sizeof(WCHAR));
    *lpdwSize = (DWORD)len;

    HeapFree(GetProcessHeap(), 0, buf);
    SetLastError(saved_le);
    return TRUE;
}

static __inline BOOL WINAPI
CompatQueryFullProcessImageNameW(
    HANDLE hProcess,
    DWORD dwFlags,
    LPWSTR lpExeName,
    PDWORD lpdwSize)
{
    typedef BOOL (WINAPI *PFN_QueryFullProcessImageNameW)(HANDLE, DWORD, LPWSTR, PDWORD);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_QueryFullProcessImageNameW pQueryFullProcessImageNameW = NULL;
    PFN_QueryFullProcessImageNameW fn =
        __atomic_load_n(&pQueryFullProcessImageNameW, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_QueryFullProcessImageNameW resolved = hKernel32
            ? (PFN_QueryFullProcessImageNameW)(void (*)(void))GetProcAddress(
                  hKernel32, "QueryFullProcessImageNameW")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatQueryFullProcessImageNameW_Fallback;
        }

        __atomic_store_n(&pQueryFullProcessImageNameW, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pQueryFullProcessImageNameW = NULL;
    PFN_QueryFullProcessImageNameW fn =
        (PFN_QueryFullProcessImageNameW)pQueryFullProcessImageNameW;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "QueryFullProcessImageNameW")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatQueryFullProcessImageNameW_Fallback;
        }

        InterlockedExchangePointer(&pQueryFullProcessImageNameW, resolved);
        fn = (PFN_QueryFullProcessImageNameW)resolved;
    }
#endif

    return fn(hProcess, dwFlags, lpExeName, lpdwSize);
}
// end QueryFullProcessImageNameW

// OpenProcess
static __inline HANDLE WINAPI
CompatOpenProcess(DWORD dwDesiredAccess, BOOL bInheritHandle, DWORD dwProcessId)
{
    HANDLE h = OpenProcess(dwDesiredAccess, bInheritHandle, dwProcessId);
    if (h == NULL && (dwDesiredAccess & PROCESS_QUERY_LIMITED_INFORMATION) != 0) {
        DWORD err = GetLastError();
        if (err == ERROR_INVALID_PARAMETER || err == ERROR_ACCESS_DENIED) {
            DWORD fallbackAccess = (dwDesiredAccess & ~PROCESS_QUERY_LIMITED_INFORMATION) |
                                   PROCESS_QUERY_INFORMATION;
            HANDLE h2 = OpenProcess(fallbackAccess, bInheritHandle, dwProcessId);
            if (h2 != NULL) {
                return h2;
            }
            if (err != ERROR_INVALID_PARAMETER) {
                SetLastError(err);
            }
        }
    }
    return h;
}
// end OpenProcess

static void getStatInfo(JNIEnv *env, HANDLE handle, jobject jinfo);
static void getCmdlineInfo(JNIEnv *env, HANDLE handle, jobject jinfo);
static void procToUser(JNIEnv *env, HANDLE handle, jobject jinfo);

/**************************************************************
 * Implementation of ProcessHandleImpl_Info native methods.
 */

/* Field id for jString 'command' in java.lang.ProcessHandle.Info */
static jfieldID ProcessHandleImpl_Info_commandID;

/* Field id for jString 'commandLine' in java.lang.ProcessHandleImpl.Info */
static jfieldID ProcessHandleImpl_Info_commandLineID;

/* Field id for jString[] 'arguments' in java.lang.ProcessHandle.Info */
static jfieldID ProcessHandleImpl_Info_argumentsID;

/* Field id for jlong 'totalTime' in java.lang.ProcessHandle.Info */
static jfieldID ProcessHandleImpl_Info_totalTimeID;

/* Field id for jlong 'startTime' in java.lang.ProcessHandle.Info */
static jfieldID ProcessHandleImpl_Info_startTimeID;

/* Field id for jString 'accountName' in java.lang.ProcessHandleImpl.UserPrincipal */
static jfieldID ProcessHandleImpl_Info_userID;

/**************************************************************
 * Static method to initialize field IDs.
 *
 * Class:     java_lang_ProcessHandleImpl_Info
 * Method:    initIDs
 * Signature: ()V
 */
JNIEXPORT void JNICALL
Java_java_lang_ProcessHandleImpl_00024Info_initIDs(JNIEnv *env, jclass clazz) {

    CHECK_NULL(ProcessHandleImpl_Info_commandID = (*env)->GetFieldID(env,
        clazz, "command", "Ljava/lang/String;"));
    CHECK_NULL(ProcessHandleImpl_Info_commandLineID = (*env)->GetFieldID(env,
        clazz, "commandLine", "Ljava/lang/String;"));
    CHECK_NULL(ProcessHandleImpl_Info_argumentsID = (*env)->GetFieldID(env,
        clazz, "arguments", "[Ljava/lang/String;"));
    CHECK_NULL(ProcessHandleImpl_Info_totalTimeID = (*env)->GetFieldID(env,
        clazz, "totalTime", "J"));
    CHECK_NULL(ProcessHandleImpl_Info_startTimeID = (*env)->GetFieldID(env,
        clazz, "startTime", "J"));
    CHECK_NULL(ProcessHandleImpl_Info_userID = (*env)->GetFieldID(env,
        clazz, "user", "Ljava/lang/String;"));
}
/**************************************************************
 * Static method to initialize native.
 *
 * Class:     java_lang_ProcessHandleImpl
 * Method:    initNative
 * Signature: ()V
 */
JNIEXPORT void JNICALL
Java_java_lang_ProcessHandleImpl_initNative(JNIEnv *env, jclass clazz) {
}

/*
 * Block until a child process exits and return its exit code.
 */
JNIEXPORT jint JNICALL
Java_java_lang_ProcessHandleImpl_waitForProcessExit0(JNIEnv* env,
                                                     jclass junk,
                                                     jlong jpid,
                                                     jboolean reapStatus) {
    DWORD pid = (DWORD)jpid;
    DWORD exitValue = -1;
    HANDLE handle = CompatOpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                                      FALSE, pid);
    if (handle == NULL) {
        return exitValue;          // No process with that pid is alive
    }
    do {
        if (!GetExitCodeProcess(handle, &exitValue)) {
            JNU_ThrowByNameWithLastError(env,
                "java/lang/RuntimeException", "GetExitCodeProcess");
            break;
        }
        if (exitValue == STILL_ACTIVE) {
            HANDLE events[2];
            events[0] = handle;
            events[1] = JVM_GetThreadInterruptEvent();

            if (WaitForMultipleObjects(sizeof(events)/sizeof(events[0]), events,
                                       FALSE,    /* Wait for ANY event */
                                       INFINITE) /* Wait forever */
                == WAIT_FAILED) {
                JNU_ThrowByNameWithLastError(env,
                    "java/lang/RuntimeException", "WaitForMultipleObjects");
                break;
            }
        }
    } while (exitValue == STILL_ACTIVE);
    CloseHandle(handle);         // Ignore return code
    return exitValue;
}

/*
 * Returns the pid of the caller.
 *
 * Class:     java_lang_ProcessHandleImpl
 * Method:    getCurrentPid0
 * Signature: ()J
 */
JNIEXPORT jlong JNICALL
Java_java_lang_ProcessHandleImpl_getCurrentPid0(JNIEnv *env, jclass clazz) {
    DWORD  pid = GetCurrentProcessId();
    return (jlong)pid;
}

/*
 * Returns the parent pid of the requested pid.
 *
 * Class:     java_lang_ProcessHandleImpl
 * Method:    parent0
 * Signature: (J)J
 */
JNIEXPORT jlong JNICALL
Java_java_lang_ProcessHandleImpl_parent0(JNIEnv *env,
                                         jclass clazz,
                                         jlong jpid,
                                         jlong startTime) {
    DWORD ppid = 0;
    DWORD wpid = (DWORD)jpid;
    PROCESSENTRY32 pe32;
    HANDLE hProcessSnap;
    jlong start;

    start = Java_java_lang_ProcessHandleImpl_isAlive0(env, clazz, jpid);
    if (start != startTime && start != 0 && startTime != 0) {
        return -1;
    }

    // Take a snapshot of all processes in the system.
    hProcessSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hProcessSnap == INVALID_HANDLE_VALUE) {
        JNU_ThrowByName(env,
            "java/lang/RuntimeException", "snapshot not available");
        return -1;
    }

    // Retrieve information about the first process,
    pe32.dwSize = sizeof (PROCESSENTRY32);
    if (Process32First(hProcessSnap, &pe32)) {
        // Now walk the snapshot of processes, and
        do {
            if (wpid == pe32.th32ProcessID) {
                // The parent PID may be stale if that process has exited
                // and may have been reused.
                // A valid parent's start time is the same or before the child's
                jlong ppStartTime = Java_java_lang_ProcessHandleImpl_isAlive0(env,
                        clazz, pe32.th32ParentProcessID);
                if (ppStartTime > 0 && ppStartTime <= startTime) {
                    ppid = pe32.th32ParentProcessID;
                }
                break;
            }
        } while (Process32Next(hProcessSnap, &pe32));
    } else {
        JNU_ThrowByName(env,
            "java/lang/RuntimeException", "snapshot not available");
        ppid = (DWORD)-1;
    }
    CloseHandle(hProcessSnap); // Ignore return code
    return (jlong)ppid;
}

/*
 * Returns the children of the requested pid and optionally each parent.
 *
 * Class:     java_lang_ProcessHandleImpl
 * Method:    getChildPids
 * Signature: (J[J[J)I
 */
JNIEXPORT jint JNICALL
Java_java_lang_ProcessHandleImpl_getProcessPids0(JNIEnv *env,
                                                 jclass clazz,
                                                 jlong jpid,
                                                 jlongArray jarray,
                                                 jlongArray jparentArray,
                                                 jlongArray jstimesArray) {
    HANDLE hProcessSnap;
    PROCESSENTRY32 pe32;
    DWORD ppid = (DWORD)jpid;
    jlong* pids = NULL;
    jlong* ppids = NULL;
    jlong* stimes = NULL;
    jsize parentArraySize = 0;
    jsize arraySize = 0;
    jsize stimesSize = 0;
    jsize count = 0;

    arraySize = (*env)->GetArrayLength(env, jarray);
    JNU_CHECK_EXCEPTION_RETURN(env, -1);
    if (jparentArray != NULL) {
        parentArraySize = (*env)->GetArrayLength(env, jparentArray);
        JNU_CHECK_EXCEPTION_RETURN(env, -1);

        if (arraySize != parentArraySize) {
            JNU_ThrowIllegalArgumentException(env, "array sizes not equal");
            return 0;
        }
    }
    if (jstimesArray != NULL) {
        stimesSize = (*env)->GetArrayLength(env, jstimesArray);
        JNU_CHECK_EXCEPTION_RETURN(env, -1);

        if (arraySize != stimesSize) {
            JNU_ThrowIllegalArgumentException(env, "array sizes not equal");
            return 0;
        }
    }

    // Take a snapshot of all processes in the system.
    hProcessSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hProcessSnap == INVALID_HANDLE_VALUE) {
        JNU_ThrowByName(env,
            "java/lang/RuntimeException", "snapshot not available");
        return 0;
    }

    // Retrieve information about the first process,
    pe32.dwSize = sizeof (PROCESSENTRY32);
    if (Process32First(hProcessSnap, &pe32)) {
        do { // Block to break out of on Exception
            pids = (*env)->GetLongArrayElements(env, jarray, NULL);
            if (pids == NULL) {
                break;
            }
            if (jparentArray != NULL) {
                ppids = (*env)->GetLongArrayElements(env, jparentArray, NULL);
                if (ppids == NULL) {
                    break;
                }
            }
            if (jstimesArray != NULL) {
                stimes = (*env)->GetLongArrayElements(env, jstimesArray, NULL);
                if (stimes == NULL) {
                    break;
                }
            }
            // Now walk the snapshot of processes, and
            // save information about each process in turn
            do {
                if (ppid == 0 ||
                    (pe32.th32ParentProcessID > 0
                    && (pe32.th32ParentProcessID == ppid))) {
                    if (count < arraySize) {
                        // Only store if it fits
                        pids[count] = (jlong) pe32.th32ProcessID;
                        if (ppids != NULL) {
                            // Store the parentPid
                            ppids[count] = (jlong) pe32.th32ParentProcessID;
                        }
                        if (stimes != NULL) {
                            // Store the process start time
                            stimes[count] =
                                    Java_java_lang_ProcessHandleImpl_isAlive0(env,
                                            clazz, (jlong) pe32.th32ProcessID);
                        }
                    }
                    count++;    // Count to tabulate size needed
                }
            } while (Process32Next(hProcessSnap, &pe32));
        } while (0);

        if (pids != NULL) {
            (*env)->ReleaseLongArrayElements(env, jarray, pids, 0);
        }
        if (ppids != NULL) {
            (*env)->ReleaseLongArrayElements(env, jparentArray, ppids, 0);
        }
        if (stimes != NULL) {
            (*env)->ReleaseLongArrayElements(env, jstimesArray, stimes, 0);
        }
    } else {
        JNU_ThrowByName(env,
            "java/lang/RuntimeException", "snapshot not available");
        count = 0;
    }
    CloseHandle(hProcessSnap);
    // If more pids than array had size for;  count will be greater than array size
    return (jint)count;
}

/**
 * Assemble a 64 bit value from two 32 bit values.
 */
static jlong jlong_from(jint high, jint low) {
    jlong result = 0;
    result = ((jlong)high << 32) | ((0x000000000ffffffff) & (jlong)low);
    return result;
}

/*
 * Get the start time in ms from 1970 from the handle.
 */
static jlong getStartTime(HANDLE handle) {
    FILETIME CreationTime, ExitTime, KernelTime, UserTime;
    if (GetProcessTimes(handle, &CreationTime, &ExitTime, &KernelTime, &UserTime)) {
        jlong start = jlong_from(CreationTime.dwHighDateTime,
                                 CreationTime.dwLowDateTime) / 10000;
        start -= 11644473600000L; // Rebase Epoch from 1601 to 1970
        return start;
    } else {
        return 0;
    }
}

/*
 * Destroy the process.
 *
 * Class:     java_lang_ProcessHandleImpl
 * Method:    destroy0
 * Signature: (Z)V
 */
JNIEXPORT jboolean JNICALL
Java_java_lang_ProcessHandleImpl_destroy0(JNIEnv *env,
                                          jclass clazz,
                                          jlong jpid,
                                          jlong startTime,
                                          jboolean force) {
    DWORD pid = (DWORD)jpid;
    jboolean ret = JNI_FALSE;
    HANDLE handle = CompatOpenProcess(PROCESS_TERMINATE | THREAD_QUERY_INFORMATION
                                      | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (handle != NULL) {
        jlong start = getStartTime(handle);
        if (start == startTime || startTime == 0) {
            ret = TerminateProcess(handle, 1) ? JNI_TRUE : JNI_FALSE;
        }
        CloseHandle(handle);         // Ignore return code
    }
    return ret;
}

 /*
 * Check if a process is alive.
 * Return the start time (ms since 1970) if it is available.
 * If the start time is not available return 0.
 * If the pid is invalid, return -1.
 *
 * Class:     java_lang_ProcessHandleImpl
 * Method:    isAlive0
 * Signature: (J)J
 */
JNIEXPORT jlong JNICALL
Java_java_lang_ProcessHandleImpl_isAlive0(JNIEnv *env, jclass clazz, jlong jpid) {
    DWORD pid = (DWORD)jpid;

    jlong ret = -1;
    HANDLE handle =
        CompatOpenProcess(THREAD_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION,
                          FALSE, pid);
    if (handle != NULL) {
        DWORD dwExitStatus;

        GetExitCodeProcess(handle, &dwExitStatus);
        if (dwExitStatus == STILL_ACTIVE) {
            ret = getStartTime(handle);
        } else {
            ret = -1;
        }
        CloseHandle(handle); // Ignore return code
   }
   return ret;
}

/*
 * Fill in the Info object from the OS information about the process.
 *
 * Class:     java_lang_ProcessHandleImpl
 * Method:    info0
 * Signature: (J)V
 */
JNIEXPORT void JNICALL
Java_java_lang_ProcessHandleImpl_00024Info_info0(JNIEnv *env,
                                                 jobject jinfo,
                                                 jlong jpid) {
    DWORD pid = (DWORD)jpid;
    HANDLE handle =
        CompatOpenProcess(THREAD_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION,
                          FALSE, pid);
    if (handle == NULL) {
        return;
    }
    getStatInfo(env, handle, jinfo);
    getCmdlineInfo(env, handle, jinfo);
    procToUser(env, handle, jinfo);

    CloseHandle(handle);                // Ignore return code
}

/**
 * Read /proc/<pid>/stat and fill in the fields of the Info object.
 * The executable name, plus the user, system, and start times are gathered.
 */
static void getStatInfo(JNIEnv *env, HANDLE handle, jobject jinfo) {
    FILETIME CreationTime;
    FILETIME ExitTime;
    FILETIME KernelTime;
    FILETIME UserTime;
    jlong userTime;             // nanoseconds
    jlong totalTime;            // nanoseconds
    jlong startTime;            // nanoseconds
    UserTime.dwHighDateTime = 0;
    UserTime.dwLowDateTime = 0;
    KernelTime.dwHighDateTime = 0;
    KernelTime.dwLowDateTime = 0;
    CreationTime.dwHighDateTime = 0;
    CreationTime.dwLowDateTime = 0;

    if (GetProcessTimes(handle, &CreationTime, &ExitTime, &KernelTime, &UserTime)) {
        userTime = jlong_from(UserTime.dwHighDateTime, UserTime.dwLowDateTime);
        totalTime = jlong_from( KernelTime.dwHighDateTime, KernelTime.dwLowDateTime);
        totalTime = (totalTime + userTime) * 100;  // convert sum to nano-seconds

        startTime = jlong_from(CreationTime.dwHighDateTime,
                               CreationTime.dwLowDateTime) / 10000;
        startTime -= 11644473600000L; // Rebase Epoch from 1601 to 1970

        (*env)->SetLongField(env, jinfo,
                             ProcessHandleImpl_Info_totalTimeID, totalTime);
        JNU_CHECK_EXCEPTION(env);
        (*env)->SetLongField(env, jinfo,
                             ProcessHandleImpl_Info_startTimeID, startTime);
        JNU_CHECK_EXCEPTION(env);
    }
}

static void getCmdlineInfo(JNIEnv *env, HANDLE handle, jobject jinfo) {
    WCHAR exeName[1024];
    WCHAR *longPath;
    DWORD bufsize = sizeof(exeName)/sizeof(WCHAR);
    jstring commandObj = NULL;

    if (CompatQueryFullProcessImageNameW(handle, 0,  exeName, &bufsize)) {
        commandObj = (*env)->NewString(env, (const jchar *)exeName,
                                       (jsize)wcslen(exeName));
    } else if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        bufsize = 32768;
        longPath = (WCHAR*)malloc(bufsize * sizeof(WCHAR));
        if (longPath != NULL) {
            if (CompatQueryFullProcessImageNameW(handle, 0, longPath, &bufsize)) {
                commandObj = (*env)->NewString(env, (const jchar *)longPath,
                                               (jsize)wcslen(longPath));
            }
            free(longPath);
        }
    }
    CHECK_NULL(commandObj);
    (*env)->SetObjectField(env, jinfo,
                           ProcessHandleImpl_Info_commandID, commandObj);
}

static void procToUser(JNIEnv *env, HANDLE handle, jobject jinfo) {
#define TOKEN_LEN 256
    DWORD token_len = TOKEN_LEN;
    char token_buf[TOKEN_LEN];
    TOKEN_USER *token_user = (TOKEN_USER*)token_buf;
    HANDLE tokenHandle;
    WCHAR domain[255 + 1 + 255 + 1];    // large enough to concat with '/' and name
    WCHAR name[255 + 1];
    DWORD domainLen = sizeof(domain) - sizeof(name);
    DWORD nameLen = sizeof(name);
    SID_NAME_USE use;
    jstring s;
    int ret;

    if (!OpenProcessToken(handle, TOKEN_READ, &tokenHandle)) {
        return;
    }

    ret = GetTokenInformation(tokenHandle, TokenUser, token_user,
                              token_len, &token_len);
    CloseHandle(tokenHandle);           // always close handle
    if (!ret) {
        JNU_ThrowByNameWithLastError(env,
            "java/lang/RuntimeException", "GetTokenInformation");
        return;
    }

    if (LookupAccountSidW(NULL, token_user->User.Sid, &name[0], &nameLen,
                          &domain[0], &domainLen, &use) == 0) {
        // Name not available, convert to a String
        LPWSTR str;
        if (ConvertSidToStringSidW(token_user->User.Sid, &str) == 0) {
            return;
        }
        s = (*env)->NewString(env, (const jchar *)str, (jsize)wcslen(str));
        LocalFree(str);
    } else {
        wcscat(domain, L"\\");
        wcscat(domain, name);
        s = (*env)->NewString(env, (const jchar *)domain, (jsize)wcslen(domain));
    }
    CHECK_NULL(s);
    (*env)->SetObjectField(env, jinfo, ProcessHandleImpl_Info_userID, s);
}
