/*
 * Copyright (c) 2000, 2023, Oracle and/or its affiliates. All rights reserved.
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

#include <windows.h>
#include "jni.h"
#include "jni_util.h"
#include "jvm.h"
#include "jlong.h"
#include <io.h>
#include "nio.h"
#include "nio_util.h"
#include "java_lang_Integer.h"
#include "sun_nio_ch_FileDispatcherImpl.h"

#include <Mswsock.h> // Requires Mswsock.lib

// SetFileInformationByHandle
static __inline BOOL WINAPI
CompatSetFileInformationByHandle_Fallback(
    HANDLE hFile,
    FILE_INFO_BY_HANDLE_CLASS FileInformationClass,
    LPVOID lpFileInformation,
    DWORD dwBufferSize)
{
    typedef struct _COMPAT_SFIBH_IO_STATUS_BLOCK {
        LONG Status;
        ULONG_PTR Information;
    } COMPAT_SFIBH_IO_STATUS_BLOCK;
    typedef LONG (NTAPI *PFN_NtSetInformationFile)(
        HANDLE, COMPAT_SFIBH_IO_STATUS_BLOCK*, PVOID, ULONG, ULONG);
    typedef ULONG (WINAPI *PFN_RtlNtStatusToDosError)(LONG);

#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_NtSetInformationFile pNtSetInformationFile = NULL;
    static PFN_RtlNtStatusToDosError pRtlNtStatusToDosError = NULL;
    PFN_NtSetInformationFile fnSet = __atomic_load_n(&pNtSetInformationFile, __ATOMIC_ACQUIRE);
    PFN_RtlNtStatusToDosError fnErr = __atomic_load_n(&pRtlNtStatusToDosError, __ATOMIC_ACQUIRE);

    if (fnSet == NULL) {
        HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
        fnSet = hNtdll
            ? (PFN_NtSetInformationFile)(void (*)(void))GetProcAddress(hNtdll, "NtSetInformationFile")
            : NULL;
        fnErr = hNtdll
            ? (PFN_RtlNtStatusToDosError)(void (*)(void))GetProcAddress(hNtdll, "RtlNtStatusToDosError")
            : NULL;
        __atomic_store_n(&pRtlNtStatusToDosError, fnErr, __ATOMIC_RELEASE);
        __atomic_store_n(&pNtSetInformationFile, fnSet, __ATOMIC_RELEASE);
    }
#else
    static PVOID volatile pNtSetInformationFile = NULL;
    static PVOID volatile pRtlNtStatusToDosError = NULL;
    PFN_NtSetInformationFile fnSet = (PFN_NtSetInformationFile)pNtSetInformationFile;
    PFN_RtlNtStatusToDosError fnErr = (PFN_RtlNtStatusToDosError)pRtlNtStatusToDosError;

    if (fnSet == NULL) {
        HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
        PVOID resolvedSet = hNtdll ? (PVOID)GetProcAddress(hNtdll, "NtSetInformationFile") : NULL;
        PVOID resolvedErr = hNtdll ? (PVOID)GetProcAddress(hNtdll, "RtlNtStatusToDosError") : NULL;
        InterlockedExchangePointer(&pRtlNtStatusToDosError, resolvedErr);
        InterlockedExchangePointer(&pNtSetInformationFile, resolvedSet);
        fnSet = (PFN_NtSetInformationFile)resolvedSet;
        fnErr = (PFN_RtlNtStatusToDosError)resolvedErr;
    }
#endif

    COMPAT_SFIBH_IO_STATUS_BLOCK iosb;
    LARGE_INTEGER newEof;
    LONG status;

    if (hFile == NULL || hFile == INVALID_HANDLE_VALUE || lpFileInformation == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (FileInformationClass != FileEndOfFileInfo) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }

    if (dwBufferSize < (DWORD)sizeof(FILE_END_OF_FILE_INFO)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    newEof = ((const FILE_END_OF_FILE_INFO*)lpFileInformation)->EndOfFile;
    if (newEof.QuadPart < 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (fnSet == NULL) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }

    iosb.Status = 0;
    iosb.Information = 0;
    status = fnSet(hFile, &iosb, &newEof, (ULONG)sizeof(newEof), 20UL);
    if (status == 0x00000103L) {
        WaitForSingleObject(hFile, INFINITE);
        status = iosb.Status;
    }

    if (status >= 0) {
        return TRUE;
    }

    SetLastError(fnErr != NULL ? fnErr(status) : ERROR_GEN_FAILURE);
    return FALSE;
}

static __inline BOOL WINAPI
CompatSetFileInformationByHandle(
    HANDLE hFile,
    FILE_INFO_BY_HANDLE_CLASS FileInformationClass,
    LPVOID lpFileInformation,
    DWORD dwBufferSize)
{
    typedef BOOL (WINAPI *PFN_SetFileInformationByHandle)(
        HANDLE, FILE_INFO_BY_HANDLE_CLASS, LPVOID, DWORD);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_SetFileInformationByHandle pSetFileInformationByHandle = NULL;
    PFN_SetFileInformationByHandle fn =
        __atomic_load_n(&pSetFileInformationByHandle, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_SetFileInformationByHandle resolved = hKernel32
            ? (PFN_SetFileInformationByHandle)(void (*)(void))GetProcAddress(
                  hKernel32, "SetFileInformationByHandle")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatSetFileInformationByHandle_Fallback;
        }

        __atomic_store_n(&pSetFileInformationByHandle, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pSetFileInformationByHandle = NULL;
    PFN_SetFileInformationByHandle fn =
        (PFN_SetFileInformationByHandle)pSetFileInformationByHandle;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "SetFileInformationByHandle")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatSetFileInformationByHandle_Fallback;
        }

        InterlockedExchangePointer(&pSetFileInformationByHandle, resolved);
        fn = (PFN_SetFileInformationByHandle)resolved;
    }
#endif

    return fn(hFile, FileInformationClass, lpFileInformation, dwBufferSize);
}
// end SetFileInformationByHandle

// ReOpenFile
static __inline HANDLE WINAPI
CompatReOpenFile_Fallback(
    HANDLE hOriginalFile,
    DWORD  dwDesiredAccess,
    DWORD  dwShareMode,
    DWORD  dwFlagsAndAttributes)
{
    typedef struct _COMPAT_ROF_UNICODE_STRING {
        USHORT Length;
        USHORT MaximumLength;
        PWSTR  Buffer;
    } COMPAT_ROF_UNICODE_STRING;
    typedef struct _COMPAT_ROF_OBJECT_ATTRIBUTES {
        ULONG Length;
        HANDLE RootDirectory;
        COMPAT_ROF_UNICODE_STRING* ObjectName;
        ULONG Attributes;
        PVOID SecurityDescriptor;
        PVOID SecurityQualityOfService;
    } COMPAT_ROF_OBJECT_ATTRIBUTES;
    typedef struct _COMPAT_ROF_IO_STATUS_BLOCK {
        LONG Status;
        ULONG_PTR Information;
    } COMPAT_ROF_IO_STATUS_BLOCK;
    typedef LONG (NTAPI *PFN_NtCreateFile)(
        PHANDLE, ACCESS_MASK, COMPAT_ROF_OBJECT_ATTRIBUTES*,
        COMPAT_ROF_IO_STATUS_BLOCK*, PLARGE_INTEGER, ULONG,
        ULONG, ULONG, ULONG, PVOID, ULONG);
    typedef ULONG (WINAPI *PFN_RtlNtStatusToDosError)(LONG);

#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_NtCreateFile pNtCreateFile = NULL;
    static PFN_RtlNtStatusToDosError pRtlNtStatusToDosError = NULL;
    PFN_NtCreateFile fnCreate = __atomic_load_n(&pNtCreateFile, __ATOMIC_ACQUIRE);
    PFN_RtlNtStatusToDosError fnErr = __atomic_load_n(&pRtlNtStatusToDosError, __ATOMIC_ACQUIRE);

    if (fnCreate == NULL) {
        HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
        fnCreate = hNtdll
            ? (PFN_NtCreateFile)(void (*)(void))GetProcAddress(hNtdll, "NtCreateFile")
            : NULL;
        fnErr = hNtdll
            ? (PFN_RtlNtStatusToDosError)(void (*)(void))GetProcAddress(hNtdll, "RtlNtStatusToDosError")
            : NULL;
        __atomic_store_n(&pRtlNtStatusToDosError, fnErr, __ATOMIC_RELEASE);
        __atomic_store_n(&pNtCreateFile, fnCreate, __ATOMIC_RELEASE);
    }
#else
    static PVOID volatile pNtCreateFile = NULL;
    static PVOID volatile pRtlNtStatusToDosError = NULL;
    PFN_NtCreateFile fnCreate = (PFN_NtCreateFile)pNtCreateFile;
    PFN_RtlNtStatusToDosError fnErr = (PFN_RtlNtStatusToDosError)pRtlNtStatusToDosError;

    if (fnCreate == NULL) {
        HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
        PVOID resolvedCreate = hNtdll ? (PVOID)GetProcAddress(hNtdll, "NtCreateFile") : NULL;
        PVOID resolvedErr = hNtdll ? (PVOID)GetProcAddress(hNtdll, "RtlNtStatusToDosError") : NULL;
        InterlockedExchangePointer(&pRtlNtStatusToDosError, resolvedErr);
        InterlockedExchangePointer(&pNtCreateFile, resolvedCreate);
        fnCreate = (PFN_NtCreateFile)resolvedCreate;
        fnErr = (PFN_RtlNtStatusToDosError)resolvedErr;
    }
#endif

    COMPAT_ROF_UNICODE_STRING emptyName;
    COMPAT_ROF_OBJECT_ATTRIBUTES oa;
    COMPAT_ROF_IO_STATUS_BLOCK iosb;
    ACCESS_MASK desiredAccess;
    ULONG createOptions = 0;
    HANDLE newHandle = INVALID_HANDLE_VALUE;
    LONG status;

    if (hOriginalFile == NULL || hOriginalFile == INVALID_HANDLE_VALUE) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }

    if (fnCreate == NULL) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return INVALID_HANDLE_VALUE;
    }

    desiredAccess = dwDesiredAccess | FILE_READ_ATTRIBUTES;
    if ((dwFlagsAndAttributes & FILE_FLAG_OVERLAPPED) == 0) {
        desiredAccess |= SYNCHRONIZE;
        createOptions |= 0x00000020UL;
    }
    if ((dwFlagsAndAttributes & FILE_FLAG_WRITE_THROUGH) != 0) {
        createOptions |= 0x00000002UL;
    }
    if ((dwFlagsAndAttributes & FILE_FLAG_SEQUENTIAL_SCAN) != 0) {
        createOptions |= 0x00000004UL;
    }
    if ((dwFlagsAndAttributes & FILE_FLAG_NO_BUFFERING) != 0) {
        createOptions |= 0x00000008UL;
    }
    if ((dwFlagsAndAttributes & FILE_FLAG_RANDOM_ACCESS) != 0) {
        createOptions |= 0x00000800UL;
    }
    if ((dwFlagsAndAttributes & FILE_FLAG_DELETE_ON_CLOSE) != 0) {
        createOptions |= 0x00001000UL;
        desiredAccess |= DELETE;
    }
    if ((dwFlagsAndAttributes & FILE_FLAG_BACKUP_SEMANTICS) != 0) {
        createOptions |= 0x00004000UL;
    }
    if ((dwFlagsAndAttributes & FILE_FLAG_OPEN_REPARSE_POINT) != 0) {
        createOptions |= 0x00200000UL;
    }
    if ((dwFlagsAndAttributes & FILE_FLAG_OPEN_NO_RECALL) != 0) {
        createOptions |= 0x00400000UL;
    }

    emptyName.Length = 0;
    emptyName.MaximumLength = 0;
    emptyName.Buffer = (PWSTR)L"";

    oa.Length = (ULONG)sizeof(oa);
    oa.RootDirectory = hOriginalFile;
    oa.ObjectName = &emptyName;
    oa.Attributes = 0x00000040UL;
    oa.SecurityDescriptor = NULL;
    oa.SecurityQualityOfService = NULL;

    iosb.Status = 0;
    iosb.Information = 0;

    status = fnCreate(&newHandle,
                      desiredAccess,
                      &oa,
                      &iosb,
                      NULL,
                      0,
                      dwShareMode,
                      1UL,
                      createOptions,
                      NULL,
                      0);
    if (status < 0) {
        SetLastError(fnErr != NULL ? fnErr(status) : ERROR_GEN_FAILURE);
        return INVALID_HANDLE_VALUE;
    }

    return newHandle;
}

static __inline HANDLE WINAPI
CompatReOpenFile(
    HANDLE hOriginalFile,
    DWORD  dwDesiredAccess,
    DWORD  dwShareMode,
    DWORD  dwFlagsAndAttributes)
{
    typedef HANDLE (WINAPI *PFN_ReOpenFile)(HANDLE, DWORD, DWORD, DWORD);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_ReOpenFile pReOpenFile = NULL;
    PFN_ReOpenFile fn = __atomic_load_n(&pReOpenFile, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PFN_ReOpenFile resolved = hKernel32
            ? (PFN_ReOpenFile)(void (*)(void))GetProcAddress(hKernel32, "ReOpenFile")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatReOpenFile_Fallback;
        }

        __atomic_store_n(&pReOpenFile, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pReOpenFile = NULL;
    PFN_ReOpenFile fn = (PFN_ReOpenFile)pReOpenFile;

    if (fn == NULL) {
        HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
        PVOID resolved = hKernel32
            ? (PVOID)GetProcAddress(hKernel32, "ReOpenFile")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatReOpenFile_Fallback;
        }

        InterlockedExchangePointer(&pReOpenFile, resolved);
        fn = (PFN_ReOpenFile)resolved;
    }
#endif

    return fn(hOriginalFile, dwDesiredAccess, dwShareMode, dwFlagsAndAttributes);
}
// end ReOpenFile

/**************************************************************
 * FileDispatcherImpl.c
 */

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_read0(JNIEnv *env, jclass clazz, jobject fdo,
                                      jlong address, jint len)
{
    DWORD read = 0;
    BOOL result = 0;
    HANDLE h = (HANDLE)(handleval(env, fdo));

    if (h == INVALID_HANDLE_VALUE) {
        JNU_ThrowIOException(env, "Invalid handle");
        return IOS_THROWN;
    }
    result = ReadFile(h,          /* File handle to read */
                      (LPVOID)address,    /* address to put data */
                      len,        /* number of bytes to read */
                      &read,      /* number of bytes read */
                      NULL);      /* no overlapped struct */
    if (result == 0) {
        int error = GetLastError();
        if (error == ERROR_BROKEN_PIPE) {
            return IOS_EOF;
        }
        if (error == ERROR_NO_DATA) {
            return IOS_UNAVAILABLE;
        }
        JNU_ThrowIOExceptionWithLastError(env, "Read failed");
        return IOS_THROWN;
    }
    return convertReturnVal(env, (jint)read, JNI_TRUE);
}

