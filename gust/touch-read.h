// The POCO C65's touch screen, Novatek NT36528: its firmware uploaded, touches read. The pins of SPI0 are moved by hand.
// The order is that of Linux's novatek-nvt-ts-spi.c as it works on this phone (../../poco-c65/kernel/patch-touch.py).
// Whoever includes this has rd(), wr(), eint_rd(), eint_wr(), sleep_ms(), say() and post().
#define PANEL_W 720
#define PANEL_H 1600
#define TOP     20      // fbfit=1: the picture is 1559 rows high, black above and below
#define ROWS    1559
#define FINGERS 10
#define PACKET  65      // ten touches of 6 bytes, 4 others, and one that makes the sum 0

enum {
	DIR0_CLR = 0x008, DIR1_SET = 0x014, DIR1_CLR = 0x018, DIR2_SET = 0x024,
	OUT1_SET = 0x114, OUT1_CLR = 0x118, OUT2_SET = 0x124, IN0 = 0x200, IN1 = 0x210,
	MODE0_CLR = 0x308, MODE4_CLR = 0x348, MODE11_CLR = 0x3b8,
	EINT_STAT = 0x000, EINT_ACK = 0x040, EINT_MASK_CLR = 0x100, EINT_SENS_CLR = 0x1c0, EINT_POL_SET = 0x340, EINT_DOMAIN = 0x400,
};
#define IRQ  (1u << 1)          // GPIO 1
#define RST  (1u << 28)         // GPIO 92. Linux never pulls it low, nor does this
#define MI   (1u << 0)          // GPIO 32 to 35
#define CS   (1u << 1)
#define MO   (1u << 2)
#define CLK  (1u << 3)

#define EVENTS 0x22d00u

static uint32_t packets, bad_packets;
static bool down[FINGERS];
static uint32_t last[FINGERS][2];

static void
pins(void)
{
	// Levels first, so that taking the pins from the SPI controller is not a signal by itself.
	wr(OUT2_SET, RST);
	wr(OUT1_SET, CS);
	wr(OUT1_CLR, CLK | MO);
	wr(DIR2_SET, RST);
	wr(DIR1_SET, CS | MO | CLK);
	wr(DIR1_CLR, MI);
	wr(DIR0_CLR, IRQ);
	wr(MODE4_CLR, 0x7777);          // GPIO 32 to 35: plain pins
	wr(MODE11_CLR, 7u << 16);       // GPIO 92
	wr(MODE0_CLR, 7u << 4);         // GPIO 1
	(void)rd(IN1);
}

static uint8_t
byte(uint8_t out)
{
	uint8_t in = 0;

	for (int bit = 7; bit >= 0; bit--) {
		wr(out >> bit & 1 ? OUT1_SET : OUT1_CLR, MO);
		(void)rd(IN1);
		in |= (uint8_t)((rd(IN1) & MI) != 0) << bit;
		wr(OUT1_SET, CLK);
		(void)rd(IN1);
		wr(OUT1_CLR, CLK);
	}
	return in;
}

static void
chip(bool selected)
{
	(void)rd(IN1);
	wr(selected ? OUT1_CLR : OUT1_SET, CS);
	(void)rd(IN1);
	(void)rd(IN1);
}

static void
page(uint32_t addr)
{
	chip(true);
	byte(0xff);
	byte((uint8_t)(addr >> 15));
	byte((uint8_t)(addr >> 7));
	chip(false);
}

static void
put(uint32_t addr, const void *data, uint32_t len)
{
	page(addr);
	chip(true);
	byte((addr & 0x7f) | 0x80);
	for (uint32_t i = 0; i < len; i++) {
		byte(((const uint8_t *)data)[i]);
	}
	chip(false);
}

static void
put1(uint32_t addr, uint8_t value)
{
	put(addr, &value, 1);
}

static void
get(uint32_t addr, uint8_t *data, uint32_t len)
{
	chip(true);
	byte(addr & 0x7f);
	byte(0);
	for (uint32_t i = 0; i < len; i++) {
		data[i] = byte(0);
	}
	chip(false);
}

static uint32_t
le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool
part(const uint8_t *fw, uint32_t size, uint32_t from, uint32_t to, uint32_t len)
{
	if (len == 0) {
		return true;
	}
	if (len >= size || from > size - len - 1) {
		return false;
	}
	len++;                          // the file says one less
	while (len > 0) {
		uint32_t n = len < 63 * 1024 ? len : 63 * 1024;

		put(to, fw + from, n);
		from += n, to += n, len -= n;
	}
	return true;
}

