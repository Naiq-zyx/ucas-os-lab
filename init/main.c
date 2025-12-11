#include <common.h>
#include <asm.h>
#include <asm/unistd.h>
#include <os/loader.h>
#include <os/irq.h>
#include <os/sched.h>
#include <os/lock.h>
#include <os/kernel.h>
#include <os/task.h>
#include <os/string.h>
#include <os/mm.h>
#include <os/time.h>
#include <sys/syscall.h>
#include <screen.h>
#include <printk.h>
#include <os/ioimage.h>
#include <type.h>
#include <csr.h>
#include <os/smp.h>

#define VERSION_BUF 50
#define NEWLINE "\n\r"
#define COMMANDS "Commands: list | run <name> | batch list | batch add <line> | batch write <line> | batch run | q" NEWLINE

int version = 2; // version must between 0 and 9
char buf[VERSION_BUF];

// Task info array
task_info_t tasks[TASK_MAXNUM];
static int tasknum = 0;
char *run_tasks[] = {};
static unsigned long batch_offset = 0;
static unsigned int  batch_size   = 0;

extern void ret_from_exception();

static void init_jmptab(void)
{
    volatile long (*(*jmptab))() = (volatile long (*(*))())KERNEL_JMPTAB_BASE;

    jmptab[CONSOLE_PUTSTR]  = (volatile long (*)())port_write;
    jmptab[CONSOLE_PUTCHAR] = (volatile long (*)())port_write_ch;
    jmptab[CONSOLE_GETCHAR] = (volatile long (*)())port_read_ch;
    jmptab[SD_READ]         = (volatile long (*)())sd_read;
    jmptab[SD_WRITE]        = (volatile long (*)())sd_write;
    jmptab[QEMU_LOGGING]    = (volatile long (*)())qemu_logging;
    jmptab[SET_TIMER]       = (volatile long (*)())set_timer;
    jmptab[READ_FDT]        = (volatile long (*)())read_fdt;
    jmptab[MOVE_CURSOR]     = (volatile long (*)())screen_move_cursor;
    jmptab[PRINT]           = (volatile long (*)())printk;
    jmptab[YIELD]           = (volatile long (*)())do_scheduler;
    jmptab[MUTEX_INIT]      = (volatile long (*)())do_mutex_lock_init;
    jmptab[MUTEX_ACQ]       = (volatile long (*)())do_mutex_lock_acquire;
    jmptab[MUTEX_RELEASE]   = (volatile long (*)())do_mutex_lock_release;

    // TODO: [p2-task1] (S-core) initialize system call table.

}

static void init_task_info(void)
{
    // TODO: [p1-task4] Init 'tasks' array via reading app-info sector
    // NOTE: You need to get some related arguments from bootblock first

    tasknum = *(volatile short *)BB_TASK_NUM_LOC;
    unsigned long taskinfo_offset = *(volatile unsigned long *)BB_TASKINFO_LOC;
    batch_offset = *(volatile unsigned long *)BB_BATCH_OFFS_LOC;
    batch_size   = *(volatile unsigned int  *)BB_BATCH_SIZE_LOC;
    if (tasknum > TASK_MAXNUM) tasknum = TASK_MAXNUM;

    uint32_t bytes = (uint32_t)(tasknum * sizeof(task_info_t));
    uint8_t *pdst = (uint8_t *)tasks;

    uint32_t cur_off = (uint32_t)taskinfo_offset;
    uint32_t cur_sector = cur_off / SECTOR_SIZE;
    uint32_t first_remain  = cur_off % SECTOR_SIZE;
    static uint8_t tmpbuf[SECTOR_SIZE];

    if (first_remain != 0) {
        bios_sd_read((unsigned long)tmpbuf, 1, cur_sector);
        uint32_t read_size = SECTOR_SIZE - first_remain;
        if (read_size > bytes) read_size = bytes;
        memcpy(pdst, tmpbuf + first_remain, read_size);
        pdst += read_size; bytes -= read_size; cur_off += read_size; cur_sector++;
    }

    uint32_t full_secs = bytes / SECTOR_SIZE;
    if (full_secs) {
        bios_sd_read((unsigned long)pdst, full_secs, cur_sector);
        uint32_t read_size = full_secs * SECTOR_SIZE;
        pdst += read_size; bytes -= read_size; cur_off += read_size; cur_sector += full_secs;
    }

    if (bytes) {
        bios_sd_read((unsigned long)tmpbuf, 1, cur_sector);
        memcpy(pdst, tmpbuf, bytes);
    }

    // for (int i = 0; i < tasknum; i++) {
    //     bios_putstr(tasks[i].name);
    //     bios_putstr(NEWLINE);
    // }

}

