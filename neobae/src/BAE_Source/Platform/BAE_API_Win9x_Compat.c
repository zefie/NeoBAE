/*
 * © 2021–2026 zefie
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * Windows 95/98/ME load-time compatibility shims (32-bit GNU mingw-w64 only).
 *
 * Win9x refuses to start an EXE that imports a function its system DLLs do
 * not export. A few such imports reach a static NeoBAE build from code we do
 * not own:
 *
 *   KERNEL32 TryEnterCriticalSection, GetThreadId
 *       libgcc gthr-win32.o (GCC 13+ win32 thread model), pulled in by
 *       emutls (thread-local MusicGlobals) and libstdc++ exception support.
 *   KERNEL32 IsProcessorFeaturePresent
 *       LZMA CpuArch.c (AVX/XSAVE probe).
 *   MSVCRT _fstat64, _wstat64, _wutime64
 *       libFLAC compat layer; Win98's msvcrt.dll (VC6) predates them.
 *   KERNEL32 CreateFileW, LoadLibraryW, GetModuleHandleW, WriteConsoleW,
 *            IsDBCSLeadByteEx
 *       libFLAC's UTF-8 file layer, LZMA and the mingw CRT. Win9x exports
 *       most Unicode calls only as failing stubs; routing them through
 *       GetProcAddress keeps the program loading whether or not a given
 *       Win9x build exports the stub at all.
 *
 * Each import is satisfied here by defining its __imp_ pointer, so the linker
 * never asks the system DLL for it. Every shim calls the real function when
 * the running Windows has it (NT/2000/XP and later) and otherwise falls back
 * to an equivalent built from APIs Win9x does provide.
 *
 * This file must be linked into the executable as an object (not from an
 * archive searched before libgcc), which CMake does when NEOBAE_WIN9X is on.
 */

#if defined(_WIN32) && defined(__GNUC__) && !defined(__clang__) && defined(__i386__)

#include <windows.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/utime.h>
#include <io.h>
#include <errno.h>
#include <string.h>
#include <wchar.h>

static FARPROC PV_Win9xFind(const char *dll, const char *name)
{
    HMODULE mod = GetModuleHandleA(dll);
    if (!mod)
        mod = LoadLibraryA(dll);
    return mod ? GetProcAddress(mod, name) : NULL;
}

/* ---- KERNEL32 ---------------------------------------------------------- */

typedef BOOL(WINAPI *PV_TryEnterCSFn)(LPCRITICAL_SECTION);
static BOOL WINAPI PV_TryEnterCriticalSection(LPCRITICAL_SECTION cs)
{
    static PV_TryEnterCSFn real;
    static int looked;
    if (!looked)
    {
        real = (PV_TryEnterCSFn)(void *)PV_Win9xFind("kernel32.dll", "TryEnterCriticalSection");
        looked = 1;
    }
    if (real)
        return real(cs);
    /* Win9x cannot test a critical section without blocking. Report it busy:
     * trylock callers must already handle that answer. */
    return FALSE;
}

typedef DWORD(WINAPI *PV_GetThreadIdFn)(HANDLE);
static DWORD WINAPI PV_GetThreadId(HANDLE thread)
{
    static PV_GetThreadIdFn real;
    static int looked;
    if (!looked)
    {
        real = (PV_GetThreadIdFn)(void *)PV_Win9xFind("kernel32.dll", "GetThreadId");
        looked = 1;
    }
    if (real)
        return real(thread);
    if (thread == GetCurrentThread())
        return GetCurrentThreadId();
    return 0;
}

typedef BOOL(WINAPI *PV_IsFeatureFn)(DWORD);
static BOOL WINAPI PV_IsProcessorFeaturePresent(DWORD feature)
{
    static PV_IsFeatureFn real;
    static int looked;
    if (!looked)
    {
        real = (PV_IsFeatureFn)(void *)PV_Win9xFind("kernel32.dll", "IsProcessorFeaturePresent");
        looked = 1;
    }
    /* Without the API the OS predates every feature callers ask about
     * (XSAVE/AVX state saving, ARM extensions). */
    return real ? real(feature) : FALSE;
}

