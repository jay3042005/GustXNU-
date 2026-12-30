// The processors' speed: at most what Debian uses on this phone (its table of clocks and voltages), less when it gets hot.
// The order of the steps follows Linux: mediatek-cpufreq.c, clk-pll.c, clk-mt6768-mcu.c and, for the heat, auxadc_thermal.c.
// The includer supplies rd() and wr() with physical addresses, pmic_get(), pmic_set(), wait_us() and say().

#define TOPCKGEN         0x10000000u
#define BACKUP_GATE      (TOPCKGEN + 0x104)     // bit 4: the backup clock, 1092 MHz of MAINPLL
#define INFRACFG         0x10001000u
#define APMIXED          0x1000c000u
#define MCUCFG           0x0c530000u
#define AUXADC           0x11001000u
#define THERMAL          0x1100b000u
#define EFUSE            0x11ce0180u

#define MUX_PLL          1u
#define MUX_BACKUP       2u
#define PLL_CHANGE       (1u << 31)
#define PLL_BITS         (7u << 24 | 0x3fffffu)
#define CORE_MOST        94u                    // 1.0875 V. Voltages count from 0.5 V in steps of 6.25 mV
#define SRAM_LEAST       56u
#define SRAM_MOST        99u
#define LEVELS           3u

struct cluster {
	const char *name;
	uint32_t con1, mux;                     // clock
	uint16_t core_set, core_now, sram_now, follow, limits;  // voltage, in the MT6358
	struct { uint32_t mhz, core, pll; } level[LEVELS];        // 0 is what the bootloader left
	uint32_t at;
};

static struct cluster clusters[2] = {
	{ "A55", APMIXED + 0x21c, MCUCFG + 0xa2a0, 0x1426, 0x141e, 0x1ba2, 0x1b6c, 0x1b70, { { 0 }, { 1450, 61, 0 }, { 1800, 81, 0 } }, 0 },
	{ "A75", APMIXED + 0x20c, MCUCFG + 0xa2a4, 0x13a6, 0x139e, 0x1b60, 0x1b64, 0x1b68, { { 0 }, { 1532, 69, 0 }, { 2000, 94, 0 } }, 0 },
};

static uint32_t
pll_mhz(uint32_t con1)
{
	return (uint32_t)((uint64_t)(con1 & 0x3fffff) * 26 >> 14) >> (con1 >> 24 & 7);
}

static uint32_t
pll_bits(uint32_t mhz)
{
	uint32_t half = mhz <= 1700;

	return half << 24 | (((mhz << half) << 14) / 26 & 0x3fffff);
}

static bool
voltage_now(const struct cluster *c, uint32_t *core, uint32_t *sram)
{
	if (!pmic_get(c->core_now, core) || !pmic_get(c->sram_now, sram)) {
		return false;
	}
	*core &= 0x7f;
	*sram = *sram >> 8 & 0x7f;
	return true;
}

// What the power chip gives the memory cells for that, by itself: 0.1 V more, between 0.85 V and 1.12 V.
static uint32_t
sram_for(uint32_t core)
{
	return core + 16 < SRAM_LEAST ? SRAM_LEAST : core + 16 > SRAM_MOST ? SRAM_MOST : core + 16;
}

// In steps of at most 0.1 V, each only done when the chip says that both are there.
static bool
voltage_to(const struct cluster *c, uint32_t want)
{
	uint32_t core, sram, was;

	if (want > CORE_MOST || !voltage_now(c, &core, &sram)) {
		return false;
	}
	while (core != want) {
		uint32_t next = want > core + 16 ? core + 16 : want + 16 < core ? core - 16 : want, i = 0;

		if (!pmic_get(c->core_set, &was) || !pmic_set(c->core_set, (was & ~0x7fu) | next)) {
			return false;
		}
		do {
			wait_us(20);
			if (++i > 50 || !voltage_now(c, &core, &sram)) {
				say("speed: %s: asked for step %u, got core %u, memory %u\n", c->name, next, core, sram);
				return false;
			}
		} while (core != next || sram != sram_for(next));
	}
	return true;
}

static bool
mux_to(const struct cluster *c, uint32_t source)
{
	wr(c->mux, (rd(c->mux) & ~(3u << 9)) | source << 9);
	wait_us(5);
	return (rd(c->mux) >> 9 & 3) == source;
}

// The cores run on the backup clock while theirs changes. If that does not come right they stay there.
static bool
clock_to(const struct cluster *c, uint32_t pll)
{
	wr(BACKUP_GATE, rd(BACKUP_GATE) | 1u << 4);
	wait_us(5);
	if (!(rd(BACKUP_GATE) & 1u << 4) || !mux_to(c, MUX_BACKUP)) {
		return false;
	}
	wr(c->con1, (rd(c->con1) & ~(PLL_BITS | PLL_CHANGE)) | pll);
	wr(c->con1, rd(c->con1) | PLL_CHANGE);
	wait_us(50);
	return (rd(c->con1) & PLL_BITS) == pll && mux_to(c, MUX_PLL);
}

static bool
level_to(struct cluster *c, uint32_t to)
{
	bool up = to > c->at;
	bool good = !up || voltage_to(c, c->level[to].core);

	good = good && clock_to(c, c->level[to].pll);
	good = good && (up || voltage_to(c, c->level[to].core));
	if (good) {
		c->at = to;
	}
	return good;
}

