// touch-read.h against a chip made of code, which listens to the pins. With a firmware file as argument that one is uploaded, too.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { REDWOOD_TOUCH_DOWN = 1, REDWOOD_TOUCH_MOVE, REDWOOD_TOUCH_UP };

static uint32_t rd(uint32_t reg);
static void wr(uint32_t reg, uint32_t value);
static uint32_t eint_rd(uint32_t reg);
static void eint_wr(uint32_t reg, uint32_t value);
static void sleep_ms(unsigned ms) { (void)ms; }
static struct { uint32_t type, finger, x, y; } events[64];
static unsigned n_events;
static void post(uint32_t type, uint32_t finger, uint32_t x, uint32_t y)
{
	assert(n_events < 64);
	events[n_events].type = type, events[n_events].finger = finger, events[n_events].x = x, events[n_events++].y = y;
}
#define say(...) ((void)(verbose && printf(__VA_ARGS__)))
static bool verbose;

#include "touch-read.h"

// The chip: SPI mode 0, a page, 512 KB of memory, and packets once the firmware runs.
static uint32_t out1 = CS, out2, dir1, mode4 = 0x1111;
static uint8_t memory[1 << 19], in, answer;
static unsigned bits, bytes, command, at, resets, starts;
static uint32_t base, address, stat, listening;
static bool running, broken, high;
static uint8_t packet[PACKET];

static uint8_t next(void)
{
	if (!running) return memory[(base | command) + at++];
	if (address == (EVENTS | 0x60)) return at++ ? 0 : 0xa0;
	return at < PACKET ? packet[at++] : 0;
}

static void received(uint8_t b)
{
	if (bytes == 0) { command = b, at = 0; }
	else if (command == 0xff) { base = bytes == 1 ? (uint32_t)b << 15 : base | (uint32_t)b << 7; assert(bytes < 3); }
	else if (command & 0x80) {
		uint32_t to = (base | (command & 0x7f)) + bytes - 1;
		assert(to < sizeof(memory));
		memory[to] = b;
		if (to == 0x3f0fe && b == 0x69) running = false, resets++;
		if (to == 0x3f10d && b == 1) running = !broken, starts++;
	}
	bytes++;
	address = base | (command & 0x7f);
	answer = command < 0x80 && bytes >= 2 ? next() : 0xff;
}

static void wr(uint32_t reg, uint32_t value)
{
	uint32_t before = out1;

	switch (reg) {
	case OUT1_SET: out1 |= value; break;
	case OUT1_CLR: out1 &= ~value; break;
	case OUT2_SET: assert(value == RST); out2 |= value; return;
	case DIR2_SET: assert(value == RST && out2 & RST); return;
	case DIR1_SET: assert(value == (CS | MO | CLK) && out1 & CS && !(out1 & CLK)); dir1 |= value; return;
	case DIR1_CLR: assert(value == MI); return;
	case DIR0_CLR: assert(value == IRQ); return;
	case MODE4_CLR: assert(value == 0x7777 && dir1); mode4 = 0; return;
	case MODE11_CLR: assert(value == 7u << 16); return;
	case MODE0_CLR: assert(value == 7u << 4); return;
	default: assert(!"write to an unknown register");
	}
	assert((value & ~(CS | MO | CLK)) == 0);
	if (mode4 != 0) return;
	if ((before ^ out1) & CS) {
		assert(!(out1 & CLK) && bits == 0);     // whole bytes, and the clock low
		bytes = 0, answer = 0xff;
	}
	if (~before & out1 & CLK) {
		assert(!(out1 & CS));
		in = in << 1 | !!(out1 & MO);
	}
	if (before & ~out1 & CLK && ++bits == 8) bits = 0, received(in);
}

static uint32_t rd(uint32_t reg)
{
	if (reg == IN0) return high ? IRQ | 1 : 1;
	assert(reg == IN1);
	return answer >> (7 - bits) & 1 ? MI | 0xf0 : 0xf0;
}

static uint32_t eint_rd(uint32_t reg)
{
	assert(reg == EINT_STAT || reg == EINT_DOMAIN);
	return reg == EINT_STAT ? stat : 0x100;
}

static void eint_wr(uint32_t reg, uint32_t value)
{
	if (reg == EINT_ACK) { assert(value == IRQ); stat &= ~value; return; }
	assert(reg == EINT_DOMAIN ? value == (0x100 | IRQ) : value == IRQ);
	assert(reg == EINT_SENS_CLR || reg == EINT_POL_SET || reg == EINT_DOMAIN || reg == EINT_MASK_CLR);
	listening++;
}

struct finger { unsigned slot, type, x, y; };