JNIEXPORT jlong JNICALL
Java_sun_nio_ch_FileDispatcherImpl_readv0(JNIEnv *env, jclass clazz, jobject fdo,
                                       jlong address, jint len)
{
    DWORD read = 0;
    BOOL result = 0;
    jlong totalRead = 0;
    LPVOID loc;
    int i = 0;
    DWORD num = 0;
    struct iovec *iovecp = (struct iovec *)jlong_to_ptr(address);
    HANDLE h = (HANDLE)(handleval(env, fdo));

    if (h == INVALID_HANDLE_VALUE) {
        JNU_ThrowIOException(env, "Invalid handle");
        return IOS_THROWN;
    }

    for(i=0; i<len; i++) {
        loc = (LPVOID)jlong_to_ptr(iovecp[i].iov_base);
        num = iovecp[i].iov_len;
        result = ReadFile(h,                /* File handle to read */
                          loc,              /* address to put data */
                          num,              /* number of bytes to read */
                          &read,            /* number of bytes read */
                          NULL);            /* no overlapped struct */
        if (read > 0) {
            totalRead += read;
        }
        if (read < num) {
            break;
        }
    }

    if (result == 0) {
        int error = GetLastError();
        if (error == ERROR_BROKEN_PIPE) {
            return IOS_EOF;
        }
        if (error == ERROR_NO_DATA) {
            return IOS_UNAVAILABLE;
        }
        JNU_ThrowIOExceptionWithLastError(env, "Read failed");
        return IOS_THROWN;
    }

    return convertLongReturnVal(env, totalRead, JNI_TRUE);
}

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_pread0(JNIEnv *env, jclass clazz, jobject fdo,
                            jlong address, jint len, jlong offset)
{
    DWORD read = 0;
    BOOL result = 0;
    HANDLE h = (HANDLE)(handleval(env, fdo));
    LARGE_INTEGER currPos;
    OVERLAPPED ov;

    if (h == INVALID_HANDLE_VALUE) {
        JNU_ThrowIOException(env, "Invalid handle");
        return IOS_THROWN;
    }

    currPos.QuadPart = 0;
    result = SetFilePointerEx(h, currPos, &currPos, FILE_CURRENT);
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Seek failed");
        return IOS_THROWN;
    }

    ZeroMemory(&ov, sizeof(ov));
    ov.Offset = (DWORD)offset;
    ov.OffsetHigh = (DWORD)(offset >> 32);

    result = ReadFile(h,                /* File handle to read */
                      (LPVOID)address,  /* address to put data */
                      len,              /* number of bytes to read */
                      &read,            /* number of bytes read */
                      &ov);             /* position to read from */

    if (result == 0) {
        int error = GetLastError();
        if (error == ERROR_BROKEN_PIPE) {
            return IOS_EOF;
        }
        if (error == ERROR_NO_DATA) {
            return IOS_UNAVAILABLE;
        }
        if (error != ERROR_HANDLE_EOF) {
            JNU_ThrowIOExceptionWithLastError(env, "Read failed");
            return IOS_THROWN;
        }
    }

    result = SetFilePointerEx(h, currPos, NULL, FILE_BEGIN);
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Seek failed");
        return IOS_THROWN;
    }

    return convertReturnVal(env, (jint)read, JNI_TRUE);
}

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_write0(JNIEnv *env, jclass clazz, jobject fdo,
                                          jlong address, jint len, jboolean append)
{
    BOOL result = 0;
    DWORD written = 0;
    HANDLE h = (HANDLE)(handleval(env, fdo));

    if (h != INVALID_HANDLE_VALUE) {
        OVERLAPPED ov;
        LPOVERLAPPED lpOv;
        if (append == JNI_TRUE) {
            ZeroMemory(&ov, sizeof(ov));
            ov.Offset = (DWORD)0xFFFFFFFF;
            ov.OffsetHigh = (DWORD)0xFFFFFFFF;
            lpOv = &ov;
        } else {
            lpOv = NULL;
        }
        result = WriteFile(h,                /* File handle to write */
                           (LPCVOID)address, /* pointer to the buffer */
                           len,              /* number of bytes to write */
                           &written,         /* receives number of bytes written */
                           lpOv);            /* overlapped struct */
    } else {
        JNU_ThrowIOException(env, "Invalid handle");
        return IOS_THROWN;
    }

    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Write failed");
        return IOS_THROWN;
    }

    return convertReturnVal(env, (jint)written, JNI_FALSE);
}

