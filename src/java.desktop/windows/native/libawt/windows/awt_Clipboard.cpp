/*
 * Copyright (c) 1996, 2025, Oracle and/or its affiliates. All rights reserved.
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

#include "awt_Clipboard.h"
#include "awt_DataTransferer.h"
#include "awt_Toolkit.h"
#include <shlobj.h>
#include <sun_awt_windows_WClipboard.h>

static HWND g_compatClipboardViewerHwnd = NULL;
static HWND g_compatNextClipboardViewer = NULL;

// AddClipboardFormatListener
static __inline BOOL WINAPI
CompatAddClipboardFormatListener_Fallback(HWND hwnd)
{
    HWND next;

    if (hwnd == NULL) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }

    SetLastError(ERROR_SUCCESS);
    next = SetClipboardViewer(hwnd);
    if (next == NULL && GetLastError() != ERROR_SUCCESS) {
        return FALSE;
    }

    g_compatClipboardViewerHwnd = hwnd;
    g_compatNextClipboardViewer = next;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

static __inline BOOL WINAPI
CompatAddClipboardFormatListener(HWND hwnd)
{
    typedef BOOL (WINAPI *PFN_AddClipboardFormatListener)(HWND);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_AddClipboardFormatListener pAddClipboardFormatListener = NULL;
    PFN_AddClipboardFormatListener fn =
        __atomic_load_n(&pAddClipboardFormatListener, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        PFN_AddClipboardFormatListener resolved = hUser32
            ? (PFN_AddClipboardFormatListener)(void (*)(void))GetProcAddress(
                  hUser32, "AddClipboardFormatListener")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatAddClipboardFormatListener_Fallback;
        }

        __atomic_store_n(&pAddClipboardFormatListener, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pAddClipboardFormatListener = NULL;
    PFN_AddClipboardFormatListener fn =
        (PFN_AddClipboardFormatListener)pAddClipboardFormatListener;

    if (fn == NULL) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        PVOID resolved = hUser32
            ? (PVOID)GetProcAddress(hUser32, "AddClipboardFormatListener")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatAddClipboardFormatListener_Fallback;
        }

        InterlockedExchangePointer(&pAddClipboardFormatListener, resolved);
        fn = (PFN_AddClipboardFormatListener)resolved;
    }
#endif

    return fn(hwnd);
}
// end AddClipboardFormatListener

// RemoveClipboardFormatListener
static __inline BOOL WINAPI
CompatRemoveClipboardFormatListener_Fallback(HWND hwnd)
{
    HWND next;

    if (hwnd == NULL) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return FALSE;
    }

    next = (hwnd == g_compatClipboardViewerHwnd) ? g_compatNextClipboardViewer : NULL;
    ChangeClipboardChain(hwnd, next);
    if (hwnd == g_compatClipboardViewerHwnd) {
        g_compatClipboardViewerHwnd = NULL;
        g_compatNextClipboardViewer = NULL;
    }

    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

static __inline BOOL WINAPI
CompatRemoveClipboardFormatListener(HWND hwnd)
{
    typedef BOOL (WINAPI *PFN_RemoveClipboardFormatListener)(HWND);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_RemoveClipboardFormatListener pRemoveClipboardFormatListener = NULL;
    PFN_RemoveClipboardFormatListener fn =
        __atomic_load_n(&pRemoveClipboardFormatListener, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        PFN_RemoveClipboardFormatListener resolved = hUser32
            ? (PFN_RemoveClipboardFormatListener)(void (*)(void))GetProcAddress(
                  hUser32, "RemoveClipboardFormatListener")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatRemoveClipboardFormatListener_Fallback;
        }

        __atomic_store_n(&pRemoveClipboardFormatListener, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pRemoveClipboardFormatListener = NULL;
    PFN_RemoveClipboardFormatListener fn =
        (PFN_RemoveClipboardFormatListener)pRemoveClipboardFormatListener;

    if (fn == NULL) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        PVOID resolved = hUser32
            ? (PVOID)GetProcAddress(hUser32, "RemoveClipboardFormatListener")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatRemoveClipboardFormatListener_Fallback;
        }

        InterlockedExchangePointer(&pRemoveClipboardFormatListener, resolved);
        fn = (PFN_RemoveClipboardFormatListener)resolved;
    }
#endif

    return fn(hwnd);
}
// end RemoveClipboardFormatListener

// GetUpdatedClipboardFormats
static __inline BOOL WINAPI
CompatGetUpdatedClipboardFormats_Fallback(
    PUINT lpuiFormats,
    UINT cFormats,
    PUINT pcFormatsOut)
{
    BOOL openedHere = FALSE;
    UINT total = 0;
    UINT out = 0;
    UINT fmt;
    DWORD enumErr;

    if (pcFormatsOut == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    *pcFormatsOut = 0;

    if (GetOpenClipboardWindow() != AwtToolkit::GetInstance().GetHWnd()) {
        if (!OpenClipboard(NULL)) {
            return FALSE;
        }
        openedHere = TRUE;
    }

    SetLastError(ERROR_SUCCESS);
    fmt = EnumClipboardFormats(0);
    while (fmt != 0) {
        if (lpuiFormats != NULL && out < cFormats) {
            lpuiFormats[out] = fmt;
            out++;
        }
        total++;
        SetLastError(ERROR_SUCCESS);
        fmt = EnumClipboardFormats(fmt);
    }

    enumErr = GetLastError();
    if (openedHere) {
        CloseClipboard();
    }

    if (enumErr != ERROR_SUCCESS) {
        SetLastError(enumErr);
        return FALSE;
    }

    *pcFormatsOut = total;

    if (total > cFormats) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

static __inline BOOL WINAPI
CompatGetUpdatedClipboardFormats(
    PUINT lpuiFormats,
    UINT cFormats,
    PUINT pcFormatsOut)
{
    typedef BOOL (WINAPI *PFN_GetUpdatedClipboardFormats)(PUINT, UINT, PUINT);
#if defined(__GNUC__) && (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 7))
    static PFN_GetUpdatedClipboardFormats pGetUpdatedClipboardFormats = NULL;
    PFN_GetUpdatedClipboardFormats fn =
        __atomic_load_n(&pGetUpdatedClipboardFormats, __ATOMIC_ACQUIRE);

    if (fn == NULL) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        PFN_GetUpdatedClipboardFormats resolved = hUser32
            ? (PFN_GetUpdatedClipboardFormats)(void (*)(void))GetProcAddress(
                  hUser32, "GetUpdatedClipboardFormats")
            : NULL;

        if (resolved == NULL) {
            resolved = CompatGetUpdatedClipboardFormats_Fallback;
        }

        __atomic_store_n(&pGetUpdatedClipboardFormats, resolved, __ATOMIC_RELEASE);
        fn = resolved;
    }
#else
    static PVOID volatile pGetUpdatedClipboardFormats = NULL;
    PFN_GetUpdatedClipboardFormats fn =
        (PFN_GetUpdatedClipboardFormats)pGetUpdatedClipboardFormats;

    if (fn == NULL) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        PVOID resolved = hUser32
            ? (PVOID)GetProcAddress(hUser32, "GetUpdatedClipboardFormats")
            : NULL;

        if (resolved == NULL) {
            resolved = (PVOID)CompatGetUpdatedClipboardFormats_Fallback;
        }

        InterlockedExchangePointer(&pGetUpdatedClipboardFormats, resolved);
        fn = (PFN_GetUpdatedClipboardFormats)resolved;
    }
#endif

    return fn(lpuiFormats, cFormats, pcFormatsOut);
}
// end GetUpdatedClipboardFormats


/************************************************************************
 * AwtClipboard fields
 */

