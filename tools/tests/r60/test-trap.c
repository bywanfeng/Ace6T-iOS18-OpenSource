// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host fixtures for the production observer. No target memory or log files.
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct test_map { uintptr_t lo, hi; bool kernel; };
typedef struct test_map *vm_map_t;
typedef struct test_task {
	vm_map_t map;
	uintptr_t mach_header_vm_address;
	unsigned int task_shared_region_slide;
} *task_t;
typedef struct { bool wide; uintptr_t pc, lr; } arm_saved_state_t;
struct backtrace_user_info { int btui_error; unsigned int btui_info; };
#define BTUINFO_INIT ((struct backtrace_user_info){ 0, 0 })
#define BTI_TRUNCATED 2u
#define MACH_VM_MAX_ADDRESS UINT64_C(0x7ffffe000000)
#define USER_PC UINT64_C(0x201234560)
#define USER_LR UINT64_C(0x201200040)
#define BASE UINT64_C(0x100004000)
#define KERNEL_PC UINT64_C(0xfffffff007000000)
#define SLIDE 0x4000u

static struct test_map map, other_map;
static struct test_task task;
static arm_saved_state_t regs;
static bool faults_off, irq, preempt_off, missing, switched;
static unsigned int disable_calls, enable_calls, walks, generic_calls, events, logged;
static uintptr_t stack[4];
static unsigned int count;
static int walk_error;
static char line[384];

static task_t current_task(void) { return &task; }
static vm_map_t current_map(void) { return switched ? &other_map : &map; }
#define find_user_regs(t) (missing ? NULL : &regs)
#define is_saved_state64(s) ((s)->wide)
#define get_saved_state_pc(s) ((s)->pc)
#define get_saved_state_lr(s) ((s)->lr)
#define vm_map_min(m) ((m)->lo)
#define vm_map_max(m) ((m)->hi)
#define vm_kernel_map_is_kernel(m) ((m)->kernel)
#define ml_get_interrupts_enabled() (irq)
#define get_preemption_level() (preempt_off)
#define vm_fault_get_disabled() (faults_off)

static void vm_fault_disable(void)
{
	assert(!faults_off && irq && !preempt_off);
	faults_off = true;
	disable_calls++;
}
static void vm_fault_enable(void)
{
	assert(faults_off);
	faults_off = false;
	enable_calls++;
}
static unsigned int backtrace_user(uintptr_t *bt, unsigned int n, const void *ctl,
    struct backtrace_user_info *info)
{
	assert(faults_off && irq && !preempt_off && !switched && !missing);
	assert(!map.kernel && regs.wide && n == 4 && count <= n && !ctl);
	walks++;
	memcpy(bt, stack, count * sizeof(*bt));
	info->btui_error = walk_error;
	info->btui_info = (count == n || walk_error) ? BTI_TRUNCATED : 0;
	return count;
}

#define printf(...) snprintf(line, sizeof(line), __VA_ARGS__)
#include "implementation.inc"
#undef printf

static void dispatch(const char *name, unsigned int pid, unsigned int sig)
{
#include "dispatch.inc"
	generic_calls++;
}

static void reset(void)
{
	map = (struct test_map){ 0x10000, UINT64_C(0x8000000000), false };
	task.map = &map;
	task.mach_header_vm_address = BASE;
	task.task_shared_region_slide = SLIDE;
	regs = (arm_saved_state_t){ true, USER_PC, USER_LR };
	faults_off = preempt_off = switched = missing = false;
	irq = true;
	count = 4;
	walk_error = 0;
	stack[0] = USER_PC;
	stack[1] = USER_LR;
	stack[2] = USER_LR - 4;
	stack[3] = USER_LR - 8;
}

struct result {
	unsigned int n, pid, slide, frames, trunc;
	unsigned long long pc, lr, base;
	unsigned long bt[4];
	int err;
};