/* Unicode KERNEL32 calls: real export when present, else fail the way the
 * Win9x stubs do (ERROR_CALL_NOT_IMPLEMENTED). Callers already handle that,
 * because it is what they get on Win9x when the stub exists. */
typedef HANDLE(WINAPI *PV_CreateFileWFn)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static HANDLE WINAPI PV_CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                   DWORD disposition, DWORD flags, HANDLE templ)
{
    static PV_CreateFileWFn real;
    static int looked;
    if (!looked)
    {
        real = (PV_CreateFileWFn)(void *)PV_Win9xFind("kernel32.dll", "CreateFileW");
        looked = 1;
    }
    if (real)
        return real(name, access, share, sa, disposition, flags, templ);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return INVALID_HANDLE_VALUE;
}

typedef HMODULE(WINAPI *PV_ModuleWFn)(LPCWSTR);
static HMODULE WINAPI PV_LoadLibraryW(LPCWSTR name)
{
    static PV_ModuleWFn real;
    static int looked;
    if (!looked)
    {
        real = (PV_ModuleWFn)(void *)PV_Win9xFind("kernel32.dll", "LoadLibraryW");
        looked = 1;
    }
    if (real)
        return real(name);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
}

static HMODULE WINAPI PV_GetModuleHandleW(LPCWSTR name)
{
    static PV_ModuleWFn real;
    static int looked;
    if (!looked)
    {
        real = (PV_ModuleWFn)(void *)PV_Win9xFind("kernel32.dll", "GetModuleHandleW");
        looked = 1;
    }
    if (real)
        return real(name);
    if (!name)
        return GetModuleHandleA(NULL);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
}

typedef BOOL(WINAPI *PV_WriteConsoleWFn)(HANDLE, const VOID *, DWORD, LPDWORD, LPVOID);
static BOOL WINAPI PV_WriteConsoleW(HANDLE out, const VOID *buf, DWORD count, LPDWORD written, LPVOID reserved)
{
    static PV_WriteConsoleWFn real;
    static int looked;
    if (!looked)
    {
        real = (PV_WriteConsoleWFn)(void *)PV_Win9xFind("kernel32.dll", "WriteConsoleW");
        looked = 1;
    }
    if (real)
        return real(out, buf, count, written, reserved);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

typedef BOOL(WINAPI *PV_IsDBCSLeadByteExFn)(UINT, BYTE);
static BOOL WINAPI PV_IsDBCSLeadByteEx(UINT codePage, BYTE ch)
{
    static PV_IsDBCSLeadByteExFn real;
    static int looked;
    if (!looked)
    {
        real = (PV_IsDBCSLeadByteExFn)(void *)PV_Win9xFind("kernel32.dll", "IsDBCSLeadByteEx");
        looked = 1;
    }
    if (real)
        return real(codePage, ch);
    if (codePage == CP_ACP || codePage == GetACP())
        return IsDBCSLeadByte(ch);
    return FALSE;
}

/* ---- MSVCRT ------------------------------------------------------------ */

static __time64_t PV_FileTimeToTime64(const FILETIME *ft)
{
    ULARGE_INTEGER v;
    v.LowPart = ft->dwLowDateTime;
    v.HighPart = ft->dwHighDateTime;
    if (v.QuadPart < 116444736000000000ULL)
        return 0;
    return (__time64_t)((v.QuadPart - 116444736000000000ULL) / 10000000ULL);
}

static void PV_FileTimeFromTime64(__time64_t t, FILETIME *ft)
{
    ULARGE_INTEGER v;
    v.QuadPart = (ULONGLONG)t * 10000000ULL + 116444736000000000ULL;
    ft->dwLowDateTime = v.LowPart;
    ft->dwHighDateTime = v.HighPart;
}

static void PV_FillStat(struct __stat64 *st, DWORD attrs, DWORD sizeHigh, DWORD sizeLow,
                        const FILETIME *created, const FILETIME *accessed, const FILETIME *written)
{
    unsigned short mode;

    memset(st, 0, sizeof(*st));
    if (attrs & FILE_ATTRIBUTE_DIRECTORY)
        mode = _S_IFDIR | _S_IREAD | _S_IEXEC;
    else
        mode = _S_IFREG | _S_IREAD;
    if (!(attrs & FILE_ATTRIBUTE_READONLY))
        mode |= _S_IWRITE;
    /* Mirror the owner bits into group/other, as msvcrt does. */
    mode |= (unsigned short)((mode & 0700) >> 3);
    mode |= (unsigned short)((mode & 0700) >> 6);
    st->st_mode = mode;
    st->st_nlink = 1;
    st->st_size = ((__int64)sizeHigh << 32) | sizeLow;
    st->st_ctime = PV_FileTimeToTime64(created);
    st->st_atime = PV_FileTimeToTime64(accessed);
    st->st_mtime = PV_FileTimeToTime64(written);
}

static int PV_WideToAnsi(const wchar_t *src, char *dst, int dstSize)
{
    if (!src || !WideCharToMultiByte(CP_ACP, 0, src, -1, dst, dstSize, NULL, NULL))
    {
        errno = ENOENT;
        return 0;
    }
    return 1;
}

typedef int(__cdecl *PV_Fstat64Fn)(int, struct __stat64 *);
static int __cdecl PV_fstat64(int fd, struct __stat64 *st)
{
    static PV_Fstat64Fn real;
    static int looked;
    HANDLE h;
    DWORD type;

    if (!looked)
    {
        real = (PV_Fstat64Fn)(void *)PV_Win9xFind("msvcrt.dll", "_fstat64");
        looked = 1;
    }
    if (real)
        return real(fd, st);
    if (!st)
    {
        errno = EINVAL;
        return -1;
    }

    h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE)
    {
        errno = EBADF;
        return -1;
    }
    type = GetFileType(h) & ~FILE_TYPE_REMOTE;
    if (type == FILE_TYPE_DISK)
    {
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(h, &info))
        {
            errno = EBADF;
            return -1;
        }
        PV_FillStat(st, info.dwFileAttributes, info.nFileSizeHigh, info.nFileSizeLow,
                    &info.ftCreationTime, &info.ftLastAccessTime, &info.ftLastWriteTime);
        return 0;
    }
    memset(st, 0, sizeof(*st));
    st->st_nlink = 1;
    st->st_mode = (type == FILE_TYPE_CHAR) ? _S_IFCHR : _S_IFIFO;
    st->st_mode |= _S_IREAD | _S_IWRITE;
    return 0;
}