jmethodID AwtClipboard::lostSelectionOwnershipMID;
jobject AwtClipboard::theCurrentClipboard;

/* This flag is set while we call EmptyClipboard to indicate to
   WM_DESTROYCLIPBOARD handler that we are not losing ownership */
BOOL AwtClipboard::isGettingOwnership = FALSE;

volatile jmethodID AwtClipboard::handleContentsChangedMID;
volatile BOOL AwtClipboard::isClipboardViewerRegistered = FALSE;

#define GALLOCFLG (GMEM_DDESHARE | GMEM_MOVEABLE | GMEM_ZEROINIT)

/************************************************************************
 * AwtClipboard methods
 */

void AwtClipboard::LostOwnership(JNIEnv *env) {
    if (theCurrentClipboard != NULL) {
        env->CallVoidMethod(theCurrentClipboard, lostSelectionOwnershipMID);
        DASSERT(!safe_ExceptionOccurred(env));
    }
}

void AwtClipboard::WmClipboardUpdate(JNIEnv *env) {
    if (theCurrentClipboard != NULL) {
        env->CallVoidMethod(theCurrentClipboard, handleContentsChangedMID);
        DASSERT(!safe_ExceptionOccurred(env));
    }
}

void AwtClipboard::WmDrawClipboard(JNIEnv *env, WPARAM wParam, LPARAM lParam) {
    if (isClipboardViewerRegistered) {
        WmClipboardUpdate(env);
    }
    if (g_compatNextClipboardViewer != NULL) {
        ::SendMessage(g_compatNextClipboardViewer, WM_DRAWCLIPBOARD, wParam, lParam);
    }
}

