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
│   └── sleep-locked.patch  Bản vá tạo lỗi cho T05
├── .gitattributes
├── .gitignore
├── Makefile
├── README.md
├── run-tests.sh            Script chạy bộ kiểm thử
└── sbpipe.c                Mã nguồn driver
```

## 4. Môi trường và yêu cầu

Nền tảng đã chọn: **Oracle VirtualBox**, Ubuntu Server 26.04.1 LTS
x86-64, kernel `7.0.0-48-generic`, 2 CPU, RAM cấu hình 4 GB.
Chạy các lệnh sau trong Terminal của máy ảo, tại thư mục gốc dự án.

```bash
grep '^PRETTY_NAME=' /etc/os-release
uname -rm
systemd-detect-virt
nproc
free -h
```

Kiểm tra `systemd-detect-virt` trả về `oracle` và `nproc` trả về 2.
RAM Linux sử dụng được có thể thấp hơn dung lượng cấu hình trên VirtualBox.
Nếu thiếu công cụ biên dịch hoặc headers của kernel đang chạy, cài bằng:

```bash
sudo apt update
sudo apt install build-essential linux-headers-$(uname -r) kmod patch pahole
```

## 5. Biên dịch

```bash
make clean
make W=1
modinfo ./sbpipe.ko
```

[Makefile](Makefile) tạo `sbpipe.ko`, `tests/functional` và `tests/stress`.
Kiểm tra `vermagic` khớp phiên bản kernel ở mục 4. Nếu thiếu `vmlinux`,
Kbuild có thể bỏ qua bước tạo BTF dù đã cài `pahole`.

## 6. Nạp và gỡ module

| Tham số | Mặc định | Ý nghĩa |
| --- | --- | --- |
| `capacity` | `4096` | Dung lượng mỗi FIFO (byte). Tối thiểu 64 để chứa được một lần ghi nguyên tử lớn nhất. |
| `trace` | `0` | `1` ghi nhật ký mở, đóng và đọc/ghi thành công; `0` tắt nhật ký này. |

```bash
sudo insmod ./sbpipe.ko capacity=4096 trace=0
ls -l /dev/sbpipe0 /dev/sbpipe1
```

Giữ module để dùng thử ở mục 7. Chỉ gỡ bằng `sudo rmmod sbpipe`
sau khi đã đóng hết các file thiết bị.

## 7. Sử dụng thiết bị

Với module vừa nạp, ghi vào thiết bị 0 rồi đọc hai lần:

```bash
printf 'hello\n' | sudo tee /dev/sbpipe0 >/dev/null
sudo cat /dev/sbpipe0
sudo cat /dev/sbpipe0
```

Lần đầu in `hello`. Lần sau không in gì vì dữ liệu đã được lấy ra và
`tee` đã đóng file. Nếu chạy `cat` trước khi có bên ghi, FIFO rỗng cũng trả EOF.

Gỡ module trước khi chạy bộ kiểm thử:

```bash
sudo rmmod sbpipe
```

## 8. Kiểm thử

### 8.1. Bản chuẩn

Không nạp sẵn module và không dùng hai thiết bị từ chương trình khác.
[Script chính](run-tests.sh) tự nạp và gỡ module theo từng cấu hình.

```bash
sudo ./run-tests.sh
rc=$?
echo "Mã thoát bản chuẩn: $rc"
```

Mã `0` nghĩa là T01–T12 đều đạt. Nếu khác `0`, kiểm tra nhật ký trước
khi kết luận. T01 cố nạp với `capacity=63` và T10 cố gỡ khi còn file mở:
hai lệnh này **phải bị từ chối**. Thông báo lỗi của chúng được giữ trong log.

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

### 8.2. Đối chứng lỗi đồng thời

Chỉ thực hiện khi đã lưu công việc và gỡ bản chuẩn. Nên tạo snapshot của
máy ảo VirtualBox trước khi thử module cố ý gây lỗi. Chạy hai lệnh sau
riêng biệt; chỉ chạy lệnh thứ hai nếu biên dịch thành công.

```bash
make mutant W=1
sudo ./run-tests.sh --mutant
rc=$?
echo "Mã thoát bản lỗi: $rc"
```

`make mutant` áp dụng [bản vá](tests/sleep-locked.patch) lên bản sao trong
`tests/mutant/`, không thay đổi [driver chuẩn](sbpipe.c). Chế độ
`--mutant` chỉ chạy T05 và kiểm tra nhật ký T12. Bên đọc cố ý giữ mutex
khi ngủ nên bên ghi không thể ghi dữ liệu để đánh thức nó.

Chỉ xác nhận đã phát hiện đúng lỗi nếu T05 bị watchdog ngắt bằng
`SIGALRM` sau 5 giây, T12 đạt và mã thoát là `1`. Mã `1` riêng lẻ không
đủ làm bằng chứng. Mã `0` nghĩa là T05 không phát hiện lỗi.

### 8.3. Lưu bằng chứng

Mỗi lần chạy với `sudo` tạo thư mục mới dưới `logs/normal/` hoặc
`logs/mutant/`. Xem đường dẫn ở dòng `Logs:` trên Terminal.

- `test.log`: toàn bộ đầu ra chuẩn và thông báo lỗi của lần chạy, gồm
  thông tin máy, kết quả từng test đã chạy và mã thoát.
- `dmesg.log`: toàn bộ đầu ra `dmesg` còn trong bộ đệm kernel tại thời
  điểm kết thúc, không lọc và không xóa nhật ký hệ thống.
- `interval.log`: phần log từ mốc bắt đầu dùng cho T12. Mất mốc đầu/cuối,
  không đọc được log hoặc có oops, BUG, WARNING đều làm kiểm thử thất bại.

Giữ nguyên hai tệp đầu của từng lượt để làm phụ lục. Không ghép kết quả
từ những lần chạy khác nhau.

## 9. Dọn dẹp

Sau khi gỡ module, xóa các sản phẩm biên dịch và bản sao cố ý gây lỗi:

```bash
make clean
```

Lệnh này không xóa nhật ký kiểm thử.