static bool
parts(const uint8_t *fw, uint32_t size, uint32_t at, uint32_t count)
{
	if (at > size || count > (size - at) / 16) {
		return false;
	}
	for (; count > 0; count--, at += 16) {
		if (!part(fw, size, le32(fw + at + 8), le32(fw + at), le32(fw + at + 4))) {
			return false;
		}
	}
	return true;
}

// The firmware lives in the chip's memory and is gone with every reset of the screen.
static bool
upload(const uint8_t *fw, uint32_t size)
{
	uint8_t state = 0;

	if (size < 0x30 || le32(fw) < 0x30 || le32(fw) > 0x400) {
		return false;
	}
	put1(0x3f0fe, 0x69);            // software reset: the chip waits for a firmware
	sleep_ms(20);
	if (!part(fw, size, le32(fw), le32(fw + 4), le32(fw + 8)) || !part(fw, size, le32(fw + 12), le32(fw + 16), le32(fw + 20)) ||
	    !parts(fw, size, 0x30, (le32(fw) - 0x30 + 15) / 16) ||
	    ((fw[0x28] & 0x10) != 0 && !parts(fw, size, le32(fw + 12), fw[0x28] & 15))) {
		return false;
	}
	put(0x3f128, fw + 4, 3);        // where the two main parts are, how long, and their checksums
	put(0x3f118, fw + 8, 3);
	put(0x3f100, fw + 0x18, 4);
	put(0x3f12c, fw + 16, 3);
	put(0x3f130, fw + 20, 3);
	put(0x3f104, fw + 0x1c, 4);
	put1(EVENTS | 0x60, 0);
	put1(EVENTS | 0x50, 0xae);      // the firmware checks itself too
	put1(0x3f10d, 1);               // go
	for (int i = 0; i < 20 && state != 0xa0; i++) {
		sleep_ms(10);
		page(EVENTS | 0x60);
		get(EVENTS | 0x60, &state, 1);
	}
	say("touch: firmware state %#x\n", state);
	return state == 0xa0;
}

// A packet is announced by its pin, high for 1.2 ms and about 180 times a second. poll() looks at the pin, and at the edge the
// interrupt controller may have kept, for when it comes too late. Without either, a read finds whatever is left over, shifted. No interrupt is taken: its line to the processor stays off.
static void
listen(void)
{
	eint_wr(EINT_SENS_CLR, IRQ);
	eint_wr(EINT_POL_SET, IRQ);
	eint_wr(EINT_DOMAIN, eint_rd(EINT_DOMAIN) | IRQ);
	eint_wr(EINT_ACK, IRQ);
	eint_wr(EINT_MASK_CLR, IRQ);
}

static void
tell(uint32_t type, uint32_t finger)
{
	uint32_t y = last[finger][1] < TOP ? 0 : last[finger][1] - TOP;

	post(type, finger, last[finger][0] * 65535 / (PANEL_W - 1), (y < ROWS ? y : ROWS - 1) * 65535 / (ROWS - 1));
}

static bool
poll(void)
{
	static bool was_high;
	bool high = (rd(IN0) & IRQ) != 0, edge = (eint_rd(EINT_STAT) & IRQ) != 0, rose = high && !was_high;
	uint8_t p[PACKET], sum = 0;
	bool seen[FINGERS] = { false };

	was_high = high;
	if (!edge && !rose) {
		return false;
	}
	eint_wr(EINT_ACK, IRQ);
	get(0, p, sizeof(p));
	for (int i = 0; i < PACKET; i++) {
		sum += p[i];
	}
	packets++;
	if (sum != 0) {
		bad_packets++;
		return true;
	}
	for (const uint8_t *t = p; t < p + 6 * FINGERS; t += 6) {
		uint32_t finger = (t[0] >> 3) - 1u, x = t[1] << 4 | t[3] >> 4, y = t[2] << 4 | (t[3] & 15);

		if (finger >= FINGERS || (t[0] & 7) < 1 || (t[0] & 7) > 2 || x >= PANEL_W || y >= PANEL_H) {
			continue;
		}
		seen[finger] = true;
		if (down[finger] && last[finger][0] == x && last[finger][1] == y) {
			continue;
		}
		last[finger][0] = x;
		last[finger][1] = y;
		tell(down[finger] ? REDWOOD_TOUCH_MOVE : REDWOOD_TOUCH_DOWN, finger);
		down[finger] = true;
	}
	for (uint32_t finger = 0; finger < FINGERS; finger++) {
		if (down[finger] && !seen[finger]) {
			down[finger] = false;
			tell(REDWOOD_TOUCH_UP, finger);
		}
	}
	return true;
}
