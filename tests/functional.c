// SPDX-License-Identifier: GPL-2.0
#include "check.h"
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>

#define CAP 97
#define ERR(call, code) CHECK((call) == -1 && errno == (code))

static char data[CAP * 2];

static void expect_bytes(int fd, const char *expected, size_t n)
{
	char buf[CAP * 2];
	CHECK(n <= sizeof(buf));
	CHECK(read(fd, buf, n) == (ssize_t)n);
	CHECK(!memcmp(buf, expected, n));
}

static void check_default(void)
{
	struct stat a, b;
	char src[4097] = {0}, dst[4097];
	int fd = open_dev(DEV0, O_RDWR | O_NONBLOCK);

	CHECK(!fstat(fd, &a) && !stat(DEV1, &b));
	CHECK(S_ISCHR(a.st_mode) && S_ISCHR(b.st_mode));
	CHECK(major(a.st_rdev) == major(b.st_rdev));
	CHECK(minor(a.st_rdev) == 0 && minor(b.st_rdev) == 1);
	CHECK(write(fd, src, sizeof(src)) == 4096);
	ERR(write(fd, src, 1), EAGAIN);
	CHECK(read(fd, dst, sizeof(dst)) == 4096 && !memcmp(src, dst, 4096));
	close(fd);
	printf("PASS T01 major=%u minors=0,1 default=4096\n", major(a.st_rdev));
}

static void fifo(void)
{
	int fd = open_dev(DEV0, O_RDWR | O_NONBLOCK);
	char buf[CAP * 2];

	CHECK(write(fd, data, 80) == 80);
	expect_bytes(fd, data, 70);
	CHECK(write(fd, data + 80, 100) == 87);
	CHECK(read(fd, buf, sizeof(buf)) == CAP && !memcmp(buf, data + 70, CAP));
	ERR(read(fd, buf, 1), EAGAIN);
	close(fd);
	puts("PASS T02 FIFO, partial I/O, wrap, consume once");
}

static void independence(void)
{
	int a = open_dev(DEV0, O_RDWR | O_NONBLOCK);
	int b = open_dev(DEV1, O_RDONLY | O_NONBLOCK);
	int w;

	ERR(lseek(a, 0, SEEK_SET), ESPIPE);
	ERR(lseek(b, 0, SEEK_END), ESPIPE);
	CHECK(write(a, data, CAP) == CAP);
	CHECK(read(b, data, 1) == 0);
	w = open_dev(DEV1, O_WRONLY);
	CHECK(write(w, "xy", 2) == 2);
	close(w);
	expect_bytes(b, "xy", 2);
	CHECK(read(b, data, 1) == 0);
	expect_bytes(a, data, CAP);
	close(a);
	close(b);
	puts("PASS T03 independent streams, ESPIPE, drain before EOF");
}

static void nonblock(void)
{
	int fd = open_dev(DEV0, O_RDWR | O_NONBLOCK);
	char buf[CAP];

	CHECK(read(fd, buf, 0) == 0);
	ERR(read(fd, buf, 1), EAGAIN);
	for (int n = 1; n <= 64; n++) {
		int fill = CAP - n + 1;
		CHECK(write(fd, data, fill) == fill);
		ERR(write(fd, data, n), EAGAIN);
		expect_bytes(fd, data, 1);
		CHECK(write(fd, data, n) == n);
		CHECK(write(fd, data, 0) == 0);
		ERR(write(fd, data, 1), EAGAIN);
		expect_bytes(fd, data + 1, fill - 1);
		expect_bytes(fd, data, n);
	}
	CHECK(write(fd, data, CAP - 1) == CAP - 1);
	CHECK(write(fd, data + CAP - 1, 65) == 1);
	expect_bytes(fd, data, CAP);
	close(fd);
	puts("PASS T04 O_NONBLOCK, zero length, atomic 1..64, partial 65");
}

/* Xác nhận tiến trình con đang ngủ có thể ngắt, không đoán bằng độ trễ. */
static void sleeping(pid_t pid)
{
	char path[64], line[512];

	snprintf(path, sizeof(path), "/proc/%d/stat", pid);
	for (int i = 0; i < 2000; i++) {
		FILE *fp = fopen(path, "r");
		CHECK(fp && fgets(line, sizeof(line), fp));
		fclose(fp);
		char state = strrchr(line, ')')[2];
		CHECK(state != 'Z');
		if (state == 'S')
			return;
		usleep(1000);
	}
	CHECK(0 && "child did not sleep");
}

static void join_child(pid_t pid)
{
	int status;
	CHECK(waitpid(pid, &status, 0) == pid);
	if (WIFSIGNALED(status)) {
		fprintf(stderr, "child killed by signal %d (alarm=%d)\n",
			WTERMSIG(status), SIGALRM);
		if (WTERMSIG(status) == SIGALRM)
			fprintf(stderr, "FAIL child did not complete I/O before watchdog\n");
		_exit(1);
	}
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static pid_t child(void)
{
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid)
		alarm(5);
	return pid;
}

static void blocking_read(void)
{
	int r = open_dev(DEV0, O_RDONLY);
	int w = open_dev(DEV0, O_WRONLY);
	pid_t pid;

	puts("RUN  T05 empty read -> writer wakeup (5s watchdog)");
	pid = child();
	if (!pid) {
		close(w);
		expect_bytes(r, "R", 1);
		_exit(0);
	}
	sleeping(pid);
	CHECK(write(w, "R", 1) == 1);
	join_child(pid);

	int other = open_dev(DEV0, O_WRONLY);
	pid = child();
	if (!pid) {
		char c;
		close(w);
		close(other);
		CHECK(read(r, &c, 1) == 0);
		_exit(0);
	}
	sleeping(pid);
	close(w);
	usleep(20000);
	sleeping(pid);
	close(other);
	join_child(pid);
	close(r);
	puts("PASS T05 reader wakes on data and last writer close");
}