/************************************************************/
static void init_pcb_stack(
    ptr_t kernel_stack, ptr_t user_stack, ptr_t entry_point,
    pcb_t *pcb)
{
     /* TODO: [p2-task3] initialization of registers on kernel stack
      * HINT: sp, ra, sepc, sstatus
      * NOTE: To run the task in user mode, you should set corresponding bits
      *     of sstatus(SPP, SPIE, etc.).
      */
    regs_context_t *pt_regs =
        (regs_context_t *)(kernel_stack - sizeof(regs_context_t));
    for (int i = 0; i < REG_NUM; i++) {
        pt_regs->regs[i] = 0;
    }
    pt_regs->regs[REG_RA] = (reg_t)entry_point;
    pt_regs->regs[REG_SP] = (reg_t)user_stack;
    pt_regs->regs[REG_TP] = (reg_t)pcb;
    pt_regs->sepc = (reg_t)entry_point;
    pt_regs->sstatus = 0;
    pt_regs->sstatus &= ~SR_SPP;
    pt_regs->sstatus |= SR_SPIE;

    /* TODO: [p2-task1] set sp to simulate just returning from switch_to
     * NOTE: you should prepare a stack, and push some values to
     * simulate a callee-saved context.
     */
    switchto_context_t *pt_switchto =
        (switchto_context_t *)((ptr_t)pt_regs - sizeof(switchto_context_t));
    for (int i = 0; i < REG_SAVED_NUM; i++) {
        pt_switchto->regs[i] = 0;
    }
    pt_switchto->regs[REG_SAVED_RA] = (reg_t)ret_from_exception;
    pt_switchto->regs[REG_SAVED_SP] = (reg_t)pt_regs;
    pcb->kernel_sp = (reg_t)pt_switchto;
    pcb->user_sp = (reg_t)user_stack;
}

static void init_pcb(void)
{
    /* TODO: [p2-task1] load needed tasks and init their corresponding PCB */
    
    // for (int i = 0; i < tasknum && i < TASK_MAXNUM; i++) {
    for (int i = 0; i < sizeof(run_tasks)/sizeof(char *); i++) {
        ptr_t kernel_sp = allocPage(1) + PAGE_SIZE;
        ptr_t user_sp = allocPage(1) + PAGE_SIZE;
        ptr_t entry_point = load_task_img_name(run_tasks[i]);
        // ptr_t entry_point = load_task_img_name(tasks[i].name);
        pcb[i] = (pcb_t){
            .pid = i + 1,
            .status = TASK_READY,
            .cursor_x = 0,
            .cursor_y = 0,
            .wakeup_time = 0,
        };
        strcpy(pcb[i].name, run_tasks[i]);
        pcb[i].wait_list.next = &pcb[i].wait_list;
        pcb[i].wait_list.prev = &pcb[i].wait_list;
        list_push_back(&ready_queue, &pcb[i].list_node);
        init_pcb_stack(kernel_sp, user_sp, entry_point, &pcb[i]);
    }

    /* TODO: [p2-task1] remember to initialize 'current_running' */
    current_running_array[0] = &pid0_pcb;
    current_running_array[1] = &s_pid0_pcb;
    strcpy(pid0_pcb.name, "init");
    pid0_pcb.wait_list.next = &pid0_pcb.wait_list;
    pid0_pcb.wait_list.prev = &pid0_pcb.wait_list;
    pid0_pcb.status = TASK_RUNNING;
    s_pid0_pcb.wait_list.next = &s_pid0_pcb.wait_list;
    s_pid0_pcb.wait_list.prev = &s_pid0_pcb.wait_list;
    s_pid0_pcb.status = TASK_READY;
}

