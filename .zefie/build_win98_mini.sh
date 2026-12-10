#!/bin/bash
# Build static, Windows 98 compatible zefidi_mini.exe and playbae.exe (32-bit x86).
#
# Uses the GNU mingw-w64 cross compiler with the msvcrt runtime and the win32
# thread model (Debian/Ubuntu: apt install gcc-mingw-w64-i686-win32).
# llvm-mingw cannot be used: it links UCRT, which Windows 98 does not have.
#
# Usage (from the repository root):
#   .zefie/build_win98_mini.sh [--clean] [extra cmake args...]
#
# Output: build-win98/bin/*.exe and out/neobae-win98_i686_<version>.zip

function checkexit() {
	if [ "$1" != 0 ]; then
		exit "$1"
	fi
}

CLEAN=0
if [ "${1}" == "--clean" ]; then
	CLEAN=1
	shift
fi

export TARGET=i686-w64-mingw32
# Prefer the explicit win32-thread-model compiler; the unsuffixed name may point
# at the posix variant, which pulls in winpthread APIs Win98 lacks.
CC="$(command -v ${TARGET}-gcc-win32 || command -v ${TARGET}-gcc)"
if [ -z "${CC}" ]; then
	echo "error: ${TARGET}-gcc not found (install gcc-mingw-w64-i686-win32)" >&2
	exit 1
fi
if "${CC}" -v 2>&1 | grep -q "Thread model: posix"; then
	echo "warning: ${CC} uses the posix thread model; the win32 variant is recommended" >&2
fi
export CC
CXX="$(command -v ${TARGET}-g++-win32 || command -v ${TARGET}-g++)"
export CXX
export RC="${TARGET}-windres"
export STRIP="${TARGET}-strip"
export OBJDUMP="${TARGET}-objdump"
# Keep pkg-config and find_* inside the mingw sysroot (never the host's /usr/include).
export PKG_CONFIG_LIBDIR="/usr/${TARGET}/lib/pkgconfig"
export PKG_CONFIG_PATH=""
# i586 baseline (Pentium); NeoBAE needs no SSE.
export CFLAGS="-march=i586 -mtune=i686"

REPO_ROOT="$(pwd)"
BUILD_DIR="${REPO_ROOT}/build-win98"

if [ "${CLEAN}" == 1 ]; then
	echo " *** Cleaning ${BUILD_DIR}..."
	rm -rf "${BUILD_DIR}"
fi

cmake -S "${REPO_ROOT}" -B "${BUILD_DIR}" \
	-DCMAKE_SYSTEM_NAME=Windows \
	-DCMAKE_C_COMPILER="${CC}" \
	-DCMAKE_CXX_COMPILER="${CXX}" \
	-DCMAKE_RC_COMPILER="${RC}" \
	-DCMAKE_C_FLAGS="${CFLAGS}" \
	-DCMAKE_CXX_FLAGS="${CFLAGS}" \
	-DCMAKE_FIND_ROOT_PATH="/usr/${TARGET}" \
	-DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
	-DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
	-DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
	-DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY \
	-DCMAKE_BUILD_TYPE=Release \
	-DBAE_PLATFORM=WinOS \
	-DNEOBAE_STATIC=ON \
	-DNEOBAE_SHARED_LIBNEOBAE=OFF \
	-DNEOBAE_EXTERNAL_CODECS=OFF \
	-DNEOBAE_BUILD_VCLIB=OFF \
	-DNEOBAE_WIN9X=ON \
	-DBUILD_ZEFIDI_MINI=ON \
	-DBUILD_PLAYBAE=ON \
	-DBUILD_ZEFIDI=OFF \
	-DBUILD_CLITOOLS=OFF \
	-DBUILD_NBEDITOR=OFF \
	"${@}"
checkexit "$?"

cmake --build "${BUILD_DIR}" --config Release --target zefidi_mini playbae -- -j"$(nproc)"
checkexit "$?"

BINS=("${BUILD_DIR}/bin/zefidi_mini.exe" "${BUILD_DIR}/bin/playbae.exe")
for exe in "${BINS[@]}"; do
	"${STRIP}" "${exe}"
	checkexit "$?"
done

# Sanity check: no UCRT / API-set DLLs and no imports known to be missing on Win98.
# (BAE_API_Win9x_Compat.c is supposed to have replaced the latter.)
BAD_DLLS='api-ms-win-|ucrtbase|vcruntime|libwinpthread|libgcc_s|libstdc\+\+'
BAD_FUNCS='TryEnterCriticalSection|GetThreadId|IsProcessorFeaturePresent|CreateFileW|LoadLibraryW|GetModuleHandleW|WriteConsoleW|IsDBCSLeadByteEx|_fstat64|_wstat64|_wutime64|EnumProcessModules|GetTickCount64|InitializeConditionVariable|InitializeSRWLock|AcquireSRWLock|GetFileSizeEx|SetFilePointerEx|InterlockedCompareExchange64'
FAIL=0
for exe in "${BINS[@]}"; do
	IMPORTS="$("${OBJDUMP}" -p "${exe}")"
	if echo "${IMPORTS}" | grep -E "DLL Name:" | grep -qiE "${BAD_DLLS}"; then
		echo "error: $(basename "${exe}") imports a DLL Win98 lacks:" >&2
		echo "${IMPORTS}" | grep -E "DLL Name:" | grep -iE "${BAD_DLLS}" >&2
		FAIL=1
	fi
	if echo "${IMPORTS}" | grep -qwE "${BAD_FUNCS}"; then
		echo "error: $(basename "${exe}") imports functions Win98 lacks:" >&2
		echo "${IMPORTS}" | grep -wE "${BAD_FUNCS}" >&2
		FAIL=1
	fi
	SUBSYS="$(echo "${IMPORTS}" | awk '/MajorSubsystemVersion/{print $2}')"
	if [ -n "${SUBSYS}" ] && [ "${SUBSYS}" -gt 4 ]; then
		echo "error: $(basename "${exe}") has subsystem version ${SUBSYS}.x (Win98 needs 4.x)" >&2
		FAIL=1
	fi
done
checkexit "${FAIL}"

VERSION="$(git -C "${REPO_ROOT}" describe --tags --always 2>/dev/null | sed 's/^v//')"
[ -z "${VERSION}" ] && VERSION="$(date +%Y%m%d)"
ZIP="${REPO_ROOT}/out/neobae-win98_i686_${VERSION}.zip"
mkdir -p "${REPO_ROOT}/out"
rm -f "${ZIP}"
pushd "${BUILD_DIR}/bin" >/dev/null
cmake -E tar cf "${ZIP}" --format=zip zefidi_mini.exe playbae.exe
checkexit "$?"
popd >/dev/null

echo " *** Built:"
ls -l "${BINS[@]}"
echo " *** Packaged: ${ZIP}"
