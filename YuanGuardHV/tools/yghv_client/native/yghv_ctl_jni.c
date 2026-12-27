#include <jni.h>
#include <windows.h>
#include <stdlib.h>

#define YGHV_DEVICE_FALLBACK L"\\\\.\\YuanGuardHV"
#define YGHV_DISC_KEY L"SYSTEM\\CurrentControlSet\\Services\\YghvDevice"
#define YGHV_DISC_VAL L"DeviceName"

/* DEF-01: explicit override -> driver-published registry value -> static fallback. */
static void resolve_device_path(WCHAR *out, DWORD cch) {
    DWORD n;
    HKEY hk;
    DWORD type = 0, cb;
    wcscpy_s(out, cch, YGHV_DEVICE_FALLBACK);
    n = GetEnvironmentVariableW(L"YGHV_DEVICE_PATH", out, cch);
    if (n > 0 && n < cch)
        return;
    wcscpy_s(out, cch, YGHV_DEVICE_FALLBACK);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, YGHV_DISC_KEY, 0, KEY_QUERY_VALUE, &hk) == ERROR_SUCCESS) {
        WCHAR name[128];
        cb = sizeof(name) - sizeof(WCHAR);
        if (RegQueryValueExW(hk, YGHV_DISC_VAL, NULL, &type, (LPBYTE)name, &cb) == ERROR_SUCCESS &&
            type == REG_SZ && cb >= sizeof(WCHAR)) {
            name[cb / sizeof(WCHAR)] = 0;
            if (name[0])
                swprintf_s(out, cch, L"\\\\.\\%ls", name);
        }
        RegCloseKey(hk);
    }
}

static DWORD ioctl_code(int fn) {
    return ((DWORD)0x5947 << 16) | ((DWORD)fn << 2);
}

static int collect_committed_pages(HANDLE proc, jlong *pages, int max_pages,
                                   int want_image);

JNIEXPORT jint JNICALL
Java_YghvCtl_enableSeDebug(JNIEnv *env, jclass cls) {
    HANDLE token = NULL;
    TOKEN_PRIVILEGES tp;
    LUID luid;
    DWORD err;
    (void)env;
    (void)cls;

    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
        return (jint)GetLastError();

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValue(NULL, "SeDebugPrivilege", &luid)) {
        err = GetLastError();
        CloseHandle(token);
        return (jint)err;
    }
    tp.Privileges[0].Luid = luid;

    if (!AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL)) {
        err = GetLastError();
        CloseHandle(token);
        return (jint)err;
    }
    err = GetLastError();  /* ERROR_NOT_ALL_ASSIGNED if the privilege is absent */
    CloseHandle(token);
    return (jint)err;
}

JNIEXPORT jlong JNICALL
Java_YghvCtl_openHandle(JNIEnv *env, jclass cls) {
    WCHAR devpath[160];
    HANDLE h;
    resolve_device_path(devpath, (DWORD)(sizeof(devpath) / sizeof(WCHAR)));
    h = CreateFileW(devpath, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_EXISTING, 0, NULL);
    (void)env;
    (void)cls;
    if (h == INVALID_HANDLE_VALUE || h == NULL)
        return 0;
    return (jlong)(intptr_t)h;
}

JNIEXPORT void JNICALL
Java_YghvCtl_closeHandle(JNIEnv *env, jclass cls, jlong handle) {
    (void)env;
    (void)cls;
    if (handle != 0)
        CloseHandle((HANDLE)(intptr_t)handle);
}

JNIEXPORT jint JNICALL
Java_YghvCtl_lastError(JNIEnv *env, jclass cls) {
    (void)env;
    (void)cls;
    return (jint)GetLastError();
}

/* DEF-02: shared core. When returnedOut is non-null, *returnedOut receives the
 * Win32 lpBytesReturned value so the Java layer can enforce the reply-length
 * contract. On failure the output array is NOT written back (the partial
 * buffer is untrusted), only the error code is returned. */
