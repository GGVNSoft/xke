#include "SCHED.H"
#include "STRING.H"

typedef struct {
    u64 r15, r14, r13, r12, r11, r10, r9, r8;
    u64 rbp, rdi, rsi, rdx, rcx, rbx, rax;
    u64 vector, err_code;
    u64 rip, cs, rflags, rsp, ss;
} sched_frame_t;

static task_t tasks[TASK_MAX];
static int n_tasks;
static int cur_idx;
static task_t *cur_task;

static void copy_name(char *dst, const char *src) {
    int i = 0;
    if (!src) src = "";
    while (src[i] && i < TASK_NAME_LEN - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

void task_init(void) {
    memset(tasks, 0, sizeof(tasks));
    n_tasks = 1;
    cur_idx = 0;
    cur_task = &tasks[0];
    tasks[0].id = 0;
    copy_name(tasks[0].name, "kmain");
    tasks[0].state = TASK_RUNNING;
}

int task_create(const char *name, void (*entry)(void)) {
    if (!entry || n_tasks >= TASK_MAX) return -1;

    int id = n_tasks;
    task_t *t = &tasks[id];
    memset(t, 0, sizeof(*t));
    t->id = (u32)id;
    copy_name(t->name, name ? name : "task");
    t->state = TASK_READY;
    t->stack = (u8 *)(uintptr_t)(TASK_STACK_AREA + id * TASK_STACK_SIZE);
    memset(t->stack, 0, TASK_STACK_SIZE);

    u8 *top = t->stack + TASK_STACK_SIZE;
    t->frame[17] = (u64)(uintptr_t)entry;
    t->frame[18] = 0x10;
    t->frame[19] = 0x202;
    t->frame[20] = (u64)(uintptr_t)(top - 16);
    t->frame[21] = 0x18;

    n_tasks++;
    return id;
}

task_t *task_current(void) { return cur_task; }
int task_count(void) { return n_tasks; }

task_t *task_get(int i) {
    return (i >= 0 && i < n_tasks) ? &tasks[i] : NULL;
}

const char *task_state_name(task_state_t state) {
    switch (state) {
        case TASK_FREE: return "free";
        case TASK_READY: return "ready";
        case TASK_RUNNING: return "RUN";
    }
    return "?";
}

static int find_next(void) {
    if (n_tasks <= 1) return cur_idx;
    for (int i = 1; i <= n_tasks; i++) {
        int n = (cur_idx + i) % n_tasks;
        if (tasks[n].state != TASK_FREE) return n;
    }
    return cur_idx;
}

void task_tick(void *regs) {
    if (!regs || n_tasks <= 1 || !cur_task) return;

    sched_frame_t *frame = (sched_frame_t *)regs;
    cur_task->ticks++;
    if (cur_task->ticks < TASK_QUANTUM) return;
    cur_task->ticks = 0;

    int n = find_next();
    if (n == cur_idx) return;

    task_t *from = cur_task;
    task_t *to = &tasks[n];

    memcpy(from->frame, frame, sizeof(from->frame));
    memcpy(frame, to->frame, sizeof(to->frame));

    from->state = TASK_READY;
    to->state = TASK_RUNNING;
    from->switches++;
    to->switches++;
    cur_task = to;
    cur_idx = n;
}

void task_yield(void) {
    __asm__ volatile("sti; hlt");
}
