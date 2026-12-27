#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "gps.h"

#define TRY_S 3
#define OLD_S 30

static pthread_t s_thread;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static bool s_running;
static bool s_stop;
static char s_dev[300];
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

static void *run(void *arg)
{
	static const speed_t speeds[] = {B9600, B115200, B38400};
	char msg[80];
	(void)arg;
	for (unsigned i = 0; !stopping(); i++) {
		struct termios t;
		int fd = open(s_dev, O_RDONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0 || tcgetattr(fd, &t) < 0) {
			snprintf(msg, sizeof(msg), "no GPS at %.50s", s_dev);
			say(msg);
			if (fd >= 0)
				close(fd);
			for (int k = 0; k < 20 && !stopping(); k++)
				usleep(250000);
			continue;
		}
		cfmakeraw(&t);
		t.c_cflag |= CLOCAL | CREAD;
		cfsetspeed(&t, speeds[i % 3]);
		tcsetattr(fd, TCSANOW, &t);
		tcflush(fd, TCIFLUSH);
		read_port(fd);
		close(fd);
	}
	return NULL;
}

void gps_start(const char *dev)
{
	if (s_running)
		return;
	snprintf(s_dev, sizeof(s_dev), "%s", dev);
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
