#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <linux/serial.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "gps.h"

#define TRY_S 3
#define OLD_S 30
#define PORTS 16

static pthread_t s_thread;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static bool s_running;
static bool s_stop;
static gps_fix_t s_fix;
static time_t s_at;

static time_t mono(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec;
}

static bool degrees(const char *s, const char *side, double *out)
{
	char *end;
	double v = strtod(s, &end);
	if (end == s || !side[0] || !strchr("NSEW", side[0]))
		return false;
	int d = (int)(v / 100);
	*out = d + (v - d * 100) / 60;
	if (side[0] == 'S' || side[0] == 'W')
		*out = -*out;
	return *out >= -180 && *out <= 180;
}

bool gps_line(const char *line, gps_fix_t *f)
{
	char b[128], *a[16];
	unsigned sum = 0, want;
	int n = 0;
	const char *star = strchr(line, '*');
	if (line[0] != '$' || !star || star - line >= (int)sizeof(b) || sscanf(star + 1, "%2x", &want) != 1)
		return false;
	for (const char *s = line + 1; s < star; s++)
		sum ^= (unsigned char)*s;
	if (sum != want)
		return false;
	memcpy(b, line + 1, (size_t)(star - line - 1));
	b[star - line - 1] = 0;
	for (char *s = b; s && n < 16; n++) {
		a[n] = s;
		s = strchr(s, ',');
		if (s)
			*s++ = 0;
	}
	if (n < 10 || strlen(a[0]) != 5 || strcmp(a[0] + 2, "GGA"))
		return true;
	double lat, lon;
	f->have = atoi(a[6]) > 0 && degrees(a[2], a[3], &lat) && degrees(a[4], a[5], &lon);
	if (f->have) {
		f->lat = lat;
		f->lon = lon;
		f->alt = (int)strtod(a[9], NULL);
	}
	return true;
}

static void say(const char *text)
{
	pthread_mutex_lock(&s_lock);
	snprintf(s_fix.text, sizeof(s_fix.text), "%s", text);
	pthread_mutex_unlock(&s_lock);
}

static bool stopping(void)
{
	pthread_mutex_lock(&s_lock);
	bool s = s_stop;
	pthread_mutex_unlock(&s_lock);
	return s;
}

static void read_port(int fd)
{
	char line[128];
	size_t k = 0;
	time_t good = mono();
	while (!stopping() && mono() - good < TRY_S) {
		struct pollfd w = {.fd = fd, .events = POLLIN};
		char c;
		if (poll(&w, 1, 250) <= 0)
			continue;
		ssize_t r = read(fd, &c, 1);
		if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR))
			return;
		if (r < 0)
			continue;
		if (c == '$')
			k = 0;
		if (c != '\n' && c != '\r') {
			if (k + 1 < sizeof(line))
				line[k++] = c;
			continue;
		}
		line[k] = 0;
		k = 0;
		gps_fix_t f = {0};
		if (!gps_line(line, &f))
			continue;
		good = mono();
		pthread_mutex_lock(&s_lock);
		if (f.have) {
			s_fix = f;
			s_at = good;
		} else if (!s_fix.have)
			snprintf(s_fix.text, sizeof(s_fix.text), "waiting for the GPS to find itself");
		pthread_mutex_unlock(&s_lock);
	}
}

typedef struct {
	char path[64];
	char line[128];
	size_t k;
	int fd;
} port_t;

static bool is_console(const char *path)
{
	char list[200] = "", *s = list, *w;
	FILE *f = fopen("/sys/class/tty/console/active", "r");
	if (!f)
		return false;
	if (!fgets(list, sizeof(list), f))
		list[0] = 0;
	fclose(f);
	while ((w = strsep(&s, " \n")))
		if (*w && !strcmp(w, path + strlen("/dev/")))
			return true;
	return false;
}

static int list_ports(port_t *out)
{
	static const char *const names[] = {"/dev/serial0", "/dev/serial1", "/dev/ttyAMA*", "/dev/ttyS*"};
	int n = 0;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		glob_t g;
		if (glob(names[i], 0, NULL, &g) != 0)
			continue;
		for (size_t j = 0; j < g.gl_pathc && n < PORTS; j++) {
			char real[PATH_MAX];
			bool seen = !realpath(g.gl_pathv[j], real) || strlen(real) >= sizeof(out[n].path) || is_console(real);
			for (int k = 0; k < n && !seen; k++)
				seen = !strcmp(out[k].path, real);
			if (seen)
				continue;
			memset(&out[n], 0, sizeof(out[n]));
			memcpy(out[n].path, real, strlen(real) + 1);
			out[n++].fd = -1;
		}
		globfree(&g);
	}
	return n;
}

