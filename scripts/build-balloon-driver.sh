#!/usr/bin/env bash
# Builds the guest's memory balloon driver from the virtio-win source with src/guest/balloon/lsw.patch:
# a Windows that shuts down or restarts keeps the memory it lent to the host instead of taking all of
# it back first. The driver is left unsigned; lsw-guest-update.ps1 signs it in the guest.
#
# usage: build-balloon-driver.sh <virtio-win source .tar.gz> <windows kit dir> <stock balloon.inf> <DriverVer> <out dir>
set -euo pipefail

[ $# -eq 5 ] || { echo "usage: $0 <source .tar.gz> <windows kit dir> <stock balloon.inf> <DriverVer> <out dir>" >&2; exit 2; }
source_archive=$1 kit=$(realpath "$2") stock_inf=$3 driver_ver=$4 out=$5
here=$(cd "$(dirname "$0")/.." && pwd)
parts=$here/src/guest/balloon

for tool in clang-cl lld-link patch python3; do
    command -v "$tool" >/dev/null || { echo "balloon driver: $tool is not installed" >&2; exit 1; }
done
[ -f "$kit/include/kmdf/wdf.h" ] && [ -f "$kit/lib/x64/wdfldr.lib" ] || {
    echo "balloon driver: $kit has no KMDF; fetch it with accel-virt's tools/fetch_windows_kit.sh" >&2; exit 1; }

work=$(mktemp -d "${TMPDIR:-/tmp}/lsw-balloon.XXXXXX")
trap 'rm -rf "$work"' EXIT
tar -xzf "$source_archive" -C "$work" --strip-components=1 --wildcards '*/Balloon/sys' '*/VirtIO'
patch -s -p1 -d "$work" < "$parts/lsw.patch"
cp "$parts/port_io.c" "$work/port_io.c"

# The sources name their headers in any case; the overlay gives clang a case-blind view of them.
python3 -I - "$work" <<'PY'
import json, os, sys
work = sys.argv[1]
def tree(path):
    listed = []
    for name in sorted(os.listdir(path)):
        full = os.path.join(path, name)
        if os.path.isdir(full):
            listed.append({"name": name, "type": "directory", "contents": tree(full)})
        else:
            listed.append({"name": name, "type": "file", "external-contents": full})
    return listed
roots = [{"name": "/balloon-src", "type": "directory", "contents": tree(work)}]
with open(os.path.join(work, "overlay.yaml"), "w") as out:
    json.dump({"version": 0, "case-sensitive": "false", "roots": roots}, out)
PY

flags=(/kernel /GR- /Zl /X /O2 /c /W3
       /D_AMD64_ /DAMD64 /D_WIN64 /DPOOL_NX_OPTIN=1
       /DKMDF_VERSION_MAJOR=1 /DKMDF_VERSION_MINOR=15
       /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A000000 /DWINVER=0x0A00
       # KMDF puts its type descriptions in a section named .data and declares them const: clang then
       # emits a second, read-only .data, and Windows refuses an image with two (0xC0000018).
       '/DWDF_TYPE_DEFAULT_SECTION_NAME=".rdata"'
       -Wno-invalid-token-paste -Wno-incompatible-function-pointer-types -Wno-incompatible-pointer-types
       "/clang:-ffile-prefix-map=$work=balloon-src"
       "/clang:-ivfsoverlay$kit/overlay.yaml" "/clang:-ivfsoverlay$work/overlay.yaml"
       -imsvc/windows-kit/km/crt -imsvc/windows-kit/km -imsvc/windows-kit/wdk-shared
       -imsvc/windows-kit/sdk-shared -imsvc/windows-kit/kmdf
       -I/balloon-src/VirtIO -I/balloon-src/VirtIO/WDF -I/balloon-src/Balloon/sys)

objects=()
for unit in "$work"/Balloon/sys/*.c "$work"/VirtIO/*.c "$work"/VirtIO/WDF/*.c "$work/port_io.c"; do
    object=$work/$(echo "${unit#"$work"/}" | tr / _).obj
    clang-cl "${flags[@]}" "/Fo$object" "$unit" 2>"$object.log" || { cat "$object.log" >&2; exit 1; }
    objects+=("$object")
done

libraries=(ntoskrnl.lib hal.lib BufferOverflowK.lib wdfdriverentry.lib wdfldr.lib ntstrsafe.lib wdmsec.lib)
lld-link "/OUT:$work/balloon.sys" /DRIVER /SUBSYSTEM:NATIVE /ENTRY:FxDriverEntry /NODEFAULTLIB /MANIFEST:NO \
         /TSAWARE:NO /OPT:REF /Brepro "${objects[@]}" "${libraries[@]/#/$kit/lib/x64/}"

mkdir -p "$out"
sed "s|^DriverVer *=.*|DriverVer = $driver_ver\r|" "$stock_inf" > "$work/balloon.inf"
grep -q "^DriverVer = $driver_ver" "$work/balloon.inf" || { echo "balloon driver: $stock_inf has no DriverVer line" >&2; exit 1; }
install -m 644 "$work/balloon.sys" "$work/balloon.inf" "$out/"