JNIEXPORT jlong JNICALL
Java_sun_nio_ch_FileDispatcherImpl_writev0(JNIEnv *env, jclass clazz, jobject fdo,
                                           jlong address, jint len, jboolean append)
{
    BOOL result = 0;
    DWORD written = 0;
    HANDLE h = (HANDLE)(handleval(env, fdo));
    jlong totalWritten = 0;

    if (h != INVALID_HANDLE_VALUE) {
        LPVOID loc;
        int i = 0;
        DWORD num = 0;
        struct iovec *iovecp = (struct iovec *)jlong_to_ptr(address);
        OVERLAPPED ov;
        LPOVERLAPPED lpOv;
        if (append == JNI_TRUE) {
            ZeroMemory(&ov, sizeof(ov));
            ov.Offset = (DWORD)0xFFFFFFFF;
            ov.OffsetHigh = (DWORD)0xFFFFFFFF;
            lpOv = &ov;
        } else {
            lpOv = NULL;
        }
        for(i=0; i<len; i++) {
            loc = (LPVOID)jlong_to_ptr(iovecp[i].iov_base);
            num = iovecp[i].iov_len;
            result = WriteFile(h,       /* File handle to write */
                               loc,     /* pointers to the buffers */
                               num,     /* number of bytes to write */
                               &written,/* receives number of bytes written */
                               lpOv);   /* overlapped struct */
            if (written > 0) {
                totalWritten += written;
            }
            if (written < num) {
                break;
            }
        }
    } else {
        JNU_ThrowIOException(env, "Invalid handle");
        return IOS_THROWN;
    }

    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Write failed");
        return IOS_THROWN;
    }

    return convertLongReturnVal(env, totalWritten, JNI_FALSE);
}

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_pwrite0(JNIEnv *env, jclass clazz, jobject fdo,
                            jlong address, jint len, jlong offset)
{
    BOOL result = 0;
    DWORD written = 0;
    HANDLE h = (HANDLE)(handleval(env, fdo));
    LARGE_INTEGER currPos;
    OVERLAPPED ov;

    if (h == INVALID_HANDLE_VALUE) {
        JNU_ThrowIOException(env, "Invalid handle");
        return IOS_THROWN;
    }
    currPos.QuadPart = 0;
    result = SetFilePointerEx(h, currPos, &currPos, FILE_CURRENT);
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Seek failed");
        return IOS_THROWN;
    }

    ZeroMemory(&ov, sizeof(ov));
    ov.Offset = (DWORD)offset;
    ov.OffsetHigh = (DWORD)(offset >> 32);

    result = WriteFile(h,                /* File handle to write */
                       (LPCVOID)address, /* pointer to the buffer */
                       len,              /* number of bytes to write */
                       &written,         /* receives number of bytes written */
                       &ov);             /* position to write at */

    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Write failed");
        return IOS_THROWN;
    }

    result = SetFilePointerEx(h, currPos, NULL, FILE_BEGIN);
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Seek failed");
        return IOS_THROWN;
    }

    return convertReturnVal(env, (jint)written, JNI_FALSE);
}

