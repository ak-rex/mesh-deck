#include <stdint.h>

#define REG(a) (*(volatile uint32_t *)(a))

#define UART_FIFO REG(0x60000000)
#define UART_INT_ENA REG(0x6000000c)
#define UART_INT_CLR REG(0x60000010)
#define UART_STATUS REG(0x6000001c)
#define UART_WAITING (UART_STATUS & 0x3ff)
#define UART_SENDING (UART_STATUS >> 16 & 0x3ff)
#define UART_ROOM 100

#define USB_FIFO REG(0x60038000)
#define USB_STATE REG(0x60038004)
#define USB_INT_ENA REG(0x60038010)
#define USB_INT_CLR REG(0x60038014)
#define USB_SEND 1
#define USB_ROOM 2
#define USB_WAITING 4
#define USB_PACKET 64

#define ROM_LINK REG(0x3fcef14c)
#define LINK_USB 4

#define BANK(p, low, high) REG((p) < 32 ? (low) : (high))
#define GPIO_SET(p) BANK(p, 0x60004008, 0x60004014)
#define GPIO_CLEAR(p) BANK(p, 0x6000400c, 0x60004018)
#define GPIO_ENABLE(p) BANK(p, 0x60004024, 0x60004030)
#define GPIO_DISABLE(p) BANK(p, 0x60004028, 0x60004034)
#define GPIO_IN(p) BANK(p, 0x6000403c, 0x60004040)
#define GPIO_OUT_SEL(p) REG(0x60004554 + 4 * (p))
#define IO_MUX(p) REG(0x60009004 + 4 * (p))
#define BIT(p) (1u << ((p) & 31))
#define PLAIN_GPIO 256
#define MUX_GPIO (1 << 12)
#define MUX_READ (1 << 9)
#define PULL_DOWN (1 << 7)
#define PULL_UP (1 << 8)

#define RTC_PINS 22
#define RTC_MUX(p) REG(0x60008484 + 4 * (p))
#define RTC_MUX_ON (1 << 19)
#define RTC_CLOCK REG(0x60008904)
#define RTC_CLOCK_ON (1u << 31)
#define RTC_HOLD REG(0x600080d8)
#define PAD_HOLD REG(0x600080dc)
#define FORCE_LOADER REG(0x6000812c)

#define WDT_CONFIG0 REG(0x60008098)
#define WDT_CONFIG1 REG(0x6000809c)
#define WDT_FEED REG(0x600080ac)
#define WDT_LOCK REG(0x600080b0)
#define WDT_KEY 0x50d83aa1
#define WDT_TICKS 700000
#define WDT_ON (1u << 31 | 5 << 28 | 1 << 8 | 2)
#define SWD_CONFIG REG(0x600080b4)
#define SWD_LOCK REG(0x600080b8)
#define SWD_KEY 0x8f1d312a
#define SWD_FEEDS_ITSELF (1u << 31)

#define PSRAM_LOW REG(0x60007054)
#define PSRAM_HIGH REG(0x60007058)

#define SCK s_pin[0]
#define MISO s_pin[1]
#define MOSI s_pin[2]
#define CS s_pin[3]
#define RST s_pin[4]
#define BUSY s_pin[5]
#define IRQ s_pin[6]
#define RADIO_PINS 7
#define HOLDS 4
#define SWAPS 2
#define PINS (RADIO_PINS + HOLDS + SWAPS)
#define DRIVEN 0x40
#define HIGH 0x80
#define USED (DRIVEN | HIGH)
#define PIN(v) ((v) & 0x3f)

#define VERSION 2
#define MAX 264
#define NAME 16

#define delay_us ((void (*)(uint32_t))0x40000600)

static uint8_t s_buf[MAX];
static uint8_t s_pin[PINS];
static uint32_t s_wired;
static uint32_t s_usb;
static uint32_t s_packet;

static void feed(void)
{
	WDT_LOCK = WDT_KEY;
	WDT_FEED = 1u << 31;
	WDT_LOCK = 0;
}

static int waiting(void)
{
	return s_usb ? (USB_STATE & USB_WAITING) != 0 : UART_WAITING != 0;
}

static int take(uint32_t us)
{
	for (uint32_t t = 0; !waiting(); t++) {
		if (us && t >= us)
			return -1;
		delay_us(1);
	}
	return (int)((s_usb ? USB_FIFO : UART_FIFO) & 0xff);
}