// Nothing is changed unless everything is as the bootloader is known to leave it.
static bool
speed_start(void)
{
	for (uint32_t i = 0; i < 2; i++) {
		struct cluster *c = &clusters[i];
		uint32_t core, sram, follow, limits, con1 = rd(c->con1), mhz = pll_mhz(con1);

		if (!voltage_now(c, &core, &sram) || !pmic_get(c->follow, &follow) || !pmic_get(c->limits, &limits)) {
			say("speed: %s: the power chip does not answer\n", c->name);
			return false;
		}
		say("speed: %s as found: %u MHz (%#x), source %u, core step %u, memory step %u (%#x, %#x)\n", c->name, mhz, con1,
		    rd(c->mux) >> 9 & 3, core, sram, follow, limits);
		if (mhz < 1050 || mhz > 1200 || (rd(c->mux) >> 9 & 3) != MUX_PLL || core < 48 || core > 64 || sram != sram_for(core) ||
		    follow != 6 || limits != (SRAM_MOST << 8 | SRAM_LEAST)) {
			say("speed: %s is not as expected, left alone\n", c->name);
			return false;
		}
		c->level[0].mhz = mhz;
		c->level[0].core = core;
		c->level[0].pll = con1 & PLL_BITS;
		for (uint32_t l = 1; l < LEVELS; l++) {
			c->level[l].pll = pll_bits(c->level[l].mhz);
		}
	}
	return true;
}

static const uint16_t sensor_value[8] = { 0x090, 0x094, 0x098, 0x190, 0x194, 0x198, 0x290, 0x294 };
static const uint16_t sensor_choice[8] = { 0x048, 0x04c, 0x050, 0x148, 0x14c, 0x150, 0x248, 0x24c };

// The sensors look by themselves about every 20 ms from here on.
static void
heat_start(void)
{
	wr(INFRACFG + 0x84, 1u << 10);          // clocks: the sensors' and the converter's
	wr(INFRACFG + 0x8c, 1u << 10);
	wr(INFRACFG + 0x120, 1);                // a reset
	wait_us(20);
	wr(INFRACFG + 0x124, 1);
	wait_us(20);
	wr(APMIXED + 0x600, (rd(APMIXED + 0x600) & ~0x30000000u) | 3);
	wait_us(200);
	for (uint32_t i = 0; i < 8; i++) {
		wr(THERMAL + sensor_choice[i], i);
	}
	for (uint32_t i = 0; i < 3; i++) {
		uint32_t t = THERMAL + i * 0x100;

		wr(t + 0x004, 12);
		wr(t + 0x008, 1u << 16 | 429);
		wr(t + 0x040, 768);
		wr(t + 0x038, 0);
		wr(t + 0x044, 0xffffffff);
		wr(t + 0x014, 0);
		wr(t + 0x018, 0);
		wr(t + 0x054, 1u << 11);        // the converter's channel 11
		wr(t + 0x068, AUXADC + 0x00c);
		wr(t + 0x064, APMIXED + 0x604);
		wr(t + 0x060, 1u << 11);
		wr(t + 0x074, AUXADC + 0x008);
		wr(t + 0x078, AUXADC + 0x014 + 11 * 4);
		wr(t + 0x07c, AUXADC + 0x014 + 11 * 4);
		wr(t + 0x080, 0);
		wr(t + 0x084, 1u << 5 | 12);
		wr(t + 0x088, 0);
		wr(t + 0x08c, 2);
		wr(t + 0x000, i == 2 ? 3 : 7);
		wr(t + 0x08c, 3);
		wr(t + 0x03c, rd(t + 0x03c) & ~0x10eu);
	}
	wr(AUXADC + 0x008, 1u << 11);
}

// The hottest of the eight, in thousandths of a degree. Every one of them has to make sense.
static bool
heat_now(int32_t *hottest)
{
	uint32_t f0 = rd(EFUSE), f1 = rd(EFUSE + 4), f2 = rd(EFUSE + 8), f14 = rd(EFUSE + 56);
	bool known = f0 & 1;
	int32_t ge = known ? (int32_t)(f1 >> 22 & 0x3ff) : 512, oe = (known ? (int32_t)(f1 >> 12 & 0x3ff) : 512) - 512;
	int32_t room = known ? (int32_t)(f0 >> 1 & 0x3f) : 40, slope = known && (f1 >> 9 & 1) ? (int32_t)(f0 >> 26 & 0x3f) : 0;
	uint32_t own[8] = { f0 >> 17, f0 >> 8, f1, f2 >> 23, f2 >> 5, f14, f14 >> 9, f14 >> 18 };
	int32_t gain = 10000 + (((ge - 512) * 10000) >> 12);

	*hottest = INT32_MIN;
	slope = known && (f0 >> 7 & 1) ? 1528 - slope * 10 : 1528 + slope * 10;
	for (uint32_t i = 0; i < 8; i++) {
		int32_t raw = (int32_t)(rd(THERMAL + sensor_value[i]) & 0xfff);
		int32_t at_room = ((known ? (int32_t)(own[i] & 0x1ff) : 260) + 3350 - oe) * 10000 >> 12;
		int32_t t = ((raw - oe) * 10000 >> 12) * 10000 / gain - at_room * 10000 / gain;

		t = (room * 5 - t * 15 / 18 * 1000 / slope) * 100;
		if (raw == 0 || t < -20000 || t > 125000) {
			return false;
		}
		*hottest = t > *hottest ? t : *hottest;
	}
	return true;
}

// Twice a second. Debian starts to slow down at 60 degrees and wants to stay under 80.
static uint32_t
level_for(uint32_t at, bool known, int32_t heat)
{
	static uint32_t unknown, cool;

	unknown = known ? 0 : unknown + 1;
	cool = known && heat < 62000 ? cool + 1 : 0;
	if (unknown >= 3 || (known && heat >= 80000)) {
		return 0;
	}
	if (known && heat >= 70000) {
		return at ? at - 1 : 0;
	}
	if (cool >= 4 && at < LEVELS - 1) {
		cool = 0;
		return at + 1;
	}
	return at;
}
