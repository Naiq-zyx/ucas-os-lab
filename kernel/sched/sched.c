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
    .user_sp = (ptr_t)pid0_stack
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
    pcb_t *next_proc;

    if (prev_proc->pid != 0 && prev_proc->status == TASK_RUNNING) {
        prev_proc->status = TASK_READY;
        list_push_back(&ready_queue, &prev_proc->list_node);
    }

    if (list_is_empty(&ready_queue)) {
        next_proc = &pid0_pcb;
    } else {
        list_node_t *next_node = ready_queue.next;
        list_del_node(next_node);
        next_proc = node_to_pcb(next_node);
    }

    next_proc->status = TASK_RUNNING;

    // TODO: [p2-task1] switch_to current_running
    // No need to explicitly assign next_proc to current_running, because
    // this is done inside switch_to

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
