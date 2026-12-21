#!/bin/bash
# Đánh dấu khoảng kiểm thử, không xóa nhật ký hệ thống.
set -eu
cd "$(dirname "$0")"
mode=${1:-normal}
case "$mode" in
    normal) module=./sbpipe.ko ;;
    --mutant) module=./tests/mutant/sbpipe.ko ;;
    *) echo "usage: $0 [--mutant]" >&2; exit 2 ;;
esac
[ "$(id -u)" = 0 ] || { echo "Run as root" >&2; exit 2; }
log_dir="logs/${mode#--}"
mkdir -p "$log_dir"
out=$(mktemp -d "$log_dir/run.XXXXXX")
# Ghi cả stdout và stderr nhưng giữ nguyên mã thoát của chương trình test.
exec 3>&1 4>&2
exec > >(tee "$out/test.log") 2>&1
logger=$!
marker="sbpipe-test-$$-${out##*/}"
loaded=0

unload() {
    rmmod sbpipe || return 1
    loaded=0
    for i in $(seq 1 100); do
        if [ ! -e /sys/module/sbpipe ] && [ ! -e /sys/class/sbpipe ] &&
           [ ! -e /dev/sbpipe0 ] && [ ! -e /dev/sbpipe1 ]; then
            # grep trả 1 nếu không tìm thấy, 2 nếu không đọc được file.
            if grep -q ' sbpipe$' /proc/devices; then
                sleep 0.03
                continue
            else
                [ "$?" = 1 ] || return 1
                return 0
            fi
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
    if [ "$loaded" = 1 ]; then unload || rc=2; fi
    # Không nhầm lỗi dọn dẹp hoặc mất log với lỗi T05 dự kiến (mã 1).
    echo "<6>$marker-end" > /dev/kmsg || rc=2
    if dmesg --color=never > "$out/dmesg.log" &&
       sed -n "/$marker-start/,\$p" "$out/dmesg.log" > "$out/interval.log" &&
       grep -Fq "$marker-end" "$out/interval.log"; then
        grep -Ei '(^|[^[:alnum:]_])(oops|BUG|WARNING)([^[:alnum:]_]|$)' "$out/interval.log"
        if [ "$?" = 1 ]; then
            echo "PASS T12 dmesg: no oops, BUG or WARNING"
        else
            echo "FAIL T12 kernel diagnostics"
            rc=2
        fi
    else
        echo "FAIL T12 incomplete kernel log"
        rc=2
    fi
    echo "RESULT mode=$mode exit=$rc"
    # Đóng đầu ghi trước khi đợi tee ghi xong dòng cuối.
    exec 1>&3 2>&4 3>&- 4>&-
    wait "$logger" || { echo "Cannot save test.log" >&2; rc=2; }
    if [ -n "${SUDO_UID:-}" ]; then
        chown "$SUDO_UID" "$out"/*.log "$out" || rc=2
    fi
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

echo "Logs: $out"
echo "<6>$marker-start" > /dev/kmsg
date --iso-8601=seconds
grep '^PRETTY_NAME=' /etc/os-release
echo "machine=$(cat /sys/class/dmi/id/product_name) virt=$(systemd-detect-virt)"
echo "kernel=$(uname -r) arch=$(uname -m) CPUs=$(nproc) mode=$mode"
grep '^MemTotal:' /proc/meminfo
[ "$(nproc)" -ge 2 ] || { echo "Need at least two CPUs" >&2; exit 2; }
[ -f "$module" ] && [ -x tests/functional ] && [ -x tests/stress ] ||
    { echo "Build the module and tests first" >&2; exit 2; }
[ ! -e /sys/module/sbpipe ] && [ ! -e /dev/sbpipe0 ] && [ ! -e /dev/sbpipe1 ] ||
    { echo "sbpipe already present; unload it first" >&2; exit 2; }

if [ "$mode" = --mutant ]; then
    load capacity=97
    tests/functional reader
    exit 0
fi
echo "RUN  T01 insmod with capacity=63 must fail"
if insmod "$module" capacity=63; then
    loaded=1
    echo "FAIL accepted capacity=63"
    exit 1
fi
load
tests/functional default
exec 9<>/dev/sbpipe0
echo "RUN  T10 rmmod with an open file must fail"
if rmmod sbpipe; then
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