JNIEXPORT jlong JNICALL
Java_sun_nio_ch_FileDispatcherImpl_seek0(JNIEnv *env, jclass clazz,
                                         jobject fdo, jlong offset)
{
    BOOL result = 0;
    HANDLE h = (HANDLE)(handleval(env, fdo));
    LARGE_INTEGER where;
    DWORD whence;

    if (offset < 0) {
        where.QuadPart = 0;
        whence = FILE_CURRENT;
    } else {
        where.QuadPart = offset;
        whence = FILE_BEGIN;
    }

    result = SetFilePointerEx(h, where, &where, whence);
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "SetFilePointerEx failed");
        return IOS_THROWN;
    }
    return (jlong)where.QuadPart;
}

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_force0(JNIEnv *env, jobject this,
                                          jobject fdo, jboolean md)
{
    int result = 0;
    HANDLE h = (HANDLE)(handleval(env, fdo));

    if (h != INVALID_HANDLE_VALUE) {
        result = FlushFileBuffers(h);
        if (result == 0) {
            int error = GetLastError();
            if (error != ERROR_ACCESS_DENIED) {
                JNU_ThrowIOExceptionWithLastError(env, "Force failed");
                return IOS_THROWN;
            }
        }
    } else {
        JNU_ThrowIOException(env, "Invalid handle");
        return IOS_THROWN;
    }
    return 0;
}

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_truncate0(JNIEnv *env, jobject this,
                                             jobject fdo, jlong size)
{
    BOOL result = 0;
    HANDLE h = (HANDLE)(handleval(env, fdo));
    FILE_END_OF_FILE_INFO eofInfo;

    eofInfo.EndOfFile.QuadPart = size;
    result = CompatSetFileInformationByHandle(h,
                                        FileEndOfFileInfo,
                                        &eofInfo,
                                        sizeof(eofInfo));
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Truncation failed");
        return IOS_THROWN;
    }
    return 0;
}