static void blocking_write(void)
{
	int fd = open_dev(DEV0, O_RDWR);
	CHECK(write(fd, data, CAP) == CAP);
	pid_t pid = child();
	if (!pid) {
		CHECK(write(fd, data + CAP, 64) == 64);
		_exit(0);
	}
	sleeping(pid);
	expect_bytes(fd, data, 63);
	usleep(20000);
	sleeping(pid);
	expect_bytes(fd, data + 63, 1);
	join_child(pid);
	expect_bytes(fd, data + 64, CAP);

	CHECK(write(fd, data, CAP) == CAP);
	pid = child();
	if (!pid) {
		CHECK(write(fd, data + CAP, 65) == 1);
		_exit(0);
	}
	sleeping(pid);
	expect_bytes(fd, data, 1);
	join_child(pid);
	expect_bytes(fd, data + 1, CAP);
	close(fd);
	puts("PASS T06 full FIFO: 64 waits for 64 slots, 65 accepts one");
}

static volatile sig_atomic_t caught;

static void handler(int sig)
{
	caught = sig;
}

static void signals(void)
{
	struct sigaction action = { .sa_handler = handler };
	int fd = open_dev(DEV0, O_RDWR);

	sigemptyset(&action.sa_mask);
	CHECK(!sigaction(SIGUSR1, &action, NULL));
	for (int writing = 0; writing <= 1; writing++) {
		if (writing)
			CHECK(write(fd, data, CAP) == CAP);
		pid_t pid = child();
		if (!pid) {
			char c;
			if (writing)
				ERR(write(fd, "X", 1), EINTR);
			else
				ERR(read(fd, &c, 1), EINTR);
			CHECK(caught == SIGUSR1);
			_exit(0);
		}
		sleeping(pid);
		CHECK(!kill(pid, SIGUSR1));
		join_child(pid);
	}
	expect_bytes(fd, data, CAP);
	close(fd);
	puts("PASS T07 SIGUSR1 interrupts sleeping read and write (EINTR)");
}

/* Dùng minor 1 lần đầu để đặt head tại CAP-4, buộc sao chép qua biên. */
static void faults(void)
{
	long page = sysconf(_SC_PAGESIZE);
	char *mem = mmap(NULL, page * 2, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	int fd = open_dev(DEV1, O_RDWR | O_NONBLOCK);
	char buf[16];

	CHECK(page > 0 && mem != MAP_FAILED);
	CHECK(!mprotect(mem + page, page, PROT_NONE));
	CHECK(write(fd, data, CAP - 2) == CAP - 2);
	expect_bytes(fd, data, CAP - 4);
	ERR(write(fd, mem + page, 8), EFAULT);
	ERR(write(fd, mem + page - 2, 8), EFAULT);
	CHECK(write(fd, data + CAP - 2, 8) == 8);
	ERR(read(fd, mem + page, 10), EFAULT);
	ERR(read(fd, mem + page - 4, 10), EFAULT);
	CHECK(read(fd, buf, sizeof(buf)) == 10 && !memcmp(buf, data + CAP - 4, 10));
	ERR(read(fd, buf, 1), EAGAIN);
	CHECK(!munmap(mem, page * 2));
	close(fd);
	puts("PASS T08 EFAULT on first/second segment leaves FIFO intact");
}

static void readiness(int fd, short expected)
{
	struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT };
	CHECK(poll(&p, 1, 0) == 1 && p.revents == expected);
}

static void poll_test(void)
{
	int fd = open_dev(DEV0, O_RDWR);
	readiness(fd, POLLOUT);
	for (int full = 0; full <= 1; full++) {
		if (full) {
			CHECK(write(fd, data, CAP) == CAP);
			readiness(fd, POLLIN);
		}
		pid_t pid = child();
		if (!pid) {
			struct pollfd p = { .fd = fd, .events = full ? POLLOUT : POLLIN };
			/* Hết hạn poll có thể kiểm tra lại mask dù không được đánh thức. */
			alarm(3);
			CHECK(poll(&p, 1, -1) == 1 && p.revents == p.events);
			_exit(0);
		}
		sleeping(pid);
		if (full)
			expect_bytes(fd, data, 1);
		else
			CHECK(write(fd, data, 1) == 1);
		join_child(pid);
		readiness(fd, POLLIN | POLLOUT);
		if (full)
			expect_bytes(fd, data + 1, CAP - 1);
		else
			expect_bytes(fd, data, 1);
	}
	close(fd);
	puts("PASS T09 poll masks and wakeups in both directions");
}

int main(int argc, char **argv)
{
	setbuf(stdout, NULL);
	alarm(30);
	CHECK(argc == 2);
	for (size_t i = 0; i < sizeof(data); i++)
		data[i] = (char)(i * 37);
	if (!strcmp(argv[1], "default"))
		check_default();
	else if (!strcmp(argv[1], "reader"))
		blocking_read();
	else {
		CHECK(!strcmp(argv[1], "suite"));
		fifo();
		faults();
		independence();
		nonblock();
		blocking_read();
		blocking_write();
		signals();
		poll_test();
	}
	return 0;
}
