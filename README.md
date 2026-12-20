# sbpipe - Linux Character Device Driver

## 1. Giới thiệu

Bài tập lớn môn Lập trình điều khiển thiết bị, phát triển từ `simplebuf`
của Lab 5. Thay vì đọc và ghi theo vị trí, các tiến trình trao đổi dữ liệu
theo thứ tự vào trước, ra trước (FIFO).

## 2. Chức năng

- Hai thiết bị `/dev/sbpipe0` và `/dev/sbpipe1` dùng chung major cấp phát
  động nhưng có bộ đệm vòng, mutex và hàng đợi riêng. Không hỗ trợ
  `lseek()` (lỗi `ESPIPE`).
- Đọc lấy dữ liệu ra khỏi FIFO. Nếu FIFO rỗng, bên đọc chờ khi còn file
  mở để ghi, kể cả `O_RDWR`; nếu không còn bên ghi thì trả về 0 (EOF).
- Ghi từ 1 đến 64 byte cần đủ chỗ cho cả khối, không xen byte với lần ghi
  khác. Yêu cầu lớn hơn có thể ghi một phần. Khi đầy, bên ghi chờ.
- Với `O_NONBLOCK`, thao tác phải chờ dữ liệu hoặc chỗ trống trả lỗi
  `EAGAIN`. `poll()` báo `POLLIN` khi có dữ liệu và `POLLOUT` khi còn
  ít nhất một ô trống, không nhất thiết đủ cho một khối 64 byte.

## 3. Cấu trúc thư mục

```text
sbpipe-project/
├── tests/
│   ├── check.h             Hàm và macro kiểm tra dùng chung
│   ├── functional.c        Kiểm thử chức năng
│   ├── stress.c            Kiểm thử đồng thời bằng pthreads
│   ├── sleep-locked.patch  Bản vá tạo lỗi cho T05
│   └── vm.sh               Chạy đối chứng trong QEMU x86-64
├── .gitattributes
├── .gitignore
├── Makefile
├── README.md
├── run-tests.sh            Script chạy bộ kiểm thử
└── sbpipe.c                Mã nguồn driver
```

## 4. Môi trường và yêu cầu

Môi trường chính: Ubuntu Server x86-64 trên VirtualBox, Linux 7.0,
ít nhất 2 CPU. Cần quyền root để nạp, gỡ module và đọc nhật ký kernel.
Chạy các lệnh từ thư mục gốc của dự án.

```bash
uname -rm
nproc
systemd-detect-virt
sudo apt update
sudo apt install build-essential linux-headers-$(uname -r) kmod patch pahole
```

## 5. Biên dịch

```bash
make W=1
modinfo ./sbpipe.ko
```

[Makefile](Makefile) tạo `sbpipe.ko`, `tests/functional` và `tests/stress`.
Nếu thiếu `vmlinux`, Kbuild có thể bỏ qua bước tạo BTF dù đã cài `pahole`.

## 6. Nạp và gỡ module

| Tham số | Mặc định | Ý nghĩa |
| --- | --- | --- |
| `capacity` | `4096` | Dung lượng mỗi FIFO (byte). Tối thiểu 64 để chứa được một lần ghi nguyên tử lớn nhất. |
| `trace` | `0` | `1` ghi nhật ký mở, đóng và đọc/ghi thành công; `0` tắt nhật ký này. |

```bash
sudo insmod ./sbpipe.ko capacity=4096 trace=0
ls -l /dev/sbpipe0 /dev/sbpipe1
```

Giữ module đã nạp để thử mục 7. Sau khi đóng hết file thiết bị, gỡ bằng:

```bash
sudo rmmod sbpipe
```

## 7. Sử dụng thiết bị

Với module vừa nạp, ghi vào thiết bị 0 rồi đọc hai lần:

```bash
printf 'hello\n' | sudo tee /dev/sbpipe0 >/dev/null
sudo cat /dev/sbpipe0
sudo cat /dev/sbpipe0
```

Lần đầu in `hello`. Lần sau không in gì vì dữ liệu đã được lấy ra và
`tee` đã đóng file. Nếu chạy `cat` trước khi có bên ghi, FIFO rỗng cũng trả EOF.

## 8. Kiểm thử

### Bản chuẩn trên Ubuntu VM

