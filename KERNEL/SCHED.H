#pragma once
#include "TYPES.H"

#define TASK_MAX 4
#define TASK_STACK_SIZE 8192
#define TASK_NAME_LEN 24
#define TASK_QUANTUM 10
#define TASK_STACK_AREA 0x110000

typedef enum {
    TASK_FREE = 0,
    TASK_READY,
    TASK_RUNNING
} task_state_t;

typedef struct {
    u32 id;
    char name[TASK_NAME_LEN];
    task_state_t state;
    u32 ticks;
    u32 switches;
    u64 frame[22];
    u8 *stack;
} task_t;

void task_init(void);
int task_create(const char *name, void (*entry)(void));
void task_tick(void *regs);
void task_yield(void);
task_t *task_current(void);
task_t *task_get(int i);
int task_count(void);
const char *task_state_name(task_state_t state);
