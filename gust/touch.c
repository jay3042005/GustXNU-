// The touch screen, as a source for /dev/redwood-touch. Takes the place of the Merlinx port's bsd/dev/redwood_nvt.c, which is for
// another Novatek chip and another firmware. The firmware is not in here: the device tree's /chosen "gust-touch" says where the
// loader put it. Boot-arg touchscreen=3 starts it.
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/device_tree.h>
#include <pexpert/pexpert.h>
#include <sys/redwood_input.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern vm_offset_t ml_static_ptovirt(vm_offset_t paddr);
extern void IOSleep(unsigned milliseconds);

static vm_offset_t gpio, eint;

static inline uint32_t rd(uint32_t reg) { return *(volatile uint32_t *)(gpio + reg); }
static inline void wr(uint32_t reg, uint32_t value) { *(volatile uint32_t *)(gpio + reg) = value; }
static inline uint32_t eint_rd(uint32_t reg) { return *(volatile uint32_t *)(eint + reg); }
static inline void eint_wr(uint32_t reg, uint32_t value) { *(volatile uint32_t *)(eint + reg) = value; }
#define sleep_ms IOSleep
#define say      printf
#define post     redwood_touch_post

#include "touch-read.h"

static void
touch_thread(__unused void *parameter, __unused wait_result_t result)
{
	DTEntry chosen;
	const void *value;
	unsigned int size;
	uint64_t fw[2];
	bool ready = false;

	if (SecureDTLookupEntry(NULL, "/chosen", &chosen) != kSuccess ||
	    SecureDTGetProperty(chosen, "gust-touch", &value, &size) != kSuccess || size != sizeof(fw)) {
		printf("touch: no firmware from the loader\n");
		return;
	}
	memcpy(fw, value, sizeof(fw));
	gpio = ml_io_map(0x10005000, 0x1000);
	eint = ml_io_map(0x1000b000, 0x1000);
	pins();
	for (int i = 0; i < 3 && !ready; i++) {
		ready = upload((const uint8_t *)ml_static_ptovirt((vm_offset_t)fw[0]), (uint32_t)fw[1]);
	}
	if (!ready) {
		printf("touch: given up\n");
		return;
	}
	listen();
	printf("touch: ready\n");
	for (uint32_t tick = 1;; tick++) {
		poll();
		if (tick % 30000 == 0) {
			printf("touch: %u packets, %u of them bad\n", packets, bad_packets);
		}
		IOSleep(1);
	}
}

void
redwood_nvt_init(void)
{
	uint32_t which = 0;
	thread_t thread;

	if (PE_parse_boot_argn("touchscreen", &which, sizeof(which)) && which == 3 &&
	    kernel_thread_start(touch_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
