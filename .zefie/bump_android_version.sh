#!/bin/bash
# Bump the NeoBAEDroid version by one: versionCode +1 and the last component of versionName +1
# (e.g. 1.0.20 (21) -> 1.0.21 (22)).
#
#   .zefie/bump_android_version.sh [--commit]
#
# --commit  also commits the change as "android: bump version to <name> (<code>)".
set -euo pipefail

THEROOT="$(realpath "$(dirname "${0}")/..")"
GRADLE="${THEROOT}/neobae/src/NeoBAEDroid/app/build.gradle"

die() { echo "error: $*" >&2; exit 1; }
[ -f "${GRADLE}" ] || die "not found: ${GRADLE}"

OLD_CODE="$(sed -nE 's/^[[:space:]]*versionCode[[:space:]]*=[[:space:]]*([0-9]+).*/\1/p' "${GRADLE}" | head -n1)"
OLD_NAME="$(sed -nE 's/^[[:space:]]*versionName[[:space:]]*=[[:space:]]*"([^"]+)".*/\1/p' "${GRADLE}" | head -n1)"
[ -n "${OLD_CODE}" ] || die "could not find versionCode in ${GRADLE}"
[ -n "${OLD_NAME}" ] || die "could not find versionName in ${GRADLE}"
[[ "${OLD_NAME}" =~ ^(.*[^0-9])?([0-9]+)$ ]] || die "versionName '${OLD_NAME}' does not end in a number"

NEW_CODE=$((OLD_CODE + 1))
NEW_NAME="${BASH_REMATCH[1]}$((BASH_REMATCH[2] + 1))"

sed -i -E \
    -e "s/^([[:space:]]*versionCode[[:space:]]*=[[:space:]]*)${OLD_CODE}\b/\1${NEW_CODE}/" \
    -e "s/^([[:space:]]*versionName[[:space:]]*=[[:space:]]*)\"${OLD_NAME//./\\.}\"/\1\"${NEW_NAME}\"/" \
    "${GRADLE}"

echo "${OLD_NAME} (${OLD_CODE}) -> ${NEW_NAME} (${NEW_CODE})"

if [ "${1:-}" = "--commit" ]; then
    git -C "${THEROOT}" add "${GRADLE}"
    git -C "${THEROOT}" commit -m "android: bump version to ${NEW_NAME} (${NEW_CODE})"
fi