static void init_syscall(void)
{
    // TODO: [p2-task3] initialize system call table.
    syscall[SYSCALL_SLEEP]          = (long (*)())do_sleep;
    syscall[SYSCALL_YIELD]          = (long (*)())do_scheduler;
    syscall[SYSCALL_READCH]         = (long (*)())screen_getchar;
    syscall[SYSCALL_WRITE]          = (long (*)())screen_write;
    syscall[SYSCALL_CURSOR]         = (long (*)())screen_move_cursor;
    syscall[SYSCALL_REFLUSH]        = (long (*)())screen_reflush;
    syscall[SYSCALL_CLEAR]          = (long (*)())screen_clear;
    syscall[SYSCALL_GET_TIMEBASE]   = (long (*)())get_time_base;
    syscall[SYSCALL_GET_TICK]       = (long (*)())get_ticks;
    // lock syscalls
    syscall[SYSCALL_LOCK_INIT]      = (long (*)())do_mutex_lock_init;
    syscall[SYSCALL_LOCK_ACQ]       = (long (*)())do_mutex_lock_acquire;
    syscall[SYSCALL_LOCK_RELEASE]   = (long (*)())do_mutex_lock_release;
    syscall[SYSCALL_SET_WORKLOAD]   = (long (*)())do_set_sche_workload;
    // process syscalls
    syscall[SYSCALL_EXEC]           = (long (*)())do_exec;
    syscall[SYSCALL_EXIT]           = (long (*)())do_exit;
    syscall[SYSCALL_KILL]           = (long (*)())do_kill;
    syscall[SYSCALL_WAITPID]        = (long (*)())do_waitpid;
    syscall[SYSCALL_PS]             = (long (*)())do_process_show;
    syscall[SYSCALL_GETPID]         = (long (*)())do_getpid;
    // barrier syscalls
    syscall[SYSCALL_BARR_INIT]        = (long (*)())do_barrier_init;
    syscall[SYSCALL_BARR_WAIT]        = (long (*)())do_barrier_wait;
    syscall[SYSCALL_BARR_DESTROY]     = (long (*)())do_barrier_destroy;
    // condition variable syscalls
    syscall[SYSCALL_COND_INIT]       = (long (*)())do_condition_init;
    syscall[SYSCALL_COND_WAIT]       = (long (*)())do_condition_wait;
    syscall[SYSCALL_COND_SIGNAL]     = (long (*)())do_condition_signal;
    syscall[SYSCALL_COND_BROADCAST]  = (long (*)())do_condition_broadcast;
    syscall[SYSCALL_COND_DESTROY]    = (long (*)())do_condition_destroy;
    // mailbox syscalls
    syscall[SYSCALL_MBOX_OPEN]      = (long (*)())do_mbox_open;
    syscall[SYSCALL_MBOX_CLOSE]     = (long (*)())do_mbox_close;
    syscall[SYSCALL_MBOX_SEND]      = (long (*)())do_mbox_send;
    syscall[SYSCALL_MBOX_RECV]      = (long (*)())do_mbox_recv;
}
/************************************************************/

/*
 * Once a CPU core calls this function,
 * it will stop executing!
 */
static void kernel_brake(void)
{
    disable_interrupt();
    unlock_kernel();
    while (1)
        __asm__ volatile("wfi");
}

int main(void)
{    
    if (get_current_cpu_id() == 0) {
        current_running_array[0] = &pid0_pcb;

        // Init jump table provided by kernel and bios(ΦωΦ)
        init_jmptab();

        // Init symmetric multiprocessing (QAQ)
        smp_init();
        lock_kernel();
        cpu_id = get_current_cpu_id();
        printk("> [SMP] hart %ld initialized.\n", cpu_id);

        // Init task information (〃'▽'〃)
        init_task_info();

        // Init Process Control Blocks |•'-'•) ✧
        init_pcb();
        printk("> [INIT] PCB initialization succeeded.\n");

        // Read CPU frequency (｡•ᴗ-)_
        time_base = bios_read_fdt(TIMEBASE);

        // Init lock mechanism o(´^｀)o
        init_locks();
        printk("> [INIT] Lock mechanism initialization succeeded.\n");
        // Init barriers and conditions
        init_barriers();
        init_conditions();

        // Init mailbox IPC
        init_mbox();

        // Init interrupt (^_^)
        init_exception();
        printk("> [INIT] Interrupt processing initialization succeeded.\n");

        // Init system call table (0_0)
        init_syscall();
        printk("> [INIT] System call initialized successfully.\n");

        // Init screen (QAQ)
        init_screen();
        printk("> [INIT] SCREEN initialization succeeded.\n");

        // do_exec("shell", 0, NULL);

        unlock_kernel();
        wakeup_other_hart();
        lock_kernel();
    } else {
        lock_kernel();
        setup_exception();
        cpu_id = 1;
        current_running->status = TASK_RUNNING;
        current_running->cursor_x = 0;
        current_running->cursor_y = 5;
    }
    

    /*
     * Just start kernel with VM and print this string
     * in the first part of task 1 of project 4.
     * NOTE: if you use SMP, then every CPU core should call
     *  `kernel_brake()` to stop executing!
     */
    printk("> [INIT] CPU #%u has entered kernel with VM!\n", cpu_id);
    // TODO: [p4-task1 cont.] remove the brake and continue to start user processes.
    kernel_brake();

    // TODO: [p2-task4] Setup timer interrupt and enable all interrupt globally
    // NOTE: The function of sstatus.sie is different from sie's
    bios_set_timer(get_ticks() + TIMER_INTERVAL);

    printk("> [INIT] CPU %u init succeeded.\n", cpu_id);

    unlock_kernel();

    // Infinite while loop, where CPU stays in a low-power state (QAQQQQQQQQQQQ)
    while (1)
    {
        // If you do non-preemptive scheduling, it's used to surrender control
        // do_scheduler();

        // If you do preemptive scheduling, they're used to enable CSR_SIE and wfi
        enable_preempt();
        asm volatile("wfi");
    }

    return 0;
}
