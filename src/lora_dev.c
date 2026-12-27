#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/spi/spidev.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "lora.h"

#define SPI_HZ 2000000

static int dev_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
	lora_dev_t *d = ctx;
	struct spi_ioc_transfer t;
	memset(&t, 0, sizeof(t));
	t.tx_buf = (uintptr_t)tx;
	t.rx_buf = (uintptr_t)rx;
	t.len = (uint32_t)n;
	t.speed_hz = SPI_HZ;
	t.bits_per_word = 8;
	return ioctl(d->spi, SPI_IOC_MESSAGE(1), &t) < 0 ? -1 : 0;
}

static int dev_busy(void *ctx)
{
	lora_dev_t *d = ctx;
	struct gpio_v2_line_values v = {.mask = 2};
	if (ioctl(d->in, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) < 0)
		return -1;
	return (v.bits & 2) ? 1 : 0;
}

static void dev_reset(void *ctx, int level)
{
	lora_dev_t *d = ctx;
	struct gpio_v2_line_values v = {.mask = 1, .bits = level ? 1 : 0};
	ioctl(d->out, GPIO_V2_LINE_SET_VALUES_IOCTL, &v);
}

static int dev_wait(void *ctx, int ms)
{
	lora_dev_t *d = ctx;
	struct gpio_v2_line_values v = {.mask = 1};
	struct gpio_v2_line_event ev[16];
	struct pollfd p = {.fd = d->in, .events = POLLIN};
	if (ioctl(d->in, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) < 0)
		return -1;
	if (v.bits & 1)
		return 1;
	int r = poll(&p, 1, ms);
	if (r < 0)
		return errno == EINTR ? 0 : -1;
	if (r > 0 && read(d->in, ev, sizeof(ev)) < 0)
		return -1;
	return r;
}

static int open_chip(void)
{
	static const char *const want[] = {"pinctrl-rp1", "pinctrl-bcm2711", "pinctrl-bcm2835"};
	char path[32];
	for (size_t w = 0; w < sizeof(want) / sizeof(want[0]); w++) {
		for (int i = 0; i < 32; i++) {
			struct gpiochip_info info;
			snprintf(path, sizeof(path), "/dev/gpiochip%d", i);
			int fd = open(path, O_RDWR | O_CLOEXEC);
			if (fd < 0) {
				if (errno == EACCES)
					return -EACCES;
				continue;
			}
			memset(&info, 0, sizeof(info));
			if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 && !strcmp(info.label, want[w]))
				return fd;
			close(fd);
		}
	}
	return -ENODEV;
}

int lora_dev_open(lora_dev_t *d, const lora_pins_t *pins, lora_bus_t *bus, char *err, size_t err_n)
{
	uint8_t mode = SPI_MODE_0;
	d->spi = d->in = d->out = -1;
	d->spi = open(pins->spi, O_RDWR | O_CLOEXEC);
	if (d->spi < 0) {
		if (errno == EACCES)
			snprintf(err, err_n, "no permission for %s: add your user to the spi group", pins->spi);
		else
			snprintf(err, err_n, "no %s: SPI isn't switched on in config.txt", pins->spi);
		return -1;
	}
	if (ioctl(d->spi, SPI_IOC_WR_MODE, &mode) < 0) {
		snprintf(err, err_n, "can't set up %s: %s", pins->spi, strerror(errno));
		lora_dev_close(d);
		return -1;
	}
	int chip = open_chip();
	if (chip < 0) {
		snprintf(err, err_n, chip == -EACCES ? "no permission for the GPIO pins: add your user to the gpio group" : "no Raspberry Pi GPIO pins here");
		lora_dev_close(d);
		return -1;
	}
	struct gpio_v2_line_request in, out;
	memset(&in, 0, sizeof(in));
	in.offsets[0] = (uint32_t)pins->irq;
	in.offsets[1] = (uint32_t)pins->busy;
	in.num_lines = 2;
	in.config.flags = GPIO_V2_LINE_FLAG_INPUT;
	in.config.num_attrs = 1;
	in.config.attrs[0].mask = 1;
	in.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_FLAGS;
	in.config.attrs[0].attr.flags = GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_EDGE_RISING;
	snprintf(in.consumer, sizeof(in.consumer), "mesh-deck");
	memset(&out, 0, sizeof(out));
	out.offsets[0] = (uint32_t)pins->reset;
	out.num_lines = 1;
	out.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
	out.config.num_attrs = 1;
	out.config.attrs[0].mask = 1;
	out.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
	out.config.attrs[0].attr.values = 1;
	snprintf(out.consumer, sizeof(out.consumer), "mesh-deck");
	int e = 0;
	if (ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &in) < 0)
		e = errno;
	else
		d->in = in.fd;
	if (!e && ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &out) < 0)
		e = errno;
	else if (!e)
		d->out = out.fd;
	close(chip);
	if (e) {
		if (e == EBUSY)
			snprintf(err, err_n, "something else has the radio: is meshtasticd running?");
		else
			snprintf(err, err_n, "can't use the radio's pins: %s", strerror(e));
		lora_dev_close(d);
		return -1;
	}
	*bus = (lora_bus_t){.xfer = dev_xfer, .busy = dev_busy, .reset = dev_reset, .wait = dev_wait, .ctx = d, .tcxo = {18}};
	return 0;
}

void lora_dev_close(lora_dev_t *d)
{
	if (d->in >= 0)
		close(d->in);
	if (d->out >= 0)
		close(d->out);
	if (d->spi >= 0)
		close(d->spi);
	d->spi = d->in = d->out = -1;
}