void AwtClipboard::WmChangeCbChain(HWND hwndRemove, HWND hwndNext) {
    if (hwndRemove == g_compatNextClipboardViewer) {
        g_compatNextClipboardViewer = hwndNext;
    } else if (g_compatNextClipboardViewer != NULL) {
        ::SendMessage(g_compatNextClipboardViewer, WM_CHANGECBCHAIN, (WPARAM)hwndRemove, (LPARAM)hwndNext);
    }
}

void AwtClipboard::RegisterClipboardViewer(JNIEnv *env, jobject jclipboard) {
    if (isClipboardViewerRegistered) {
        return;
    }

    DASSERT(AwtClipboard::theCurrentClipboard != NULL);
    DASSERT(env->IsSameObject(AwtClipboard::theCurrentClipboard, jclipboard));

    jclass cls = env->GetObjectClass(jclipboard);
    AwtClipboard::handleContentsChangedMID =
            env->GetMethodID(cls, "handleContentsChanged", "()V");
    DASSERT(AwtClipboard::handleContentsChangedMID != NULL);

    ::CompatAddClipboardFormatListener(AwtToolkit::GetInstance().GetHWnd());
    isClipboardViewerRegistered = TRUE;
}

void AwtClipboard::UnregisterClipboardViewer(JNIEnv *env) {
    TRY;

    if (isClipboardViewerRegistered) {
        ::CompatRemoveClipboardFormatListener(AwtToolkit::GetInstance().GetHWnd());
        isClipboardViewerRegistered = FALSE;
    }

    CATCH_BAD_ALLOC;
}

