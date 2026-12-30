// Runs the processors at Debian's speed and slows them down when they get hot. speed=1 in the boot arguments.

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_types.h>
#include <mach/thread_act.h>
#include <pexpert/pexpert.h>
#include <sys/redwood_input.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

static struct { uint32_t page; vm_offset_t at; } pages[8];

static vm_offset_t
mapped(uint32_t address)
{
	uint32_t page = address & ~0xfffu, i = 0;

	while (i < 7 && pages[i].page != page && pages[i].page != 0) {
		i++;
	}
	if (pages[i].page != page) {
		pages[i].at = ml_io_map(page, 0x1000);
		pages[i].page = page;
	}
	return pages[i].at + (address & 0xfff);
}

static uint32_t rd(uint32_t address) { return *(volatile uint32_t *)mapped(address); }
static void wr(uint32_t address, uint32_t value) { *(volatile uint32_t *)mapped(address) = value; __builtin_arm_dsb(0xf); }
static void wait_us(uint32_t us) { delay(us); }
#define say(...) printf(__VA_ARGS__)

#define PWRAP            0x1000d000u

static bool
wrapper(uint32_t state)
{
	for (uint32_t i = 0; i < 10000; i++) {
		if ((rd(PWRAP + 0xc24) >> 16 & 7) == state) {
			return true;
		}
		delay(1);
	}
	return false;
}

static bool
pmic_get(uint32_t reg, uint32_t *value)
{
	bool good;

	redwood_pwrap_lock();
	good = wrapper(0);
	if (good) {
		wr(PWRAP + 0xc20, reg >> 1 << 16);
		good = wrapper(6);
	}
	if (good) {
		*value = rd(PWRAP + 0xc24) & 0xffff;
		wr(PWRAP + 0xc28, 1);
	}
	redwood_pwrap_unlock();
	return good;
}

static bool
pmic_set(uint32_t reg, uint32_t value)
{
	bool good;

	redwood_pwrap_lock();
	good = wrapper(0);
	if (good) {
		wr(PWRAP + 0xc20, 1u << 31 | reg >> 1 << 16 | (value & 0xffff));
		good = wrapper(0);
	}
	redwood_pwrap_unlock();
	return good;
}

#include "speed-set.h"

static void
speed_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint32_t level = 0, changes = 0;
	int32_t heat = 0, most = INT32_MIN;
	bool good = speed_start();

	if (good) {
		heat_start();
	}
	for (uint32_t tick = 1; good; tick++) {
		bool known;
		uint32_t to;

		tsleep(&pages, PWAIT, "speed", hz / 2);
		known = heat_now(&heat);
		most = known && heat > most ? heat : most;
		to = level_for(level, known, heat);
		if (to != level) {
			for (uint32_t i = 0; i < 2 && good; i++) {
				good = level_to(&clusters[i], to);
			}
			level = to;
			if (++changes <= 12 || !good) {
				printf("speed: %s level %u at %d.%d degrees: A55 %u MHz, A75 %u MHz\n", good ? "now" : "FAILED on the way to", to,
				    heat / 1000, heat / 100 % 10, pll_mhz(rd(clusters[0].con1)), pll_mhz(rd(clusters[1].con1)));
			}
		}
		if (tick % 60 == 0) {
			printf("speed: level %u, %d degrees now (%s), %d at most, %u changes\n", level, heat / 1000, known ? "good" : "NO READING",
			    most / 1000, changes);
		}
	}
	// Something did not come right: down to the bootloader's speed, as far as that goes, and hands off.
	if (level != 0 || changes != 0) {
		for (uint32_t i = 0; i < 2; i++) {
			clusters[i].at = LEVELS;
			printf("speed: %s back to the start: %s\n", clusters[i].name, level_to(&clusters[i], 0) ? "done" : "FAILED");
		}
	}
	thread_terminate(current_thread());
}

void
redwood_speed_init(void)
{
	uint32_t on = 0;
	thread_t thread;

	if (PE_parse_boot_argn("speed", &on, sizeof(on)) && on == 1 && kernel_thread_start(speed_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
