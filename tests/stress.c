// SPDX-License-Identifier: GPL-2.0
#include "check.h"
#include <pthread.h>
#include <stdint.h>
#include <signal.h>
#include <time.h>

#define THREADS 4
#define SECONDS 60

struct frame {
	uint64_t writer;
	uint64_t seq;
	unsigned char payload[48];
};
_Static_assert(sizeof(struct frame) == 64, "one atomic write");

struct worker {
	int fd;
	unsigned int id;
	uint64_t total;
};

struct ledger {
	unsigned char *bits;
	size_t bytes;
	uint64_t count;
	uint64_t max_seq;
};

static struct ledger seen[THREADS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_barrier_t start;
static double begin;	/* Luồng chính đặt mốc trước khi mở barrier. */

static double now(void)
{
	struct timespec t;
	CHECK(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static struct frame make_frame(uint64_t id, uint64_t seq)
{
	struct frame f = { .writer = id, .seq = seq };
	for (size_t i = 0; i < sizeof(f.payload); i++)
		f.payload[i] = (seq >> (8 * (i % 8))) ^ (id * 61 + i * 17);
	return f;
}

static void *writer(void *arg)
{
	struct worker *w = arg;
	pthread_barrier_wait(&start);
	double end = now() + SECONDS;
	do {
		struct frame f = make_frame(w->id, w->total);
		CHECK(write(w->fd, &f, sizeof(f)) == sizeof(f));
		w->total++;
	} while (now() < end);
	return NULL;
}

/* Các luồng đọc có thể xử lý lệch thứ tự; dùng một bit cho mỗi (writer, seq). */
static void record(const struct frame *f)
{
	CHECK(f->writer < THREADS && f->seq < (1ULL << 32));
	struct frame expected = make_frame(f->writer, f->seq);
	CHECK(!memcmp(f, &expected, sizeof(expected)));

	struct ledger *s = &seen[f->writer];
	size_t byte = f->seq / 8;
	unsigned char mask = 1u << (f->seq % 8);

	pthread_mutex_lock(&lock);
	if (byte >= s->bytes) {
		size_t size = s->bytes ? s->bytes : 1024;
		while (byte >= size)
			size *= 2;
		s->bits = realloc(s->bits, size);
		CHECK(s->bits);
		memset(s->bits + s->bytes, 0, size - s->bytes);
		s->bytes = size;
	}
	CHECK(!(s->bits[byte] & mask));
	s->bits[byte] |= mask;
	s->count++;
	if (f->seq > s->max_seq)
		s->max_seq = f->seq;
	pthread_mutex_unlock(&lock);
}

static void *reader(void *arg)
{
	struct worker *r = arg;
	pthread_barrier_wait(&start);
	for (;;) {
		struct frame f;
		ssize_t n = read(r->fd, &f, sizeof(f));
		if (!n) {
			/* Một reader thoát sớm có thể bị che bởi ba reader còn lại. */
			CHECK(now() - begin >= SECONDS);
			return NULL;
		}
		CHECK(n == sizeof(f));
		record(&f);
		r->total++;
	}
}

int main(void)
{
	struct worker w[THREADS] = {0}, r[THREADS] = {0};
	pthread_t wt[THREADS], rt[THREADS];
	uint64_t sent = 0, received = 0;

	setbuf(stdout, NULL);
	alarm(SECONDS + 30);
	puts("RUN  T11 4 writers + 4 readers, 64-byte frames, 60s");
	CHECK(!pthread_barrier_init(&start, NULL, 2 * THREADS + 1));
	for (int i = 0; i < THREADS; i++) {
		w[i].id = i;
		w[i].fd = open_dev(DEV0, O_WRONLY);
		r[i].fd = open_dev(DEV0, O_RDONLY);
		CHECK(!pthread_create(&wt[i], NULL, writer, &w[i]));
		CHECK(!pthread_create(&rt[i], NULL, reader, &r[i]));
	}
	begin = now();
	pthread_barrier_wait(&start);
	for (int i = 0; i < THREADS; i++) {
		CHECK(!pthread_join(wt[i], NULL));
		CHECK(!close(w[i].fd));
	}
	for (int i = 0; i < THREADS; i++) {
		CHECK(!pthread_join(rt[i], NULL));
		CHECK(!close(r[i].fd));
	}
	double elapsed = now() - begin;
	for (int i = 0; i < THREADS; i++) {
		struct ledger *s = &seen[i];
		printf("writer[%d]=%llu verified=%llu reader[%d]=%llu\n", i,
		       (unsigned long long)w[i].total, (unsigned long long)s->count,
		       i, (unsigned long long)r[i].total);
		CHECK(w[i].total && r[i].total);
		/* Có đúng N số thứ tự khác nhau trong [0, N) thì không thiếu khung. */
		CHECK(s->count == w[i].total && s->max_seq < w[i].total);
		sent += w[i].total;
		received += r[i].total;
		free(s->bits);
	}
	CHECK(sent == received && elapsed >= SECONDS);
	printf("PASS T11 %.3fs frames=%llu bytes=%llu lost=0 dup=0 corrupt=0\n",
	       elapsed, (unsigned long long)sent, (unsigned long long)sent * 64);
	pthread_barrier_destroy(&start);
	return 0;
}
