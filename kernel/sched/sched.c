#include <os/list.h>
#include <os/lock.h>
#include <os/sched.h>
#include <os/time.h>
#include <os/mm.h>
#include <screen.h>
#include <printk.h>
#include <assert.h>

pcb_t pcb[NUM_MAX_TASK];
const ptr_t pid0_stack = INIT_KERNEL_STACK + PAGE_SIZE;
pcb_t pid0_pcb = {
    .pid = 0,
    .kernel_sp = (ptr_t)pid0_stack,
    .user_sp = (ptr_t)pid0_stack,
    .workload = 0,
    .weight = 1,
    .stride = 0,
    .pass = 0,
    .last_workload = 0,
    .sched_workload = 0
};

LIST_HEAD(ready_queue);
LIST_HEAD(sleep_queue);

/* global process id */
pid_t process_id = 1;

pcb_t *node_to_pcb(list_node_t *node) {
    return (pcb_t *)((char *)node - 2 * sizeof(reg_t));
}

void do_scheduler(void)
{
    // TODO: [p2-task3] Check sleep queue to wake up PCBs
    check_sleeping();

    /************************************************************/
    /* Do not touch this comment. Reserved for future projects. */
    /************************************************************/

    // TODO: [p2-task1] Modify the current_running pointer.
    pcb_t *prev_proc = current_running;
    pcb_t *next_proc = &pid0_pcb;

    // Reinsert running task (except pid0) into ready queue with updated pass
    if (prev_proc->pid != 0 && prev_proc->status == TASK_RUNNING) {
        prev_proc->status = TASK_READY;
        // advance its pass by its stride to reflect consumed slice
        prev_proc->pass += prev_proc->stride;
        list_push_back(&ready_queue, &prev_proc->list_node);
    }

    // Pick task with minimal pass (stride scheduling). Traverse ready_queue.
    if (!list_is_empty(&ready_queue)) {
        list_node_t *min_node = NULL;
        uint64_t min_pass = (uint64_t)-1;
        for (list_node_t *iter = ready_queue.next; iter != &ready_queue; iter = iter->next) {
            pcb_t *p = node_to_pcb(iter);
            if (p->pass < min_pass) {
                min_pass = p->pass;
                min_node = iter;
            }
        }
        // detach selected node
        list_del_node(min_node);
        next_proc = node_to_pcb(min_node);
    }

    next_proc->status = TASK_RUNNING;
    // For visualization fairness: ensure weight >=1; if stride==0 (pid0) keep 0.

    switch_to(prev_proc, next_proc);
    screen_move_cursor(current_running->cursor_x, current_running->cursor_y);
}

void do_sleep(uint32_t sleep_time)
{
    // TODO: [p2-task3] sleep(seconds)
    // NOTE: you can assume: 1 second = 1 `timebase` ticks
    // 1. block the current_running
    do_block(&current_running->list_node, &sleep_queue);
    // 2. set the wake up time for the blocked task
    current_running->wakeup_time = get_timer() + sleep_time;
    // 3. reschedule because the current_running is blocked.
    do_scheduler();
}

void do_block(list_node_t *pcb_node, list_head_t *queue)
{
    // TODO: [p2-task2] block the pcb task into the block queue
    list_del_node(pcb_node);
    node_to_pcb(pcb_node)->status = TASK_BLOCKED;
    list_push_back(queue, pcb_node);
}

void do_unblock(list_node_t *pcb_node)
{
    // TODO: [p2-task2] unblock the `pcb` from the block queue
    list_del_node(pcb_node);
    node_to_pcb(pcb_node)->status = TASK_READY;
    list_push_back(&ready_queue, pcb_node);
}

#define BIG_STRIDE 8000ULL

// Dynamically set workload, recompute weight and stride.
// workload 表示剩余距离或当前进度的一个“负载”值: 值越大说明离目标还远，应给予更高权重
// 简单策略: weight = 1 + (max_workload - this_workload) scaling? 但我们只知道单个值。
// 我们维护当前所有 ready/running 用户任务的最大与最小 workload，以便归一化。
static uint32_t sched_max_workload(void) {
    uint32_t mx = 1;
    for (int i=0;i<NUM_MAX_TASK;i++) {
        if (pcb[i].pid && pcb[i].status != TASK_EXITED) {
            uint32_t sw = pcb[i].sched_workload;
            if (sw > mx) mx = sw;
        }
    }
    return mx;
}
static uint32_t sched_min_workload(void) {
    uint32_t mn = (uint32_t)-1;
    int found = 0;
    for (int i=0;i<NUM_MAX_TASK;i++) {
        if (pcb[i].pid && pcb[i].status != TASK_EXITED) {
            uint32_t sw = pcb[i].sched_workload;
            if (!found || sw < mn) mn = sw;
            found = 1;
        }
    }
    return found ? mn : 0;
}

void do_set_sche_workload(uint32_t workload)
{
    pcb_t *p = current_running;
    p->workload = workload;
    // Smooth sudden positive jump after 0 using ramping: if workload increases sharply
    // from near zero, raise sched_workload gradually to avoid unfair spike.
    const uint32_t RAMP_STEP = 4; // max increase per report
    if (p->sched_workload == 0) {
        // initialize smoothing base
        p->sched_workload = workload;
    } else {
        if (workload > p->sched_workload) {
            uint32_t diff = workload - p->sched_workload;
            if (diff > RAMP_STEP)
                p->sched_workload += RAMP_STEP;
            else
                p->sched_workload = workload;
        } else {
            // workload decreased or equal -> follow immediately (no need to delay falling edge)
            p->sched_workload = workload;
        }
    }

    uint32_t sw_adj = p->sched_workload;
    const uint32_t MIN_WEIGHT = 2;
    const uint32_t MAX_WEIGHT = 8;
    uint32_t mx = sched_max_workload();
    uint32_t mn = sched_min_workload();
    uint32_t span = (mx > mn) ? (mx - mn) : 1;
    uint32_t w = MIN_WEIGHT + (uint64_t)(sw_adj - mn) * (MAX_WEIGHT - MIN_WEIGHT) / span;
    if (w < MIN_WEIGHT) w = MIN_WEIGHT;
    p->weight = w;
    p->stride = (p->weight) ? (uint32_t)(BIG_STRIDE / p->weight) : BIG_STRIDE;
    // Do not change its pass immediately; pass advances when it consumes a slice.
}