typedef int(__cdecl *PV_Wstat64Fn)(const wchar_t *, struct __stat64 *);
static int __cdecl PV_wstat64(const wchar_t *path, struct __stat64 *st)
{
    static PV_Wstat64Fn real;
    static int looked;
    char apath[MAX_PATH * 2];
    WIN32_FIND_DATAA fd;
    HANDLE find;

    if (!looked)
    {
        real = (PV_Wstat64Fn)(void *)PV_Win9xFind("msvcrt.dll", "_wstat64");
        looked = 1;
    }
    if (real)
        return real(path, st);
    if (!st || !PV_WideToAnsi(path, apath, (int)sizeof(apath)))
    {
        errno = ENOENT;
        return -1;
    }
    if (strpbrk(apath, "?*"))
    {
        errno = ENOENT;
        return -1;
    }
    find = FindFirstFileA(apath, &fd);
    if (find == INVALID_HANDLE_VALUE)
    {
        /* Drive roots ("C:\") have no find entry but are directories. */
        DWORD attrs = GetFileAttributesA(apath);
        FILETIME zero;
        if (attrs == INVALID_FILE_ATTRIBUTES)
        {
            errno = ENOENT;
            return -1;
        }
        memset(&zero, 0, sizeof(zero));
        PV_FillStat(st, attrs, 0, 0, &zero, &zero, &zero);
        return 0;
    }
    FindClose(find);
    PV_FillStat(st, fd.dwFileAttributes, fd.nFileSizeHigh, fd.nFileSizeLow,
                &fd.ftCreationTime, &fd.ftLastAccessTime, &fd.ftLastWriteTime);
    return 0;
}