Gỡ module nếu đã nạp thủ công. Không dùng hai thiết bị từ chương trình
khác trong lúc chạy test. Tạo thư mục log bằng tài khoản hiện tại để sau đó
có thể chạy QEMU không cần quyền root.

```bash
mkdir -p logs
sudo ./run-tests.sh
echo $?
```

[Script chính](run-tests.sh) tự nạp và gỡ module theo từng cấu hình.
Mã thoát `0` khi tất cả test đạt; khác `0` khi có lỗi hoặc thiếu điều kiện chạy.
Mỗi lượt lưu nhật ký kernel riêng dưới `logs/normal/`. T12 kiểm tra từ
lúc bắt đầu đến sau khi gỡ module, kể cả khi test khác thất bại.
Thiếu mốc hoặc không đọc được nhật ký cũng là lỗi.

| Mã | Nội dung kiểm tra |
| --- | --- |
| T01 | Major/minor, mặc định 4096 byte, từ chối dung lượng 63 byte. |
| T02 | FIFO quay vòng, đọc/ghi một phần, không đọc lặp. |
| T03 | Hai thiết bị độc lập, `ESPIPE`, đọc hết dữ liệu trước EOF. |
| T04 | `O_NONBLOCK`, `EAGAIN`, độ dài 0, ghi 1–64 byte và 65 byte. |
| T05 | Đọc chờ dữ liệu hoặc chờ bên ghi cuối cùng đóng file. |
| T06 | Ghi chờ khi đầy; so sánh ngưỡng 64 và 65 byte. |
| T07 | Ngắt đọc/ghi bằng `SIGUSR1`; nhận `EINTR` khi không dùng `SA_RESTART`. |
| T08 | `EFAULT` ở cả hai đoạn khi quay vòng, dữ liệu hợp lệ không đổi. |
| T09 | Mặt nạ `poll()` và đánh thức theo cả hai hướng. |
| T10 | Từ chối gỡ khi còn file mở; dọn tài nguyên sau khi gỡ. |
| T11 | 4 luồng ghi, 4 luồng đọc, ít nhất 60 giây; phát hiện mất, lặp và trộn khung 64 byte. |
| T12 | Phát hiện `oops`, `BUG` hoặc `WARNING` trong `dmesg`. |

<details>
<summary>Kiểm thử bổ sung: tái hiện bản lỗi và bản chuẩn trong QEMU x86-64</summary>

Chỉ chạy module cố ý gây lỗi trong máy ảo cách ly. Lệnh `make mutant`
áp dụng [bản vá](tests/sleep-locked.patch) lên bản sao trong
`tests/mutant/`, không sửa [driver chuẩn](sbpipe.c).
[Script QEMU](tests/vm.sh) dùng 2 vCPU, kernel Ubuntu x86-64 khớp với
headers và initramfs BusyBox, không gắn đĩa hay mạng của máy chính.

```bash
sudo apt install qemu-system-x86 busybox-static cpio
make W=1
make mutant W=1
./tests/vm.sh
echo $?
```

Nếu không đọc được ảnh kernel trong `/boot`, thay lệnh chạy QEMU bằng:

```bash
tmp=$(mktemp -d)
(cd "$tmp" && apt download "linux-image-$(uname -r)" && dpkg-deb -x linux-image-*.deb .)
KERNEL="$tmp/boot/vmlinuz-$(uname -r)" ./tests/vm.sh
echo $?
```

Trong QEMU, script chạy hai lượt:

1. `./run-tests.sh --mutant` chỉ chạy tình huống T05 và kiểm tra log.
   Bên đọc ngủ khi giữ mutex nên bên ghi không thể ghi. Sau 5 giây,
   `SIGALRM` ngắt tiến trình con. Mã thoát mong đợi của lượt này là `1`.
2. `./run-tests.sh` chạy T01–T12 trên bản chuẩn, mong đợi mã `0`.

Script QEMU trả `0` khi xác nhận đúng lỗi đối chứng, bản chuẩn đạt và
thu được nhật ký. Xem `test.log` và `dmesg.log` trong thư mục mới dưới
`logs/vm/`. Đây là kết quả của máy khách QEMU, không phải lần chạy
trực tiếp trên VirtualBox.

</details>

## 9. Dọn dẹp

Sau khi gỡ module, xóa các sản phẩm biên dịch và bản sao cố ý gây lỗi:

```bash
make clean
```

Lệnh này không xóa nhật ký kiểm thử.
