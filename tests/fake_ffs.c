/*
 * uMTP Responder tests
 *
 * Library preloaded (LD_PRELOAD) in umtprd to run it without any USB hardware :
 *
 * - The end points files located in the UMTP_TEST_DIR folder are replaced by a connection to the
 *   unix sockets created there by mtp_host.py. These sockets keep the limits of the packets,
 *   like the end points of FunctionFS.
 *
 * - The message queue is renamed (UMTP_TEST_QUEUE), to not disturb an umtprd already
 *   running on this machine.
 */

#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

// open64 can be an alias of open in the system headers.
#undef open
#undef open64

static volatile int ep0_fd = -1;

static int is_end_point(const char * path)
{
	const char * dir = getenv("UMTP_TEST_DIR");

	return dir && path && !strncmp(path, dir, strlen(dir)) && !strncmp(path + strlen(dir), "/ep", 3);
}

static int open_end_point(const char * path)
{
	struct sockaddr_un addr;
	int fd;

	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if( strlen(path) >= sizeof(addr.sun_path) )
	{
		errno = ENAMETOOLONG;
		return -1;
	}
	strcpy(addr.sun_path, path);

	fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if( fd < 0 )
		return -1;

	if( connect(fd, (struct sockaddr *)&addr, sizeof(addr)) )
	{
		close(fd);
		return -1;
	}

	if( !strcmp(path + strlen(path) - 4, "/ep0") )
		ep0_fd = fd;

	return fd;
}

#define OPEN_WRAPPER(name)                                                    \
int name(const char * path, int flags, ...)                                   \
{                                                                             \
	static int (*real_open)(const char *, int, ...);                          \
	va_list args;                                                             \
	int mode;                                                                 \
                                                                              \
	if( is_end_point(path) )                                                  \
		return open_end_point(path);                                          \
                                                                              \
	if( !real_open )                                                          \
		real_open = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, #name); \
                                                                              \
	va_start(args, flags);                                                    \
	mode = (flags & (O_CREAT | __O_TMPFILE)) ? va_arg(args, int) : 0;         \
	va_end(args);                                                             \
                                                                              \
	return real_open(path, flags, mode);                                      \
}

OPEN_WRAPPER(open)
OPEN_WRAPPER(open64)

ssize_t read(int fd, void * buffer, size_t size)
{
	static ssize_t (*real_read)(int, void *, size_t);

	// Acknowledge of a control request : a socket would wait for the next packet.
	if( !size && fd == ep0_fd )
		return 0;

	if( !real_read )
		real_read = (ssize_t (*)(int, void *, size_t))dlsym(RTLD_NEXT, "read");

	return real_read(fd, buffer, size);
}

mqd_t mq_open(const char * name, int flags, ...)
{
	static mqd_t (*real_mq_open)(const char *, int, ...);
	const char * test_name = getenv("UMTP_TEST_QUEUE");
	struct mq_attr * attr = NULL;
	mode_t mode = 0;
	va_list args;

	if( !real_mq_open )
		real_mq_open = (mqd_t (*)(const char *, int, ...))dlsym(RTLD_NEXT, "mq_open");

	if( flags & O_CREAT )
	{
		va_start(args, flags);
		mode = va_arg(args, mode_t);
		attr = va_arg(args, struct mq_attr *);
		va_end(args);
	}

	return real_mq_open(test_name ? test_name : name, flags, mode, attr);
}