JNIEXPORT jlong JNICALL
Java_sun_nio_ch_FileDispatcherImpl_size0(JNIEnv *env, jobject this, jobject fdo)
{
    BOOL result = 0;
    HANDLE h = (HANDLE)(handleval(env, fdo));
    LARGE_INTEGER size;

    result = GetFileSizeEx(h, &size);
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Size failed");
        return IOS_THROWN;
    }
    return (jlong)size.QuadPart;
}

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_lock0(JNIEnv *env, jobject this, jobject fdo,
                                      jboolean block, jlong pos, jlong size,
                                      jboolean shared)
{
    HANDLE h = (HANDLE)(handleval(env, fdo));
    DWORD lowPos = (DWORD)pos;
    long highPos = (long)(pos >> 32);
    DWORD lowNumBytes = (DWORD)size;
    DWORD highNumBytes = (DWORD)(size >> 32);
    BOOL result;
    DWORD flags = 0;
    OVERLAPPED o;
    o.hEvent = 0;
    o.Offset = lowPos;
    o.OffsetHigh = highPos;
    if (block == JNI_FALSE) {
        flags |= LOCKFILE_FAIL_IMMEDIATELY;
    }
    if (shared == JNI_FALSE) {
        flags |= LOCKFILE_EXCLUSIVE_LOCK;
    }
    result = LockFileEx(h, flags, 0, lowNumBytes, highNumBytes, &o);
    if (result == 0) {
        int error = GetLastError();
        if (error == ERROR_IO_PENDING) {
            DWORD dwBytes;
            result = GetOverlappedResult(h, &o, &dwBytes, TRUE);
            if (result != 0) {
                return sun_nio_ch_FileDispatcherImpl_LOCKED;
            }
            error = GetLastError();
        }
        if (error != ERROR_LOCK_VIOLATION) {
            JNU_ThrowIOExceptionWithLastError(env, "Lock failed");
            return sun_nio_ch_FileDispatcherImpl_NO_LOCK;
        }
        if (flags & LOCKFILE_FAIL_IMMEDIATELY) {
            return sun_nio_ch_FileDispatcherImpl_NO_LOCK;
        }
        JNU_ThrowIOExceptionWithLastError(env, "Lock failed");
        return sun_nio_ch_FileDispatcherImpl_NO_LOCK;
    }
    return sun_nio_ch_FileDispatcherImpl_LOCKED;
}

