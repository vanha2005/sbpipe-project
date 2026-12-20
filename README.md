# sbpipe — hai thiết bị FIFO trên Linux

Bài tập lớn Lập trình điều khiển thiết bị, học kỳ I 2026–2027.
Phát triển từ driver Lab 5 trong lịch sử Git của dự án.
[Báo cáo PDF](report/sbpipe.pdf) · [Log kiểm thử](report/test.log) · [dmesg](report/dmesg.log)

## Biên dịch trên Ubuntu x86-64

Dùng máy ảo Linux 7.0 có **ít nhất 2 CPU**. Cài đúng headers của kernel sẽ nạp module.

```sh
sudo apt update
sudo apt install build-essential linux-headers-$(uname -r) kmod patch
make W=1
```

Lệnh trên tạo `sbpipe.ko`, `tests/functional` và `tests/stress`. Có thể đặt
`KDIR=/đường/dẫn/headers` và `KCC=x86_64-linux-gnu-gcc` khi gọi make.
Thông báo bỏ qua BTF khi không có vmlinux không phải lỗi biên dịch.
Dọn sản phẩm build bằng `make clean`; log không bị xóa.

## Chạy toàn bộ test

**Cách 1 — kiểm thử module chuẩn ngay trong máy ảo Ubuntu.** Đóng các file
sbpipe và gỡ bản đang nạp trước khi bắt đầu. Script tự nạp/gỡ module theo
từng cấu hình. Không chạy song song với chương trình khác sử dụng sbpipe.

```sh
sudo ./run-tests.sh
```

Mã thoát 0 khi T01–T12 đều đạt. Khi lỗi, script dừng, thử gỡ module do nó
nạp và kiểm tra log kernel. Script ghi một mốc vào /dev/kmsg, giữ nguyên
dmesg hệ thống, lưu toàn bộ dmesg và phần từ mốc kiểm thử vào
`logs/normal/`. Mất mốc, không đọc được log, oops, BUG hay WARNING đều
làm lần chạy thất bại. Muốn lưu cả đầu ra, dùng
`sudo ./run-tests.sh >test-run.txt 2>&1` và kiểm tra `echo $?` ngay sau đó.
Nếu Secure Boot từ chối module chưa ký, dùng cách 2.

**Cách 2 — tái hiện cả bản lỗi và bản chuẩn trong máy ảo tách biệt.**
Không cần quyền root để khởi chạy QEMU. Dùng kernel Ubuntu x86-64 khớp
headers, BusyBox liên kết tĩnh, 2 vCPU và initramfs chỉ chứa công cụ test.
Không gắn đĩa hoặc mạng của máy thật. Nếu không đọc được ảnh trong /boot,
có thể giải nén gói kernel đúng phiên bản như sau:

```sh
sudo apt install qemu-system-x86 busybox-static cpio
make W=1
make mutant W=1
tmp=$(mktemp -d)
(cd "$tmp" && apt download "linux-image-$(uname -r)" && dpkg-deb -x linux-image-*.deb .)
KERNEL="$tmp/boot/vmlinuz-$(uname -r)" ./tests/vm.sh
```

Nếu ảnh trong /boot đọc được, chỉ cần `./tests/vm.sh` sau khi build.
Thư mục `logs/vm/` chứa đầu ra hai lần chạy và dmesg. Script máy ảo
trả 0 khi T05 trên bản lỗi bị watchdog ngắt đúng dự kiến, bản chuẩn qua
toàn bộ test và đã thu được dmesg. Tùy tốc độ giả lập, cần chờ vài phút.

**Đối chứng âm:** `make mutant` áp dụng [bản vá](tests/sleep-locked.patch)
vào bản sao trong `tests/mutant/`, không sửa driver gốc. Chỉ trong máy
ảo dùng riêng cho thử nghiệm, `sudo ./run-tests.sh --mutant` chạy lại
T05 trên module lỗi. Kết quả mong đợi là **exit 1**, vì reader ngủ mà
giữ mutex nên writer không thể ghi. Watchdog 5 giây gửi SIGALRM để phá
vòng chờ. Không cài module lỗi vào hệ thống đang sử dụng.

## Dùng thử thủ công

```sh
sudo insmod ./sbpipe.ko capacity=4096 trace=0
ls -l /dev/sbpipe[01]
printf 'hello\n' | sudo tee /dev/sbpipe0 >/dev/null
sudo cat /dev/sbpipe0
sudo rmmod sbpipe
```

- Mỗi minor có FIFO, mutex và hai hàng đợi riêng. Dữ liệu còn lại sau
  khi đóng file được giữ đến khi đọc hoặc gỡ module. Không hỗ trợ seek.
- `capacity` mặc định 4096 byte, tối thiểu 64 để một lần ghi nguyên tử
  luôn có thể hoàn thành khi FIFO trống. `trace=1` bật log I/O.
- Đọc trên FIFO rỗng chỉ chờ nếu còn file mở để ghi (kể cả O_RDWR).
  Khi không có writer, đọc hết dữ liệu thì nhận EOF. Vì vậy chạy
  `cat` trước khi mở writer có thể kết thúc ngay.
- Ghi 1–64 byte cần đủ chỗ cho toàn bộ yêu cầu; ghi lớn hơn có thể
  trả về số byte nhỏ hơn. O_NONBLOCK trả EAGAIN thay vì chờ.
  POLLOUT chỉ bảo đảm có chỗ cho ít nhất một byte.
- [Driver](sbpipe.c) · [Bộ test chức năng](tests/functional.c) ·
  [Stress pthread](tests/stress.c) · [Script chính](run-tests.sh).
  Mô tả từng test, bảng đối chiếu đặc tả và kết quả ở trong báo cáo.
