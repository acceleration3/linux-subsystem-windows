#!/bin/sh
# Puts back what "Strip to minimum" of LSW 0.3.5 and older wrongly took out of a Windows guest:
# the side-by-side assemblies of the component store. Without them property sheets and wizards do
# not open (file Properties, an Options dialog, the New Simple Volume wizard).
#
#   repair-stripped-guest.sh <Windows ISO> [output folder]
#
# Give it the Windows ISO the guest was installed from, as downloaded and not the one LSW trimmed.
# It writes a folder with the missing files and a repair.cmd. Share that folder with the guest and
# run repair.cmd there as administrator, then restart Windows. It only adds files that are missing.
set -eu

iso=${1:?usage: repair-stripped-guest.sh <Windows ISO> [output folder]}
out=${2:-$PWD/lsw-strip-repair}

for tool in 7z wimlib-imagex; do
    command -v "$tool" >/dev/null || { echo "$tool is needed and is not installed" >&2; exit 1; }
done
[ -r "$iso" ] || { echo "cannot read $iso" >&2; exit 1; }

mkdir -p "$out"
work=$(mktemp -d "$out/.work.XXXXXX")
trap 'rm -rf "$work"' EXIT

echo "Reading the Windows image out of the ISO (several GiB, a few minutes)..."
7z x -y -o"$work" "$iso" 'sources/install*.wim' 'sources/install*.esd' 'sources/install*.swm' \
    >/dev/null || true
image=
for candidate in "$work/sources/install.wim" "$work/sources/install.esd" "$work/sources/install.swm"; do
    [ -f "$candidate" ] && { image=$candidate; break; }
done
[ -n "$image" ] || { echo "no sources/install.wim, .esd or .swm in $iso" >&2; exit 1; }

# Only a split image has further parts to name; a .wim or .esd is whole.
read_image() {
    command=$1
    shift
    case $image in
        *.swm) wimlib-imagex "$command" "$image" 1 --ref="$work/sources/install*.swm" "$@" ;;
        *) wimlib-imagex "$command" "$image" 1 "$@" ;;
    esac
}

# Assemblies under these two public keys are loaded straight from the store and exist nowhere else.
read_image dir --path=/Windows/WinSxS > "$work/all" ||
    { echo "cannot read the component store of ${image##*/}" >&2; exit 1; }
awk -F/ 'NF == 4 && $4 ~ /_(6595b64144ccf1df|1fc8b3b9a1e18e3b)_/' "$work/all" > "$work/list"
count=$(wc -l < "$work/list")
[ "$count" -gt 0 ] || { echo "the image has no side-by-side assemblies; is it a trimmed ISO?" >&2; exit 1; }

rm -rf "$out/Windows"
read_image extract "@$work/list" --dest-dir="$out" --preserve-dir-structure --no-acls \
    --no-attributes >"$work/extract.log" 2>&1 ||
    { tail -n 5 "$work/extract.log" >&2; echo "cannot read the assemblies out of ${image##*/}" >&2; exit 1; }

cat > "$out/repair.cmd" <<'CMD'
@echo off
rem Adds the side-by-side assemblies a stripped Windows is missing. Run as administrator.
net session >nul 2>&1
if errorlevel 1 (
    echo Right-click repair.cmd and choose "Run as administrator".
    pause
    exit /b 1
)
rem /B writes with the backup privilege, which the store's permissions need.
rem /XC /XN /XO leave every file that exists alone: only missing ones are added.
robocopy "%~dp0Windows\WinSxS" "%SystemRoot%\WinSxS" /E /B /XC /XN /XO /R:1 /W:1 /NFL /NDL /NP /NJH
if errorlevel 8 (
    echo.
    echo Some files could not be copied. Nothing that existed was changed.
    pause
    exit /b 1
)
echo.
echo Done. Restart Windows.
pause
CMD
sed -i 's/$/\r/' "$out/repair.cmd"

echo "$count assemblies are in $out"
echo "Share that folder with the guest, run repair.cmd there as administrator, restart Windows."