JNIEXPORT void JNICALL
Java_sun_nio_ch_FileDispatcherImpl_release0(JNIEnv *env, jobject this,
                                        jobject fdo, jlong pos, jlong size)
{
    HANDLE h = (HANDLE)(handleval(env, fdo));
    DWORD lowPos = (DWORD)pos;
    long highPos = (long)(pos >> 32);
    DWORD lowNumBytes = (DWORD)size;
    DWORD highNumBytes = (DWORD)(size >> 32);
    BOOL result = 0;
    OVERLAPPED o;
    o.hEvent = 0;
    o.Offset = lowPos;
    o.OffsetHigh = highPos;
    result = UnlockFileEx(h, 0, lowNumBytes, highNumBytes, &o);
    if (result == 0) {
        int error = GetLastError();
        if (error == ERROR_IO_PENDING) {
            DWORD dwBytes;
            result = GetOverlappedResult(h, &o, &dwBytes, TRUE);
            if (result != 0) {
                return;
            }
            error = GetLastError();
        }
        if (error != ERROR_NOT_LOCKED) {
            JNU_ThrowIOExceptionWithLastError(env, "Release failed");
        }
    }
}

JNIEXPORT void JNICALL
Java_sun_nio_ch_FileDispatcherImpl_close0(JNIEnv *env, jclass clazz, jobject fdo)
{
    HANDLE h = (HANDLE)handleval(env, fdo);
    if (h != INVALID_HANDLE_VALUE) {
        int result = CloseHandle(h);
        if (result == 0)
            JNU_ThrowIOExceptionWithLastError(env, "Close failed");
    }
}

