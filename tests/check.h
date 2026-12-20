#ifndef SBPIPE_CHECK_H
#define SBPIPE_CHECK_H

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DEV0 "/dev/sbpipe0"
#define DEV1 "/dev/sbpipe1"

#define CHECK(expr) do { \
	if (!(expr)) { \
		int saved_errno = errno; \
		fprintf(stderr, "FAIL %s:%d: %s (errno=%d: %s)\n", \
			__FILE__, __LINE__, #expr, saved_errno, strerror(saved_errno)); \
		_exit(1); \
	} \
} while (0)

static inline int open_dev(const char *path, int flags)
{
	int fd = open(path, flags);
	CHECK(fd >= 0);
	return fd;
}

#endif
