#include <os/lock.h>
#include <os/sched.h>
#include <os/list.h>
#include <atomic.h>
#include <os/sched.h>
#include <printk.h>

mutex_lock_t mlocks[LOCK_NUM];
barrier_t barriers[BARRIER_NUM];
condition_t conditions[CONDITION_NUM];

void init_locks(void)
{
    /* TODO: [p2-task2] initialize mlocks */
    for (int i = 0; i < LOCK_NUM; i++) {
        mlocks[i] = (mutex_lock_t){
            .block_queue = {&mlocks[i].block_queue, &mlocks[i].block_queue},
            .lock.status = UNLOCKED,
            .key = -1,
        };
    }
}

void spin_lock_init(spin_lock_t *lock)
{
    /* TODO: [p2-task2] initialize spin lock */
}

int spin_lock_try_acquire(spin_lock_t *lock)
{
    /* TODO: [p2-task2] try to acquire spin lock */
    return 0;
}

void spin_lock_acquire(spin_lock_t *lock)
{
    /* TODO: [p2-task2] acquire spin lock */
}

void spin_lock_release(spin_lock_t *lock)
{
    /* TODO: [p2-task2] release spin lock */
}

int do_mutex_lock_init(int key)
{
    /* TODO: [p2-task2] initialize mutex lock */
    for (int i = 0; i < LOCK_NUM; i++) {
        if (mlocks[i].key == key)
            return i;
    }
    for (int i = 0; i < LOCK_NUM; i++) {
        if (mlocks[i].key == -1) {
            mlocks[i].key = key;
            return i;
        }
    }
    return -1;
}

void do_mutex_lock_acquire(int mlock_idx)
{
    /* TODO: [p2-task2] acquire mutex lock */
    mutex_lock_t *mlock = &mlocks[mlock_idx];
    while (mlock->lock.status == LOCKED) {
        do_block(&current_running->list_node, &mlock->block_queue);
        do_scheduler();
    }
    mlock->lock.status = LOCKED;
    current_running->mlocks[current_running->lock_num++] = mlock;
}

static void do_mutex_lock_release_core(int mlock_idx)
{
    /* TODO: [p2-task2] release mutex lock */
    mutex_lock_t *mlock = &mlocks[mlock_idx];
    if (!list_is_empty(&mlock->block_queue)) {
        do_unblock(mlock->block_queue.next);
    }
    mlock->lock.status = UNLOCKED;
    for (int i = 0; i < current_running->lock_num; i++) {
        if (current_running->mlocks[i] == mlock) {
            for (int j = i + 1; j < current_running->lock_num; j++) {
                current_running->mlocks[j-1] = current_running->mlocks[j];
            }
            current_running->mlocks[current_running->lock_num--] = NULL;
            break;
        }
    }
}

void do_mutex_lock_release(int mlock_idx)
{
    /* TODO: [p2-task2] release mutex lock */
    do_mutex_lock_release_core(mlock_idx);
    do_scheduler();
}

void do_mutex_release_by_pcb(pcb_t *p)
{
    if (!p) return;

    /* Release locks currently held by p */
    for (int i = 0; i < p->lock_num; i++) {
        mutex_lock_t *mlock = p->mlocks[i];
        if (!mlock) continue;
        if (!list_is_empty(&mlock->block_queue)) {
            do_unblock(mlock->block_queue.next);
        }
        mlock->lock.status = UNLOCKED;
    }
    for (int i = 0; i < p->lock_num; i++) {
        p->mlocks[i] = NULL;
    }
    p->lock_num = 0;

    for (int i = 0; i < LOCK_NUM; i++) {
        list_head_t *q = &mlocks[i].block_queue;
        for (list_node_t *node = q->next; node != q; ) {
            list_node_t *next = node->next;
            if (node == &p->list_node) {
                list_del_node(node);
                break;
            }
            node = next;
        }
    }
}


void init_barriers(void)
{
    for (int i = 0; i < BARRIER_NUM; i++) {
        barriers[i] = (barrier_t){
            .key = -1,
            .goal = 0,
            .count = 0,
            .wait_queue = {
                &barriers[i].wait_queue,
                &barriers[i].wait_queue
            }
        };
    }
}

int do_barrier_init(int key, int goal)
{
    for (int i = 0; i < BARRIER_NUM; i++) {
        if (barriers[i].key == key)
            return i;
    }
    for (int i = 0; i < BARRIER_NUM; i++) {
        if (barriers[i].key == -1) {
            barriers[i].key = key;
            barriers[i].goal = goal;
            barriers[i].count = 0;
            return i;
        }
    }
    return -1;
}

void do_barrier_wait(int bar_idx)
{
    barrier_t *bar = &barriers[bar_idx];
    bar->count++;
    if (bar->count < bar->goal) {
        do_block(&current_running->list_node, &bar->wait_queue);
        do_scheduler();
    } else {
        while (!list_is_empty(&bar->wait_queue))
            do_unblock(bar->wait_queue.next);
        bar->count = 0;
    }
}

void do_barrier_destroy(int bar_idx)
{
    barrier_t *bar = &barriers[bar_idx];
    while (!list_is_empty(&bar->wait_queue))
        do_unblock(bar->wait_queue.next);
    bar->key = -1;
    bar->goal = 0;
    bar->count = 0;
}

void init_conditions(void)
{
    for (int i = 0; i < CONDITION_NUM; i++) {
        conditions[i] = (condition_t){
            .key = -1,
            .wait_queue = {
                &conditions[i].wait_queue,
                &conditions[i].wait_queue
            }
        };
    }
}

int do_condition_init(int key)
{
    for (int i = 0; i < CONDITION_NUM; i++) {
        if (conditions[i].key == key)
            return i;
    }
    for (int i = 0; i < CONDITION_NUM; i++) {
        if (conditions[i].key == -1) {
            conditions[i].key = key;
            return i;
        }
    }
    return -1;
}

void do_condition_wait(int cond_idx, int mutex_idx)
{
    condition_t *cond = &conditions[cond_idx];
    /* release the mutex before waiting */
    do_mutex_lock_release_core(mutex_idx);
    do_block(&current_running->list_node, &cond->wait_queue);
    do_scheduler();
    /* re-acquire after being signaled */
    do_mutex_lock_acquire(mutex_idx);
}

void do_condition_signal(int cond_idx)
{
    condition_t *cond = &conditions[cond_idx];
    if (!list_is_empty(&cond->wait_queue))
        do_unblock(cond->wait_queue.next);
}

void do_condition_broadcast(int cond_idx)
{
    condition_t *cond = &conditions[cond_idx];
    while (!list_is_empty(&cond->wait_queue))
        do_unblock(cond->wait_queue.next);
}

void do_condition_destroy(int cond_idx)
{
    condition_t *cond = &conditions[cond_idx];
    while (!list_is_empty(&cond->wait_queue))
        do_unblock(cond->wait_queue.next);
    cond->key = -1;
}