JNIEXPORT jlong JNICALL
Java_sun_nio_ch_FileDispatcherImpl_duplicateHandle(JNIEnv *env, jclass this, jlong handle)
{
    HANDLE hProcess = GetCurrentProcess();
    HANDLE hFile = jlong_to_ptr(handle);
    HANDLE hResult;
    BOOL res = DuplicateHandle(hProcess, hFile, hProcess, &hResult, 0, FALSE,
                               DUPLICATE_SAME_ACCESS);
    if (res == 0)
       JNU_ThrowIOExceptionWithLastError(env, "DuplicateHandle failed");
    return ptr_to_jlong(hResult);
}

/**************************************************************
 * static method to retrieve the allocation granularity
 */
JNIEXPORT jlong JNICALL
Java_sun_nio_ch_FileDispatcherImpl_allocationGranularity0(JNIEnv *env, jclass klass)
{
    SYSTEM_INFO si;
    jint align;
    GetSystemInfo(&si);
    align = si.dwAllocationGranularity;
    return align;
}


/**************************************************************
 * Channel
 */

JNIEXPORT jlong JNICALL
Java_sun_nio_ch_FileDispatcherImpl_map0(JNIEnv *env, jclass klass, jobject fdo,
                                        jint prot, jlong off, jlong len,
                                        jboolean map_sync)
{
    void *mapAddress = 0;
    jint lowOffset = (jint)off;
    jint highOffset = (jint)(off >> 32);
    jlong maxSize = off + len;
    jint lowLen = (jint)(maxSize);
    jint highLen = (jint)(maxSize >> 32);
    HANDLE fileHandle = (HANDLE)(handleval(env, fdo));
    HANDLE mapping;
    DWORD mapAccess = FILE_MAP_READ;
    DWORD fileProtect = PAGE_READONLY;
    DWORD mapError;
    BOOL result;

    if (prot == sun_nio_ch_FileDispatcherImpl_MAP_RO) {
        fileProtect = PAGE_READONLY;
        mapAccess = FILE_MAP_READ;
    } else if (prot == sun_nio_ch_FileDispatcherImpl_MAP_RW) {
        fileProtect = PAGE_READWRITE;
        mapAccess = FILE_MAP_WRITE;
    } else if (prot == sun_nio_ch_FileDispatcherImpl_MAP_PV) {
        fileProtect = PAGE_WRITECOPY;
        mapAccess = FILE_MAP_COPY;
    }

    if (map_sync) {
        JNU_ThrowInternalError(env, "should never call map on platform where MAP_SYNC is unimplemented");
        return IOS_THROWN;
    }

    mapping = CreateFileMapping(
        fileHandle,      /* Handle of file */
        NULL,            /* Not inheritable */
        fileProtect,     /* Read and write */
        highLen,         /* High word of max size */
        lowLen,          /* Low word of max size */
        NULL);           /* No name for object */

    if (mapping == NULL) {
        JNU_ThrowIOExceptionWithLastError(env, "Map failed");
        return IOS_THROWN;
    }

    mapAddress = MapViewOfFile(
        mapping,             /* Handle of file mapping object */
        mapAccess,           /* Read and write access */
        highOffset,          /* High word of offset */
        lowOffset,           /* Low word of offset */
        (SIZE_T)len);        /* Number of bytes to map */
    mapError = GetLastError();

    result = CloseHandle(mapping);
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Map failed");
        return IOS_THROWN;
    }

    if (mapAddress == NULL) {
        if (mapError == ERROR_NOT_ENOUGH_MEMORY)
            JNU_ThrowOutOfMemoryError(env, "Map failed");
        else
            JNU_ThrowIOExceptionWithLastError(env, "Map failed");
        return IOS_THROWN;
    }

    return ptr_to_jlong(mapAddress);
}

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_unmap0(JNIEnv *env, jclass klass,
                                          jlong address, jlong len)
{
    BOOL result;
    void *a = (void *) jlong_to_ptr(address);

    result = UnmapViewOfFile(a);
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "Unmap failed");
        return IOS_THROWN;
    }
    return 0;
}