static void send_packet(void)
{
	while (!(USB_STATE & USB_ROOM))
		;
	USB_STATE = USB_SEND;
	s_packet = 0;
}

static void put(uint8_t c)
{
	if (s_usb) {
		while (!(USB_STATE & USB_ROOM))
			;
		USB_FIFO = c;
		if (++s_packet == USB_PACKET)
			send_packet();
	} else {
		while (UART_SENDING >= UART_ROOM)
			;
		UART_FIFO = c;
	}
}

static void answer(uint8_t op, uint32_t n)
{
	uint8_t sum = 0x5a ^ op ^ (uint8_t)(n >> 8) ^ (uint8_t)n;
	put(0x5a);
	put(op);
	put((uint8_t)(n >> 8));
	put((uint8_t)n);
	for (uint32_t i = 0; i < n; i++) {
		put(s_buf[i]);
		sum ^= s_buf[i];
	}
	put(sum);
	if (s_usb)
		send_packet();
}

static void answer_one(uint8_t op, uint8_t v)
{
	s_buf[0] = v;
	answer(op, 1);
}

static void level(uint32_t p, uint32_t high)
{
	if (high)
		GPIO_SET(p) = BIT(p);
	else
		GPIO_CLEAR(p) = BIT(p);
}

static uint32_t is_high(uint32_t p)
{
	return GPIO_IN(p) >> (p & 31) & 1;
}

static void digital(uint32_t p)
{
	if (p < RTC_PINS)
		RTC_MUX(p) &= ~RTC_MUX_ON;
}

static void output(uint32_t p, uint32_t high)
{
	level(p, high);
	digital(p);
	GPIO_OUT_SEL(p) = PLAIN_GPIO;
	IO_MUX(p) = MUX_GPIO;
	GPIO_ENABLE(p) = BIT(p);
}

static void input(uint32_t p, uint32_t pull)
{
	digital(p);
	GPIO_DISABLE(p) = BIT(p);
	IO_MUX(p) = MUX_GPIO | MUX_READ | pull;
}

static void antenna(uint32_t sending)
{
	for (uint32_t i = RADIO_PINS + HOLDS; i < PINS; i++)
		if (s_pin[i] & USED)
			level(PIN(s_pin[i]), (s_pin[i] & HIGH ? 1 : 0) == sending);
}

static int not_busy(void)
{
	for (int i = 0; i < 20000; i++) {
		if (!is_high(BUSY))
			return 1;
		delay_us(10);
	}
	return 0;
}

static void spi(uint32_t n)
{
	volatile uint32_t *up = &GPIO_SET(SCK), *down = &GPIO_CLEAR(SCK);
	volatile uint32_t *one = &GPIO_SET(MOSI), *zero = &GPIO_CLEAR(MOSI), *from = &GPIO_IN(MISO);
	uint32_t clock = BIT(SCK), data = BIT(MOSI), shift = MISO & 31;
	level(CS, 0);
	delay_us(1);
	for (uint32_t i = 0; i < n; i++) {
		uint32_t out = s_buf[i], in = 0;
		for (int b = 0; b < 8; b++) {
			if (out & 0x80)
				*one = data;
			else
				*zero = data;
			out <<= 1;
			*up = clock;
			in = in << 1 | (*from >> shift & 1);
			*down = clock;
		}
		s_buf[i] = (uint8_t)in;
	}
	delay_us(1);
	level(CS, 1);
	delay_us(2);
}

static void unwire(void)
{
	for (uint32_t i = 0; s_wired && i < PINS; i++)
		if (i < RADIO_PINS || s_pin[i] & USED)
			input(PIN(s_pin[i]), 0);
	s_wired = 0;
}

static void wire(void)
{
	uint32_t held = 0;
	unwire();
	for (uint32_t i = 0; i < PINS; i++)
		s_pin[i] = s_buf[i];
	s_wired = 1;
	for (uint32_t i = RADIO_PINS; i < PINS; i++) {
		if (!(s_pin[i] & USED))
			continue;
		if (s_pin[i] & DRIVEN)
			output(PIN(s_pin[i]), i < RADIO_PINS + HOLDS ? s_pin[i] & HIGH : !(s_pin[i] & HIGH));
		else
			input(PIN(s_pin[i]), PULL_UP);
		held = 1;
	}
	output(CS, 1);
	output(RST, 1);
	output(SCK, 0);
	output(MOSI, 0);
	input(MISO, PULL_DOWN);
	input(BUSY, PULL_DOWN);
	input(IRQ, PULL_DOWN);
	if (held)
		delay_us(10000);
}

