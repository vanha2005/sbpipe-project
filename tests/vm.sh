#!/bin/sh
# Khởi động kernel Ubuntu x86-64 trong QEMU cách ly, không gắn đĩa máy chính.
set -eu
cd "$(dirname "$0")/.."
kernel=${KERNEL:-/boot/vmlinuz-$(uname -r)}
qemu=${QEMU:-qemu-system-x86_64}
[ -r "$kernel" ] || { echo "Set KERNEL to a readable Ubuntu kernel image" >&2; exit 2; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
root=$tmp/root
mkdir -p "$root"/bin "$root"/dev "$root"/proc "$root"/sys "$root"/tests/mutant logs/vm
out=$(mktemp -d logs/vm/run.XXXXXX)
echo "QEMU logs: $out"
cp "$(command -v busybox)" "$root/bin/"
ln -s busybox "$root/bin/sh"
cp sbpipe.ko run-tests.sh "$root/"
cp tests/mutant/sbpipe.ko "$root/tests/mutant/"
for name in functional stress; do
    cc -O2 -static -pthread -Wall -Wextra -Werror "tests/$name.c" -o "$root/tests/$name"
done
cat > "$root/init" <<'INIT'
#!/bin/sh
export PATH=/bin
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
stty -F /dev/ttyS1 raw -echo
stty -F /dev/ttyS2 raw -echo
./run-tests.sh --mutant > /negative 2>&1
negative=$?
cat /negative
cat /negative > /dev/ttyS1
./run-tests.sh > /positive 2>&1
positive=$?
cat /positive
cat /positive > /dev/ttyS1
cat logs/normal/run.*/dmesg.log > /dev/ttyS2
echo "guest: mutant=$negative normal=$positive" | tee /dev/ttyS1
sleep 1
poweroff -f
INIT
chmod +x "$root/init"
(cd "$root"; find . -print0 | cpio --null -o -H newc) > "$tmp/initramfs.cpio"
timeout 360 "$qemu" -machine q35 -m 768 -smp 2 -cpu max -vga none -display none -nic none -no-reboot \
    -kernel "$kernel" -initrd "$tmp/initramfs.cpio" \
    -append "console=ttyS0 quiet panic=1 noapic" \
    -serial stdio -serial "file:$out/test.log" -serial "file:$out/dmesg.log"

# Đối chiếu mã thoát thực với log; không coi lỗi T12 là lỗi T05 mong đợi.
grep -qx 'guest: mutant=1 normal=0' "$out/test.log"
grep -qx 'RESULT mode=--mutant exit=1' "$out/test.log"
grep -qx 'child killed by signal 14 (alarm=14)' "$out/test.log"
grep -qx 'RESULT mode=normal exit=0' "$out/test.log"
[ "$(grep -c '^PASS T12 ' "$out/test.log")" = 2 ]
grep -q 'sbpipe: unregistered' "$out/dmesg.log"
[ "$(grep -c 'sbpipe-test-.*-end$' "$out/dmesg.log")" = 2 ]