// Integer.MAX_VALUE - 1 is the maximum transfer size for TransmitFile()
#define MAX_TRANSMIT_SIZE (java_lang_Integer_MAX_VALUE - 1)

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_maxDirectTransferSize0(JNIEnv* env, jclass klass)
{
    return MAX_TRANSMIT_SIZE;
}

JNIEXPORT jlong JNICALL
Java_sun_nio_ch_FileDispatcherImpl_transferTo0(JNIEnv *env, jclass klass,
                                               jobject srcFD,
                                            jlong position, jlong count,
                                            jobject dstFD, jboolean append)
{
    const int PACKET_SIZE = 524288;

    LARGE_INTEGER where;
    HANDLE src = (HANDLE)(handleval(env, srcFD));
    SOCKET dst = (SOCKET)(fdval(env, dstFD));
    DWORD chunkSize = (count > MAX_TRANSMIT_SIZE) ?
        MAX_TRANSMIT_SIZE : (DWORD)count;
    BOOL result;

    where.QuadPart = position;
    result = SetFilePointerEx(src, where, &where, FILE_BEGIN);
    if (result == 0) {
        JNU_ThrowIOExceptionWithLastError(env, "SetFilePointerEx failed");
        return IOS_THROWN;
    }

    result = TransmitFile(
        dst,
        src,
        chunkSize,
        PACKET_SIZE,
        NULL,
        NULL,
        TF_USE_KERNEL_APC
    );
    if (!result) {
        int error = WSAGetLastError();
        if (WSAEINVAL == error && count >= 0) {
            return IOS_UNSUPPORTED_CASE;
        }
        if (WSAENOTSOCK == error) {
            return IOS_UNSUPPORTED_CASE;
        }
        JNU_ThrowIOExceptionWithLastError(env, "transfer failed");
        return IOS_THROWN;
    }
    return chunkSize;
}

JNIEXPORT jint JNICALL
Java_sun_nio_ch_FileDispatcherImpl_setDirect0(JNIEnv *env, jclass this,
                                              jobject fdObj, jobject buffer)
{
    jint result = -1;

    HANDLE orig = (HANDLE)(handleval(env, fdObj));

    HANDLE modify = CompatReOpenFile(orig, 0, 0,
            FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH);

    if (modify != INVALID_HANDLE_VALUE) {
        DWORD sectorsPerCluster;
        DWORD bytesPerSector;
        DWORD numberOfFreeClusters;
        DWORD totalNumberOfClusters;
        LPCWSTR lpRootPathName = (*env)->GetDirectBufferAddress(env, buffer);
        BOOL res = GetDiskFreeSpaceW(lpRootPathName,
                                     &sectorsPerCluster,
                                     &bytesPerSector,
                                     &numberOfFreeClusters,
                                     &totalNumberOfClusters);
        if (res == 0) {
            JNU_ThrowIOExceptionWithLastError(env, "DirectIO setup failed");
        }
        result = bytesPerSector;
    }
    return result;
}
