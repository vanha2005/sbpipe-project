#!/bin/sh
# Boot the Ubuntu x86-64 kernel with an isolated BusyBox initramfs.
set -eu
cd "$(dirname "$0")/.."
kernel=${KERNEL:-/boot/vmlinuz-$(uname -r)}
qemu=${QEMU:-qemu-system-x86_64}
[ -r "$kernel" ] || { echo "Set KERNEL to a readable Ubuntu kernel image" >&2; exit 2; }
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
mkdir -p "$root"/bin "$root"/dev "$root"/proc "$root"/sys "$root"/tests/mutant logs/vm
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
cat logs/normal/dmesg.log > /dev/ttyS2
echo "guest: mutant=$negative normal=$positive"
sleep 1
poweroff -f
INIT
chmod +x "$root/init"
(cd "$root"; find . -print0 | cpio --null -o -H newc) > logs/vm/initramfs.cpio
timeout 360 "$qemu" -machine q35 -m 768 -smp 2 -cpu max -vga none -display none -nic none -no-reboot \
    -kernel "$kernel" -initrd logs/vm/initramfs.cpio \
    -append "console=ttyS0 quiet panic=1 noapic" \
    -serial stdio -serial file:logs/vm/test.log -serial file:logs/vm/dmesg.log
grep -q '^RESULT mode=--mutant exit=1$' logs/vm/test.log
grep -q '^child killed by signal 14' logs/vm/test.log
grep -q '^RESULT mode=normal exit=0$' logs/vm/test.log
grep -q 'sbpipe: unregistered' logs/vm/dmesg.log