static uint8_t restarted(void)
{
	uint32_t seen, t;
	level(RST, 0);
	delay_us(1000);
	seen = is_high(BUSY);
	level(RST, 1);
	for (t = 0; t < 300 && !seen; t++) {
		delay_us(10);
		seen = is_high(BUSY);
	}
	if (!seen)
		return 1;
	for (t = 0; t < 3000; t++) {
		if (!is_high(BUSY))
			return 0;
		delay_us(10);
	}
	return 2;
}

static void look_for_radio(void)
{
	uint8_t why;
	wire();
	why = restarted();
	for (uint32_t i = 0; i < 4 + NAME; i++)
		s_buf[i] = 0;
	if (!why) {
		s_buf[0] = 0x1d;
		s_buf[1] = 0x03;
		s_buf[2] = 0x20;
		spi(4 + NAME);
	}
	s_buf[3] = why;
	for (uint32_t i = 0; i < 1 + NAME; i++)
		s_buf[i] = s_buf[3 + i];
	answer('P', 1 + NAME);
}

static uint8_t pulled_up(uint32_t p)
{
	input(p, PULL_DOWN);
	delay_us(200);
	input(p, 0);
	delay_us(1000);
	return (uint8_t)is_high(p);
}

static void setup(void)
{
	s_usb = ROM_LINK == LINK_USB;
	s_packet = 0;
	s_wired = 0;
	UART_INT_ENA = 0;
	UART_INT_CLR = 0xffffffff;
	USB_INT_ENA = 0;
	USB_INT_CLR = 0xffffffff;
	while (waiting())
		take(1);
	RTC_CLOCK |= RTC_CLOCK_ON;
	RTC_HOLD = 0;
	PAD_HOLD = 0;
	FORCE_LOADER = 0;
	SWD_LOCK = SWD_KEY;
	SWD_CONFIG |= SWD_FEEDS_ITSELF;
	SWD_LOCK = 0;
	WDT_LOCK = WDT_KEY;
	WDT_CONFIG0 = 0;
	WDT_CONFIG1 = WDT_TICKS;
	WDT_FEED = 1u << 31;
	WDT_CONFIG0 = WDT_ON;
	WDT_LOCK = 0;
}

static int request(uint32_t *n)
{
	uint8_t sum = 0xa5;
	int op, hi, lo, c;
	while (take(0) != 0xa5)
		;
	if ((op = take(20000)) < 0 || (hi = take(20000)) < 0 || (lo = take(20000)) < 0)
		return -1;
	*n = (uint32_t)(hi << 8 | lo);
	if (*n > MAX)
		return -1;
	sum ^= (uint8_t)op ^ (uint8_t)hi ^ (uint8_t)lo;
	for (uint32_t i = 0; i < *n; i++) {
		if ((c = take(20000)) < 0)
			return -1;
		s_buf[i] = (uint8_t)c;
		sum ^= (uint8_t)c;
	}
	return take(20000) == sum ? op : -1;
}

void bridge(void)
{
	setup();
	while (1) {
		uint32_t n = 0;
		int op = request(&n);
		if (op < 0) {
			answer_one('E', 1);
			continue;
		}
		feed();
		if (op == 'H') {
			s_buf[0] = VERSION;
			s_buf[1] = (uint8_t)((PSRAM_LOW >> 3 & 3) | (PSRAM_HIGH >> 19 & 1) << 2);
			answer('H', 2);
		} else if (op == 'P' && n == PINS) {
			look_for_radio();
		} else if (op == 'G' && n == 1) {
			answer_one('G', pulled_up(s_buf[0]));
		} else if (!s_wired) {
			answer_one('E', 4);
		} else if (op == 'X') {
			if (!not_busy()) {
				answer_one('E', 2);
				continue;
			}
			spi(n);
			answer('X', n);
		} else if (op == 'R' && n == 1) {
			level(RST, s_buf[0]);
			answer_one('R', s_buf[0]);
		} else if (op == 'A' && n == 1) {
			antenna(s_buf[0]);
			answer_one('A', s_buf[0]);
		} else if (op == 'W' && n == 2) {
			uint32_t ms = (uint32_t)s_buf[0] << 8 | s_buf[1];
			for (uint32_t t = 0; t < ms * 20 && !is_high(IRQ) && !waiting(); t++)
				delay_us(50);
			answer_one('W', (uint8_t)is_high(IRQ));
		} else {
			answer_one('E', 3);
		}
	}
}