static jint do_ioctl(JNIEnv *env, jlong handle, jint fn, jbyteArray in,
                     jbyteArray out, DWORD *returnedOut) {
    BYTE *in_buf = NULL;
    BYTE *out_buf = NULL;
    DWORD in_len = 0;
    DWORD out_len = 0;
    DWORD returned = 0;
    BOOL ok;
    DWORD err;

    if (in) {
        in_buf = (BYTE *)(*env)->GetByteArrayElements(env, in, NULL);
        in_len = (DWORD)(*env)->GetArrayLength(env, in);
    }
    if (out) {
        out_buf = (BYTE *)(*env)->GetByteArrayElements(env, out, NULL);
        out_len = (DWORD)(*env)->GetArrayLength(env, out);
    }

    ok = DeviceIoControl((HANDLE)(intptr_t)handle, ioctl_code(fn),
                         in_buf, in_len, out_buf, out_len, &returned, NULL);
    err = ok ? 0 : GetLastError();

    if (in)
        (*env)->ReleaseByteArrayElements(env, in, (jbyte *)in_buf, JNI_ABORT);
    if (out)
        (*env)->ReleaseByteArrayElements(env, out, (jbyte *)out_buf, ok ? 0 : JNI_ABORT);
    if (returnedOut)
        *returnedOut = returned;
    return (jint)err;
}

JNIEXPORT jint JNICALL
Java_YghvCtl_ioctl(JNIEnv *env, jclass cls, jlong handle, jint fn,
                   jbyteArray in, jbyteArray out) {
    (void)cls;
    return do_ioctl(env, handle, fn, in, out, NULL);
}

JNIEXPORT jint JNICALL
Java_YghvCtl_ioctlReturned(JNIEnv *env, jclass cls, jlong handle, jint fn,
                           jbyteArray in, jbyteArray out, jintArray returnedOut) {
    DWORD returned = 0;
    jint err;
    (void)cls;
    err = do_ioctl(env, handle, fn, in, out, &returned);
    if (returnedOut) {
        jint v = (jint)returned;
        (*env)->SetIntArrayRegion(env, returnedOut, 0, 1, &v);
    }
    return err;
}

JNIEXPORT jlongArray JNICALL
Java_YghvCtl_enumeratePages(JNIEnv *env, jclass cls, jint pid, jint max_pages) {
    HANDLE proc;
    jlong *pages;
    int count = 0;
    int cap;
    jlongArray result;
    (void)cls;

    proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ,
                       FALSE, (DWORD)pid);
    if (!proc)
        return NULL;

    cap = max_pages * 8;
    pages = (jlong *)calloc(cap, sizeof(jlong));
    if (!pages) {
        CloseHandle(proc);
        return NULL;
    }

    count = collect_committed_pages(proc, pages, cap, 1);
    if (count < cap)
        count += collect_committed_pages(proc, pages + count,
                                         cap - count, 0);

    CloseHandle(proc);
    result = (*env)->NewLongArray(env, count);
    if (result)
        (*env)->SetLongArrayRegion(env, result, 0, count, pages);
    free(pages);
    return result;
}

static int collect_committed_pages(HANDLE proc, jlong *pages, int max_pages,
                                   int want_image) {
    unsigned char *addr = NULL;
    int count = 0;

    while (count < max_pages) {
        MEMORY_BASIC_INFORMATION mbi;
        SIZE_T n = VirtualQueryEx(proc, addr, &mbi, sizeof(mbi));
        SIZE_T k;
        if (n == 0)
            break;
        if ((mbi.Type == MEM_IMAGE) != (want_image != 0))
            goto next;
        if (mbi.State == MEM_COMMIT && mbi.Protect != PAGE_NOACCESS
            && !(mbi.Protect & PAGE_GUARD)) {
            unsigned char *base = (unsigned char *)mbi.BaseAddress;
            SIZE_T region_pages = mbi.RegionSize / 4096;
            for (k = 0; k < region_pages && count < max_pages; k++) {
                unsigned char *page = base + k * 4096;
                BYTE probe;
                SIZE_T rd = 0;
                if (!ReadProcessMemory(proc, page, &probe, 1, &rd))
                    continue;
                pages[count++] = (jlong)(uintptr_t)page;
            }
        }
next:
        addr = (unsigned char *)mbi.BaseAddress + mbi.RegionSize;
        if (mbi.RegionSize == 0)
            break;
    }
    return count;
}
