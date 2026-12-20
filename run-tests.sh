#!/bin/sh
# Run from a clean VM as root. Keep dmesg intact; bracket the run with a marker.
set -eu
cd "$(dirname "$0")"
mode=${1:-normal}
case "$mode" in
    normal) module=./sbpipe.ko ;;
    --mutant) module=./tests/mutant/sbpipe.ko ;;
    *) echo "usage: $0 [--mutant]" >&2; exit 2 ;;
esac
[ "$(id -u)" = 0 ] || { echo "Run as root" >&2; exit 2; }
[ "$(nproc)" -ge 2 ] || { echo "Need at least two CPUs" >&2; exit 2; }
[ -f "$module" ] && [ -x tests/functional ] && [ -x tests/stress ] ||
    { echo "Build the module and tests first" >&2; exit 2; }
[ ! -e /sys/module/sbpipe ] && [ ! -e /dev/sbpipe0 ] && [ ! -e /dev/sbpipe1 ] ||
    { echo "sbpipe already present; start with a clean VM" >&2; exit 2; }

out=logs/$mode
mkdir -p "$out"
marker="sbpipe-test-start-$$-$(date +%s)"
echo "<6>$marker" > /dev/kmsg
loaded=0

unload() {
    rmmod sbpipe || return 1
    loaded=0
    for i in $(seq 1 100); do
        if [ ! -e /sys/module/sbpipe ] && [ ! -e /sys/class/sbpipe ] &&
           [ ! -e /dev/sbpipe0 ] && [ ! -e /dev/sbpipe1 ] &&
           ! grep -q ' sbpipe$' /proc/devices; then
            return 0
        fi
        sleep 0.03
    done
    echo "FAIL stale sbpipe resources"
    return 1
}

finish() {
    rc=$?
    trap - EXIT
    set +e
    if [ "$loaded" = 1 ]; then unload || rc=1; fi
    if dmesg -s 4194304 > "$out/dmesg.log" &&
       sed -n "/$marker/,\$p" "$out/dmesg.log" > "$out/interval.log" &&
       [ -s "$out/interval.log" ]; then
        grep -Ei '(^|[^[:alnum:]_])(oops|BUG|WARNING)([^[:alnum:]_]|$)' "$out/interval.log"
        if [ "$?" = 1 ]; then
            echo "PASS T12 dmesg: no oops, BUG or WARNING"
        else
            echo "FAIL T12 kernel diagnostics"
            rc=1
        fi
    else
        echo "FAIL T12 incomplete kernel log"
        rc=1
    fi
    echo "RESULT mode=$mode exit=$rc"
    exit "$rc"
}
trap finish EXIT
trap 'exit 1' HUP INT TERM

load() {
    insmod "$module" "$@"
    loaded=1
    for i in $(seq 1 100); do
        if [ -c /dev/sbpipe0 ] && [ -c /dev/sbpipe1 ]; then return; fi
        sleep 0.03
    done
    echo "FAIL missing device nodes"
    exit 1
}

echo "kernel=$(uname -r) arch=$(uname -m) CPUs=$(nproc) mode=$mode"
if [ "$mode" = --mutant ]; then
    load capacity=97
    tests/functional reader
    exit 0
fi
if insmod "$module" capacity=63 2>"$out/invalid.log"; then
    loaded=1
    echo "FAIL accepted capacity=63"
    exit 1
fi
load
tests/functional default
exec 9<>/dev/sbpipe0
if rmmod sbpipe 2>"$out/busy.log"; then
    echo "FAIL removed module with open descriptor"
    exit 1
fi
[ -d /sys/module/sbpipe ]
exec 9>&-
unload
echo "PASS T10 busy rmmod refused, clean removal after close"
load capacity=97
tests/functional suite
unload
load capacity=257
tests/stress
unload
