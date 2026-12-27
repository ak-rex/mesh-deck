#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include "boards.h"
#include "usb.h"

#define BY_ID "/dev/serial/by-id"

static int kind_of(const char *name)
{
	if (strstr(name, "Espressif_USB_JTAG_serial_debug_unit"))
		return USB_BUILT_IN;
	return strstr(name, "Silicon_Labs_CP210") || strstr(name, "1a86_USB_Single_Serial") ? USB_CHIP : USB_ANY;
}

bool usb_find(int index, char *path, size_t n, int *kind)
{
	DIR *d = opendir(BY_ID);
	struct dirent *e;
	bool found = false;
	if (!d)
		return false;
	while (!found && (e = readdir(d))) {
		int k = kind_of(e->d_name);
		if (k != USB_ANY && index-- == 0) {
			snprintf(path, n, BY_ID "/%s", e->d_name);
			*kind = k;
			found = true;
		}
	}
	closedir(d);
	return found;
}

int usb_open(const char *path, char *err, size_t err_n)
{
	struct termios t;
	int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		if (errno == EACCES)
			snprintf(err, err_n, "not allowed to open the USB board, your user needs the dialout group");
		else if (errno == EBUSY)
			snprintf(err, err_n, "another program is using the USB board");
		else
			snprintf(err, err_n, "can't open %.90s: %s", path, strerror(errno));
		return -1;
	}
	if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
		snprintf(err, err_n, "another program is using the USB board");
		close(fd);
		return -1;
	}
	if (tcgetattr(fd, &t) < 0) {
		snprintf(err, err_n, "%.100s isn't a serial port", path);
		close(fd);
		return -1;
	}
	cfmakeraw(&t);
	t.c_cflag |= CLOCAL | CREAD;
	t.c_cflag &= ~(tcflag_t)(HUPCL | CRTSCTS);
	t.c_cc[VMIN] = 0;
	t.c_cc[VTIME] = 0;
	cfsetspeed(&t, B115200);
	if (tcsetattr(fd, TCSANOW, &t) < 0) {
		snprintf(err, err_n, "can't set up %.100s", path);
		close(fd);
		return -1;
	}
	ioctl(fd, TIOCEXCL);
	return fd;
}

bool usb_put(int fd, const uint8_t *p, size_t n)
{
	while (n) {
		struct pollfd w = {.fd = fd, .events = POLLOUT};
		ssize_t k = write(fd, p, n);
		if (k > 0) {
			p += k;
			n -= (size_t)k;
		} else if (k < 0 && errno == EINTR) {
			continue;
		} else if ((k < 0 && errno != EAGAIN) || poll(&w, 1, 1000) <= 0) {
			return false;
		}
	}
	return true;
}
