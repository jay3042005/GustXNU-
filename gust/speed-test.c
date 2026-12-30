// speed-set.h against a phone that dies the way a real one would: a clock too fast for its voltage, a clock changed while in use,
// memory cells too far from the core's voltage.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t rd(uint32_t address);
static void wr(uint32_t address, uint32_t value);
static bool pmic_get(uint32_t reg, uint32_t *value);
static bool pmic_set(uint32_t reg, uint32_t value);
static void wait_us(uint32_t us) { (void)us; }
static bool quiet;
#define say(...) do { if (!quiet) printf(__VA_ARGS__); } while (0)
#include "speed-set.h"

static uint32_t con1[2], mux[2], core[2], sram[2], gate, sensor[8], clock_writes, highest_core[2], highest_sram;
static uint32_t follow = 6;
static bool pmic_dead, pll_dead, sram_dead;
// Debian's tables: MHz and the voltage step it needs.
static const struct { uint32_t mhz, step; } need[2][16] = {
	{ {999,39},{1050,42},{1100,44},{1175,48},{1275,53},{1325,55},{1375,57},{1450,61},{1500,63},{1625,69},{1800,81} },
	{ {998,40},{1087,43},{1176,48},{1295,55},{1354,59},{1443,64},{1532,69},{1621,75},{1710,80},{1800,85},{1850,88},{1900,90},{1950,92},{2000,94} },
};

static void alive(void)
{
	for (int i = 0; i < 2; i++) {
		uint32_t source = mux[i] >> 9 & 3, mhz = source == 1 ? pll_mhz(con1[i]) : 1092, k = 0;
		assert(source == 1 || (source == 2 && (gate & 1u << 4)));
		while (need[i][k].mhz && need[i][k].mhz + 1 < mhz) k++;
		assert(need[i][k].mhz && core[i] >= need[i][k].step);
		if (core[i] > highest_core[i]) highest_core[i] = core[i];
		if (sram[i] > highest_sram) highest_sram = sram[i];
	}
}

static uint32_t rd(uint32_t a)
{
	for (int i = 0; i < 8; i++) if (a == THERMAL + sensor_value[i]) return sensor[i];
	for (int i = 0; i < 2; i++) {
		if (a == clusters[i].con1) return con1[i];
		if (a == clusters[i].mux) return mux[i];
	}
	if (a == BACKUP_GATE) return gate;
	return 0;               // no calibration: the default one
}

static void wr(uint32_t a, uint32_t v)
{
	for (int i = 0; i < 2; i++) {
		if (a == clusters[i].con1) {
			assert((mux[i] >> 9 & 3) == 2);         // not while the cores run on it
			clock_writes++;
			if (!pll_dead) con1[i] = v;
		}
		if (a == clusters[i].mux) { assert((v & ~0x600u) == 0x5000); mux[i] = v; }
	}
	if (a == BACKUP_GATE) { assert((v & ~16u) == 0x3); gate = v; }
	alive();
}

static bool pmic_get(uint32_t reg, uint32_t *v)
{
	for (int i = 0; i < 2; i++) {
		if (reg == clusters[i].core_set) *v = 0x80 | core[i];
		else if (reg == clusters[i].core_now) *v = 0x1200 | core[i];
		else if (reg == clusters[i].follow) *v = follow;
		else if (reg == clusters[i].limits) *v = 0x6338;
		else if (reg == clusters[i].sram_now) *v = sram[i] << 8 | 0x24;
		else continue;
		return !pmic_dead;
	}
	assert(!"another register");
}

static bool pmic_set(uint32_t reg, uint32_t v)
{
	for (int i = 0; i < 2; i++) {
		if (reg == clusters[i].core_set) { assert((v & ~0x7fu) == 0x80); core[i] = v & 0x7f; if (!sram_dead) sram[i] = core[i] < 40 ? 56 : core[i] > 83 ? 99 : core[i] + 16; }
		else continue;
		alive();
		return !pmic_dead;
	}
	assert(!"another register");
}

static void fresh(void)
{
	gate = 3;
	for (int i = 0; i < 2; i++) {
		con1[i] = 0x80000000 | pll_bits(i ? 1087 : 1175);         // as on the phone
		mux[i] = 0x5000 | 1 << 9;
		core[i] = 48;
		sram[i] = 64;
		clusters[i].at = 0;
	}
}

static void heat(int raw) { for (int i = 0; i < 8; i++) sensor[i] = (uint32_t)raw; }

int main(void)
{
	int32_t t;

	fresh();
	heat_start();
	{
		fresh();
		assert(speed_start());
		for (int i = 0; i < 2; i++) {
			struct cluster *c = &clusters[i];
			for (uint32_t from = 0; from < LEVELS; from++) for (uint32_t to = 0; to < LEVELS; to++) {
				assert(level_to(c, from) && level_to(c, to));
				assert(core[i] == c->level[to].core);
				uint32_t mhz = pll_mhz(con1[i]);
				assert(mhz <= c->level[to].mhz && mhz + 2 >= c->level[to].mhz && (mux[i] >> 9 & 3) == 1);
			}
		}
		quiet = true;
	}
	assert(highest_core[0] == 81 && highest_core[1] == 94 && highest_sram == 99);

	// A clock that does not take its value: the cores stay on the backup clock, and the way back works.
	fresh(); assert(speed_start());
	pll_dead = true;
	assert(!level_to(&clusters[1], 2) && (mux[1] >> 9 & 3) == 2);
	pll_dead = false;
	clusters[1].at = LEVELS;
	assert(level_to(&clusters[1], 0) && core[1] == 48 && pll_mhz(con1[1]) == 1086);
	pmic_dead = true; assert(!speed_start()); pmic_dead = false;
	fresh(); follow = 7; assert(!speed_start()); follow = 6;

	// The memory's voltage does not follow: the clock is not touched.
	fresh(); assert(speed_start());
	uint32_t writes = clock_writes;
	sram_dead = true;
	assert(!level_to(&clusters[1], 2) && clock_writes == writes);
	sram_dead = false;

	// Not as the bootloader leaves it: hands off.
	uint32_t before = clock_writes;
	fresh(); con1[0] = pll_bits(1500); core[0] = 63; sram[0] = 79; assert(!speed_start());
	fresh(); mux[1] = 0x5000 | 2 << 9; assert(!speed_start());
	assert(clock_writes == before);

	// Heat: warmer is a lower number; 0 is no reading.
	heat(3500); assert(heat_now(&t)); int32_t warm = t;
	sensor[5] = 3400; assert(heat_now(&t) && t > warm);
	sensor[2] = 0; assert(!heat_now(&t));
	assert(level_for(0, true, 50000) == 0 && level_for(0, true, 50000) == 0 && level_for(0, true, 50000) == 0);
	assert(level_for(0, true, 50000) == 1);                         // two seconds cool: up
	assert(level_for(2, true, 65000) == 2 && level_for(2, true, 70000) == 1 && level_for(1, true, 71000) == 0);
	assert(level_for(2, true, 80000) == 0);
	assert(level_for(2, false, 0) == 2 && level_for(2, false, 0) == 2 && level_for(2, false, 0) == 0);
	printf("speed: never too fast for the voltage, at most %u and %u, memory %u\n", highest_core[0], highest_core[1], highest_sram);
	return 0;
}