extern "C" {

void awt_clipboard_uninitialize(JNIEnv *env) {
    AwtClipboard::UnregisterClipboardViewer(env);
    env->DeleteGlobalRef(AwtClipboard::theCurrentClipboard);
    AwtClipboard::theCurrentClipboard = NULL;
}

/************************************************************************
 * WClipboard native methods
 */

/*
 * Class:     sun_awt_windows_WClipboard
 * Method:    init
 * Signature: ()V
 */
JNIEXPORT void JNICALL
Java_sun_awt_windows_WClipboard_init(JNIEnv *env, jclass cls)
{
    TRY;

    AwtClipboard::lostSelectionOwnershipMID =
        env->GetMethodID(cls, "lostSelectionOwnershipImpl", "()V");
    DASSERT(AwtClipboard::lostSelectionOwnershipMID != NULL);

    CATCH_BAD_ALLOC;
}

/*
 * Class:     sun_awt_windows_WClipboard
 * Method:    openClipboard
 * Signature: (Lsun/awt/windows/WClipboard;)V
 */
JNIEXPORT void JNICALL
Java_sun_awt_windows_WClipboard_openClipboard0(JNIEnv *env, jobject self,
                                              jobject newOwner)
{
    TRY;

    DASSERT(AwtClipboard::theCurrentClipboard != NULL);
    DASSERT(newOwner == NULL || env->IsSameObject(AwtClipboard::theCurrentClipboard, newOwner));
    DASSERT(::GetOpenClipboardWindow() != AwtToolkit::GetInstance().GetHWnd());

    if (!::OpenClipboard(AwtToolkit::GetInstance().GetHWnd())) {
        JNU_ThrowByName(env, "java/lang/IllegalStateException",
                        "cannot open system clipboard");
        return;
    }
    if (newOwner != NULL) {
        AwtClipboard::GetOwnership();
    }

    CATCH_BAD_ALLOC;
}

/*
 * Class:     sun_awt_windows_WClipboard
 * Method:    closeClipboard
 * Signature: ()V
 */
JNIEXPORT void JNICALL
Java_sun_awt_windows_WClipboard_closeClipboard0(JNIEnv *env, jobject self)
{
    TRY;

    if (::GetOpenClipboardWindow() == AwtToolkit::GetInstance().GetHWnd()) {
        VERIFY(::CloseClipboard());
    }

    CATCH_BAD_ALLOC;
}

/*
 * Class:     sun_awt_windows_WClipboard
 * Method:    registerClipboardViewer
 * Signature: ()V
 */
JNIEXPORT void JNICALL
Java_sun_awt_windows_WClipboard_registerClipboardViewer(JNIEnv *env, jobject self)
{
    TRY;

    AwtClipboard::RegisterClipboardViewer(env, self);

    CATCH_BAD_ALLOC;
}

/*
 * Class:     sun_awt_windows_WClipboard
 * Method:    publishClipboardData
 * Signature: (J[B)V
 */
JNIEXPORT void JNICALL
Java_sun_awt_windows_WClipboard_publishClipboardData(JNIEnv *env,
                                                     jobject self,
                                                     jlong format,
                                                     jbyteArray bytes)
{
    TRY;

    DASSERT(::GetOpenClipboardWindow() == AwtToolkit::GetInstance().GetHWnd());

    if (bytes == NULL) {
        return;
    }

    jint nBytes = env->GetArrayLength(bytes);

    if (format == CF_ENHMETAFILE) {
        LPBYTE lpbEmfBuffer =
            (LPBYTE)env->GetPrimitiveArrayCritical(bytes, NULL);
        if (lpbEmfBuffer == NULL) {
            env->PopLocalFrame(NULL);
            throw std::bad_alloc();
        }

        HENHMETAFILE hemf = ::SetEnhMetaFileBits(nBytes, lpbEmfBuffer);

        env->ReleasePrimitiveArrayCritical(bytes, (LPVOID)lpbEmfBuffer,
                                           JNI_ABORT);

        if (hemf != NULL) {
            VERIFY(::SetClipboardData((UINT)format, hemf));
        }
        return;
    } else if (format == CF_METAFILEPICT) {
        LPBYTE lpbMfpBuffer =
            (LPBYTE)env->GetPrimitiveArrayCritical(bytes, NULL);
        if (lpbMfpBuffer == NULL) {
            env->PopLocalFrame(NULL);
            throw std::bad_alloc();
        }

        HMETAFILE hmf = ::SetMetaFileBitsEx(nBytes - sizeof(METAFILEPICT),
                                         lpbMfpBuffer + sizeof(METAFILEPICT));
        if (hmf == NULL) {
            env->ReleasePrimitiveArrayCritical(bytes, (LPVOID)lpbMfpBuffer, JNI_ABORT);
            env->PopLocalFrame(NULL);
            return;
        }

        LPMETAFILEPICT lpMfpOld = (LPMETAFILEPICT)lpbMfpBuffer;

        HMETAFILEPICT hmfp = ::GlobalAlloc(GALLOCFLG, sizeof(METAFILEPICT));
        if (hmfp == NULL) {
            VERIFY(::DeleteMetaFile(hmf));
            env->ReleasePrimitiveArrayCritical(bytes, (LPVOID)lpbMfpBuffer, JNI_ABORT);
            env->PopLocalFrame(NULL);
            throw std::bad_alloc();
        }

        LPMETAFILEPICT lpMfp = (LPMETAFILEPICT)::GlobalLock(hmfp);
        lpMfp->mm = lpMfpOld->mm;
        lpMfp->xExt = lpMfpOld->xExt;
        lpMfp->yExt = lpMfpOld->yExt;
        lpMfp->hMF = hmf;
        ::GlobalUnlock(hmfp);

        env->ReleasePrimitiveArrayCritical(bytes, (LPVOID)lpbMfpBuffer, JNI_ABORT);

        VERIFY(::SetClipboardData((UINT)format, hmfp));

        return;
    }

    // We have to prepend the DROPFILES structure here because WDataTransferer
    // doesn't.
    HGLOBAL hglobal = ::GlobalAlloc(GALLOCFLG, nBytes + ((format == CF_HDROP)
                                                            ? sizeof(DROPFILES)
                                                            : 0));
    if (hglobal == NULL) {
        throw std::bad_alloc();
    }
    char *dataout = (char *)::GlobalLock(hglobal);

    if (format == CF_HDROP) {
        DROPFILES *dropfiles = (DROPFILES *)dataout;
        dropfiles->pFiles = sizeof(DROPFILES);
        dropfiles->fWide = TRUE; // we publish only Unicode
        dataout += sizeof(DROPFILES);
    }

    env->GetByteArrayRegion(bytes, 0, nBytes, (jbyte *)dataout);
    ::GlobalUnlock(hglobal);

    VERIFY(::SetClipboardData((UINT)format, hglobal));

    CATCH_BAD_ALLOC;
}

/*
 * Class:     sun_awt_windows_WClipboard
 * Method:    getClipboardFormats
 * Signature: ()[J
 */
JNIEXPORT jlongArray JNICALL
Java_sun_awt_windows_WClipboard_getClipboardFormats
    (JNIEnv *env, jobject self)
{
    TRY;

    unsigned int cFormats = 128; // Allocate enough space to hold all
    unsigned int pcFormatsOut = 0;
    unsigned int lpuiFormats[128] = { 0 };

    VERIFY(::CompatGetUpdatedClipboardFormats(lpuiFormats, 128, &pcFormatsOut));

    jlongArray formats = env->NewLongArray(pcFormatsOut);
    if (formats == NULL) {
        throw std::bad_alloc();
    }
    if (pcFormatsOut == 0) {
        return formats;
    }
    jboolean isCopy;
    jlong *lFormats = env->GetLongArrayElements(formats, &isCopy),
        *saveFormats = lFormats;

    for (unsigned int i = 0; i < pcFormatsOut; i++, lFormats++) {
        *lFormats = lpuiFormats[i];
    }

    env->ReleaseLongArrayElements(formats, saveFormats, 0);

    return formats;

    CATCH_BAD_ALLOC_RET(NULL);
}

/*
 * Class:     sun_awt_windows_WClipboard
 * Method:    getClipboardData
 * Signature: (J)[B
 */
JNIEXPORT jbyteArray JNICALL
Java_sun_awt_windows_WClipboard_getClipboardData
    (JNIEnv *env, jobject self, jlong format)
{
    TRY;

    DASSERT(::GetOpenClipboardWindow() == AwtToolkit::GetInstance().GetHWnd());

    HANDLE handle = ::GetClipboardData((UINT)format);
    if (handle == NULL) {
        JNU_ThrowIOException(env, "system clipboard data unavailable");
        return NULL;
    }

    jbyteArray bytes = NULL;
    jbyteArray paletteData = NULL;

    switch (format) {
    case CF_ENHMETAFILE:
    case CF_METAFILEPICT: {
        HENHMETAFILE hemf = NULL;

        if (format == CF_METAFILEPICT) {
            HMETAFILEPICT hMetaFilePict = (HMETAFILEPICT)handle;
            LPMETAFILEPICT lpMetaFilePict =
                (LPMETAFILEPICT)::GlobalLock(hMetaFilePict);
            UINT uSize = ::GetMetaFileBitsEx(lpMetaFilePict->hMF, 0, NULL);
            DASSERT(uSize != 0);

            try {
                LPBYTE lpMfBits = (LPBYTE)safe_Malloc(uSize);
                VERIFY(::GetMetaFileBitsEx(lpMetaFilePict->hMF, uSize,
                                           lpMfBits) == uSize);
                hemf = ::SetWinMetaFileBits(uSize, lpMfBits, NULL,
                                            lpMetaFilePict);
                free(lpMfBits);
                if (hemf == NULL) {
                    ::GlobalUnlock(hMetaFilePict);
                    JNU_ThrowIOException(env, "failed to get system clipboard data");
                    return NULL;
                }
            } catch (...) {
                ::GlobalUnlock(hMetaFilePict);
                throw;
            }
            ::GlobalUnlock(hMetaFilePict);
        } else {
            hemf = (HENHMETAFILE)handle;
        }

        UINT uEmfSize = ::GetEnhMetaFileBits(hemf, 0, NULL);
        if (uEmfSize == 0) {
            JNU_ThrowIOException(env, "cannot retrieve metafile bits");
            return NULL;
        }

        bytes = env->NewByteArray(uEmfSize);
        if (bytes == NULL) {
            throw std::bad_alloc();
        }

        LPBYTE lpbEmfBuffer =
            (LPBYTE)env->GetPrimitiveArrayCritical(bytes, NULL);
        if (lpbEmfBuffer == NULL) {
            env->DeleteLocalRef(bytes);
            throw std::bad_alloc();
        }
        VERIFY(::GetEnhMetaFileBits(hemf, uEmfSize, lpbEmfBuffer) == uEmfSize);
        env->ReleasePrimitiveArrayCritical(bytes, lpbEmfBuffer, 0);

        paletteData =
            AwtDataTransferer::GetPaletteBytes(hemf, OBJ_ENHMETAFILE, FALSE);
        break;
    }
    case CF_LOCALE: {
        LCID *lcid = (LCID *)::GlobalLock(handle);
        if (lcid == NULL) {
            JNU_ThrowIOException(env, "invalid LCID");
            return NULL;
        }
        try {
            bytes = AwtDataTransferer::LCIDToTextEncoding(env, *lcid);
        } catch (...) {
            ::GlobalUnlock(handle);
            throw;
        }
        ::GlobalUnlock(handle);
        break;
    }
    default: {
        ::SetLastError(0); // clear error
        // Warning C4244.
        // Cast SIZE_T (__int64 on 64-bit/unsigned int on 32-bit)
        // to jsize (long).
        SIZE_T globalSize = ::GlobalSize(handle);
        jsize size = (globalSize <= INT_MAX) ? (jsize)globalSize : INT_MAX;
        if (::GetLastError() != 0) {
            JNU_ThrowIOException(env, "invalid global memory block handle");
            return NULL;
        }

        bytes = env->NewByteArray(size);
        if (bytes == NULL) {
            throw std::bad_alloc();
        }

        if (size != 0) {
            LPVOID data = ::GlobalLock(handle);
            env->SetByteArrayRegion(bytes, 0, size, (jbyte *)data);
            ::GlobalUnlock(handle);
        }
        break;
    }
    }

    switch (format) {
    case CF_ENHMETAFILE:
    case CF_METAFILEPICT:
    case CF_DIB: {
        if (JNU_IsNull(env, paletteData)) {
            HPALETTE hPalette = (HPALETTE)::GetClipboardData(CF_PALETTE);
            paletteData =
                AwtDataTransferer::GetPaletteBytes(hPalette, OBJ_PAL, TRUE);
        }
        DASSERT(!JNU_IsNull(env, paletteData) &&
                !JNU_IsNull(env, bytes));

        jbyteArray concat =
            (jbyteArray)AwtDataTransferer::ConcatData(env, paletteData, bytes);

        if (!JNU_IsNull(env, safe_ExceptionOccurred(env))) {
            env->ExceptionDescribe();
            env->ExceptionClear();
            env->DeleteLocalRef(bytes);
            env->DeleteLocalRef(paletteData);
            return NULL;
        }

        env->DeleteLocalRef(bytes);
        env->DeleteLocalRef(paletteData);
        bytes = concat;
        break;
    }
    }

    return bytes;

    CATCH_BAD_ALLOC_RET(NULL);
}

/*
 * Class:     sun_awt_windows_WClipboard
 * Method:    registerClipboard
 * Signature: ()V
 */
JNIEXPORT void JNICALL
Java_sun_awt_windows_WClipboard_registerClipboard(JNIEnv *env, jobject self)
{
    DASSERT(AwtClipboard::theCurrentClipboard == NULL);
    AwtClipboard::theCurrentClipboard = env->NewGlobalRef(self);
}

} /* extern "C" */