typedef int(__cdecl *PV_Wutime64Fn)(const wchar_t *, struct __utimbuf64 *);
static int __cdecl PV_wutime64(const wchar_t *path, struct __utimbuf64 *times)
{
    static PV_Wutime64Fn real;
    static int looked;
    char apath[MAX_PATH * 2];
    FILETIME atime, mtime;
    HANDLE h;
    BOOL ok;

    if (!looked)
    {
        real = (PV_Wutime64Fn)(void *)PV_Win9xFind("msvcrt.dll", "_wutime64");
        looked = 1;
    }
    if (real)
        return real(path, times);
    if (!PV_WideToAnsi(path, apath, (int)sizeof(apath)))
        return -1;

    if (times)
    {
        PV_FileTimeFromTime64(times->actime, &atime);
        PV_FileTimeFromTime64(times->modtime, &mtime);
    }
    else
    {
        SYSTEMTIME now;
        GetSystemTime(&now);
        SystemTimeToFileTime(&now, &mtime);
        atime = mtime;
    }
    h = CreateFileA(apath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        errno = (GetFileAttributesA(apath) == INVALID_FILE_ATTRIBUTES) ? ENOENT : EACCES;
        return -1;
    }
    ok = SetFileTime(h, NULL, &atime, &mtime);
    CloseHandle(h);
    if (!ok)
    {
        errno = EACCES;
        return -1;
    }
    return 0;
}

/* ---- Import table entries ----------------------------------------------
 * Callers reach an import either through its __imp_ pointer (dllimport) or
 * through the direct thunk symbol, so both i386-decorated names are defined
 * here; the import library members for these functions are then never
 * pulled in. */
#define PV_WIN9X_IMPORT(thunk, fn, ret, cc, params, args)                       \
    ret cc pv_win9x_thunk_##fn params __asm__(thunk);                          \
    ret cc pv_win9x_thunk_##fn params { return fn args; }                      \
    void *pv_win9x_imp_##fn __asm__("__imp_" thunk) __attribute__((used)) =    \
        (void *)fn

PV_WIN9X_IMPORT("_TryEnterCriticalSection@4", PV_TryEnterCriticalSection, BOOL, WINAPI,
                (LPCRITICAL_SECTION cs), (cs));
PV_WIN9X_IMPORT("_GetThreadId@4", PV_GetThreadId, DWORD, WINAPI, (HANDLE thread), (thread));
PV_WIN9X_IMPORT("_IsProcessorFeaturePresent@4", PV_IsProcessorFeaturePresent, BOOL, WINAPI,
                (DWORD feature), (feature));
PV_WIN9X_IMPORT("_CreateFileW@28", PV_CreateFileW, HANDLE, WINAPI,
                (LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition,
                 DWORD flags, HANDLE templ),
                (name, access, share, sa, disposition, flags, templ));
PV_WIN9X_IMPORT("_LoadLibraryW@4", PV_LoadLibraryW, HMODULE, WINAPI, (LPCWSTR name), (name));
PV_WIN9X_IMPORT("_GetModuleHandleW@4", PV_GetModuleHandleW, HMODULE, WINAPI, (LPCWSTR name), (name));
PV_WIN9X_IMPORT("_WriteConsoleW@20", PV_WriteConsoleW, BOOL, WINAPI,
                (HANDLE out, const VOID *buf, DWORD count, LPDWORD written, LPVOID reserved),
                (out, buf, count, written, reserved));
PV_WIN9X_IMPORT("_IsDBCSLeadByteEx@8", PV_IsDBCSLeadByteEx, BOOL, WINAPI, (UINT codePage, BYTE ch),
                (codePage, ch));
PV_WIN9X_IMPORT("__fstat64", PV_fstat64, int, __cdecl, (int fd, struct __stat64 *st), (fd, st));
PV_WIN9X_IMPORT("__wstat64", PV_wstat64, int, __cdecl, (const wchar_t *path, struct __stat64 *st),
                (path, st));
PV_WIN9X_IMPORT("__wutime64", PV_wutime64, int, __cdecl,
                (const wchar_t *path, struct __utimbuf64 *times), (path, times));

#else
/* Only meaningful for 32-bit GNU mingw-w64 builds targeting Win9x. */
typedef int neobae_win9x_compat_unused;
#endif