static unsigned touch(const struct finger *f, unsigned n, bool right)
{
	uint8_t sum = 0;

	memset(packet, 0xff, 60);
	for (unsigned i = 0; i < n; i++) {
		uint8_t *t = packet + 6 * i;
		t[0] = f[i].slot << 3 | f[i].type, t[1] = f[i].x >> 4, t[2] = f[i].y >> 4, t[3] = f[i].x << 4 | (f[i].y & 15);
	}
	for (int i = 0; i < PACKET - 1; i++) sum += packet[i];
	packet[PACKET - 1] = -sum + !right;
	stat |= IRQ | 1u << 9;          // another pin's, which is not ours
	n_events = 0;
	// By the edge, by the pin, or by both. The pin may still be high afterwards: not another packet.
	static unsigned way;
	if (way % 3 == 1) stat = 1u << 9;
	high = way++ % 3 != 0;
	assert(poll() && !(stat & IRQ) && !poll());
	high = false;
	assert(!poll());
	return n_events;
}

static bool is(unsigned i, uint32_t type, uint32_t finger, uint32_t x, uint32_t y)
{
	return events[i].type == type && events[i].finger == finger && events[i].x == x && events[i].y == y;
}

int main(int argc, char **argv)
{
	static uint8_t fw[0x1000];
	const uint32_t head[] = { 0x60, 0x0, 99, 0x200, 0x20000, 199, 0x11223344, 0x55667788, 0, 0, 0x11, 0,
	                          0x3000, 49, 0x400, 0, 0x5000, 0, 0x500, 0, 0, 0, 0, 0 };
	const uint32_t overlay[] = { 0x7000, 29, 0x600, 0 };

	for (unsigned i = 0; i < sizeof(fw); i++) fw[i] = (uint8_t)(i * 31 + (i >> 8));
	memcpy(fw, head, sizeof(head));
	memcpy(fw + 0x200, overlay, sizeof(overlay));
	pins();
	assert(mode4 == 0);
	assert(upload(fw, sizeof(fw)) && resets == 1 && starts == 1);
	assert(!memcmp(memory, fw + 0x60, 100) && !memcmp(memory + 0x20000, fw + 0x200, 200) && !memcmp(memory + 0x3000, fw + 0x400, 50));
	assert(memory[0x5000] == 0 && !memcmp(memory + 0x7000, fw + 0x600, 30) && memory[0x701e] == 0);
	assert(!memcmp(memory + 0x3f128, "\0\0\0", 3) && memory[0x3f118] == 99 && memory[0x3f12e] == 2 && memory[0x3f130] == 199);
	assert(!memcmp(memory + 0x3f100, fw + 0x18, 8) && memory[EVENTS | 0x50] == 0xae);

	// A file that points outside of itself, one without room for its table, and a chip that does not start.
	starts = 0;
	fw[8] = 0, fw[9] = 0x20; assert(!upload(fw, sizeof(fw))); memcpy(fw, head, sizeof(head));
	fw[0x3b] = 0xff; assert(!upload(fw, sizeof(fw))); memcpy(fw, head, sizeof(head));
	assert(!upload(fw, 0x2f) && !upload(fw, 0x61) && starts == 0);
	broken = true; assert(!upload(fw, sizeof(fw))); broken = false;
	assert(upload(fw, sizeof(fw)));

	listen();
	assert(listening == 4 && !poll());
	page(EVENTS);
	assert(touch((struct finger[]){ { 1, 1, 0, 20 } }, 1, true) == 1 && is(0, REDWOOD_TOUCH_DOWN, 0, 0, 0));
	assert(touch((struct finger[]){ { 1, 2, 0, 20 } }, 1, true) == 0);
	assert(touch((struct finger[]){ { 1, 2, 719, 1578 } }, 1, true) == 1 && is(0, REDWOOD_TOUCH_MOVE, 0, 65535, 65535));
	assert(touch((struct finger[]){ { 1, 2, 5, 5 } }, 1, false) == 0 && bad_packets == 1);
	assert(touch((struct finger[]){ { 1, 2, 719, 1578 }, { 10, 1, 360, 1599 } }, 2, true) == 1 && is(0, REDWOOD_TOUCH_DOWN, 9, 360 * 65535 / 719, 65535));
	assert(touch((struct finger[]){ { 10, 2, 360, 0 } }, 1, true) == 2 && is(0, REDWOOD_TOUCH_MOVE, 9, 360 * 65535 / 719, 0) && is(1, REDWOOD_TOUCH_UP, 0, 65535, 65535));
	assert(touch((struct finger[]){ { 10, 3, 360, 0 }, { 11, 1, 5, 5 }, { 2, 1, 720, 5 } }, 3, true) == 1 && is(0, REDWOOD_TOUCH_UP, 9, 360 * 65535 / 719, 0));
	assert(touch(NULL, 0, true) == 0);
	for (int i = 0; i < FINGERS; i++) assert(!down[i]);

	if (argc > 1) {
		static uint8_t file[1 << 20];
		FILE *f = fopen(argv[1], "rb");
		assert(f);
		uint32_t size = (uint32_t)fread(file, 1, sizeof(file), f);
		assert(upload(file, size));
		assert(!memcmp(memory + le32(file + 4), file + le32(file), le32(file + 8) + 1));
	}
	printf("touch: firmware and fingers as they should be\n");
}