static int open_port(const char *path, speed_t speed, bool *busy)
{
	struct serial_struct ss;
	struct termios t;
	int ld = N_TTY;
	int fd = open(path, O_RDONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		*busy = *busy || errno == EBUSY;
		return -1;
	}
	bool real = ioctl(fd, TIOCGSERIAL, &ss) != 0 || ss.type != PORT_UNKNOWN;
	if (!real || (ioctl(fd, TIOCGETD, &ld) == 0 && ld != N_TTY) || tcgetattr(fd, &t) != 0) {
		close(fd);
		return -1;
	}
	cfmakeraw(&t);
	t.c_cflag |= CLOCAL | CREAD;
	cfsetspeed(&t, speed);
	tcsetattr(fd, TCSANOW, &t);
	tcflush(fd, TCIFLUSH);
	return fd;
}

static bool hears_gps(port_t *p)
{
	char buf[256];
	ssize_t n = read(p->fd, buf, sizeof(buf));
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
		close(p->fd);
		p->fd = -1;
	}
	for (ssize_t i = 0; i < n; i++) {
		gps_fix_t f = {0};
		if (buf[i] == '$')
			p->k = 0;
		if (buf[i] != '\n' && buf[i] != '\r') {
			if (p->k + 1 < sizeof(p->line))
				p->line[p->k++] = buf[i];
			continue;
		}
		p->line[p->k] = 0;
		p->k = 0;
		if (gps_line(p->line, &f))
			return true;
	}
	return false;
}

static int find_gps(speed_t speed, int *opened, bool *busy)
{
	port_t ports[PORTS];
	struct pollfd w[PORTS];
	int n = list_ports(ports), left = 0, fd = -1;
	for (int i = 0; i < n; i++) {
		ports[i].fd = open_port(ports[i].path, speed, busy);
		left += ports[i].fd >= 0;
	}
	*opened = left;
	time_t from = mono();
	while (left && fd < 0 && !stopping() && mono() - from < TRY_S) {
		for (int i = 0; i < n; i++)
			w[i] = (struct pollfd){.fd = ports[i].fd, .events = POLLIN};
		if (poll(w, (nfds_t)n, 250) <= 0)
			continue;
		for (int i = 0; i < n && fd < 0; i++) {
			if (!w[i].revents)
				continue;
			if (hears_gps(&ports[i]))
				fd = ports[i].fd;
			left -= ports[i].fd < 0;
		}
	}
	for (int i = 0; i < n; i++)
		if (ports[i].fd >= 0 && ports[i].fd != fd)
			close(ports[i].fd);
	return fd;
}

static void *run(void *arg)
{
	static const speed_t speeds[] = {B9600, B115200, B38400};
	unsigned at = 0;
	(void)arg;
	while (!stopping()) {
		int opened = 0;
		bool busy = false;
		int fd = find_gps(speeds[at % 3], &opened, &busy);
		if (fd >= 0) {
			read_port(fd);
			close(fd);
			continue;
		}
		at++;
		if (busy)
			say("no GPS found, a port is in use by another program");
		else if (!opened)
			say("no serial port for a GPS");
		else if (at % 3 == 0)
			say("no GPS found, still looking");
		for (int k = 0; !opened && k < 20 && !stopping(); k++)
			usleep(250000);
	}
	return NULL;
}

void gps_start(void)
{
	if (s_running)
		return;
	memset(&s_fix, 0, sizeof(s_fix));
	snprintf(s_fix.text, sizeof(s_fix.text), "looking for the GPS");
	s_stop = false;
	s_running = pthread_create(&s_thread, NULL, run, NULL) == 0;
}

void gps_get(gps_fix_t *out)
{
	pthread_mutex_lock(&s_lock);
	if (s_fix.have && mono() - s_at > OLD_S) {
		s_fix.have = false;
		snprintf(s_fix.text, sizeof(s_fix.text), "the GPS lost its fix");
	}
	*out = s_fix;
	pthread_mutex_unlock(&s_lock);
}

void gps_stop(void)
{
	if (!s_running)
		return;
	pthread_mutex_lock(&s_lock);
	s_stop = true;
	pthread_mutex_unlock(&s_lock);
	pthread_join(s_thread, NULL);
	s_running = false;
}