// Drive every intervening restart too. Neither skipped samples nor unrelated
// signals can consume a slot or suppress the old service handling.
static struct result next(bool walk)
{
	unsigned int called = generic_calls;
	dispatch("SpringBoard", 10, SIGABRT);
	dispatch("backboardd", 11, SIGTRAP);
	dispatch("SpringBoardX", 12, SIGTRAP);
	assert(generic_calls == called + 3 && !line[0]);
	for (;;) {
		bool before = faults_off;
		unsigned int old = walks, calls = generic_calls;
		events++;
		dispatch("SpringBoard", 100 + events, SIGTRAP);
		assert(generic_calls == calls + 1 && before == faults_off);
		assert(disable_calls == walks && enable_calls == walks);
		if (events <= 16 || events % 4 == 0) {
			assert(walks == old + (unsigned int)walk);
			break;
		}
		assert(!line[0] && walks == old);
	}

	struct result r = { 0 };
	int length = 0;
	assert(sscanf(line, "PLR SB trap n=%u pid=%u pc=%llx lr=%llx base=%llx cacheSlide=%x "
	    "frames=%u err=%d trunc=%u bt=%lx,%lx,%lx,%lx%n",
	    &r.n, &r.pid, &r.pc, &r.lr, &r.base, &r.slide, &r.frames, &r.err, &r.trunc,
	    &r.bt[0], &r.bt[1], &r.bt[2], &r.bt[3], &length) == 13);
	assert(!strcmp(line + length, "\n"));
	line[0] = 0;
	assert(r.n == events && r.pid == 100 + events && r.frames <= 4 && r.trunc <= 1);
	assert(r.pc < MACH_VM_MAX_ADDRESS && r.lr < MACH_VM_MAX_ADDRESS && r.base < MACH_VM_MAX_ADDRESS);
	for (unsigned int i = 0; i < 4; i++) {
		assert(r.bt[i] < MACH_VM_MAX_ADDRESS);
		if (i >= r.frames) assert(r.bt[i] == 0);
	}
	logged++;
	return r;
}

int main(void)
{
	reset();
	struct result r = next(true);
	assert(r.pc == USER_PC && r.lr == USER_LR && r.base == BASE && r.slide == SLIDE);
	assert(!r.err && r.trunc && r.frames == 4 && r.bt[3] == USER_LR - 8);
	count = 2;
	r = next(true);
	assert(!r.err && !r.trunc && r.frames == 2);
	walk_error = EFAULT;
	r = next(true);
	assert(r.err == EFAULT && r.trunc && r.frames == 2 && r.bt[1] == USER_LR);

	reset();
	regs.lr = task.mach_header_vm_address = stack[2] = KERNEL_PC;
	r = next(true);
	assert(!r.lr && !r.base && r.frames == 2 && r.err == EFAULT && r.trunc);
	reset();
	stack[1] = USER_LR + 1;
	r = next(true);
	assert(r.frames == 1 && r.err == EFAULT && r.trunc);
	reset();
	const uintptr_t invalid[] = { 0, 4096, USER_PC + 2, map.hi, MACH_VM_MAX_ADDRESS, KERNEL_PC };
	for (unsigned int i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
		regs.pc = invalid[i];
		r = next(false);
		assert(!r.pc && !r.frames && r.err && r.trunc);
	}
	reset();
	missing = true;
	r = next(false);
	assert(!r.pc && !r.base && !r.lr && !r.frames && r.err);
	reset();
	task.map = NULL;
	assert(next(false).pc == 0);
	reset();
	map.kernel = true;
	assert(next(false).pc == 0);
	reset();
	switched = true;
	assert(next(false).pc == 0);
	reset();
	regs.wide = false;
	assert(next(false).pc == 0);
	reset();
	irq = false;
	assert(next(false).err == EDEADLK);
	reset();
	preempt_off = true;
	assert(next(false).err == EDEADLK);
	reset();
	faults_off = true;
	r = next(false);
	assert(faults_off && r.err == EDEADLK && r.pc == USER_PC && r.trunc);
	reset();
	while (events < 4320) {
		r = next(true);
		assert(r.pc == USER_PC && r.frames == 4 && !r.err);
	}
	assert(events == 4320 && logged == 16 + (4320 - 16) / 4);
	printf("PASS SpringBoard SIGTRAP observer: %u synthetic exits, %u samples, %u no-fault walks\n",
	    events, logged, walks);
	return 0;
}
