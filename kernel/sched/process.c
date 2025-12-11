#include <os/list.h>
#include <os/sched.h>
#include <os/loader.h>
#include <os/mm.h>
#include <os/string.h>
#include <os/task.h>
#include <os/irq.h>
#include <csr.h>
#include <printk.h>
#include <util.h>
#include <os/lock.h>

extern void ret_from_exception();

void init_pcb_stack(
    ptr_t kernel_stack, ptr_t user_stack, ptr_t entry_point,
    pcb_t *pcb, int argc, char *argv[])
{
    regs_context_t *pt_regs =
        (regs_context_t *)(kernel_stack - sizeof(regs_context_t));
    
    // Initialize registers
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

    // Handle arguments
    // a0 = argc
    // a1 = argv (pointer to array of pointers on user stack)
    
    // We need to copy argv strings and array to user stack.
    // Since we are in kernel and share address space, we can write directly to user_stack.
    // Layout:
    // High Address
    // [ Strings ]
    // [ argv array ]
    // [ alignment ]
    // Low Address <- user_sp
    
    uintptr_t current_sp = user_stack;
    
    if (argc > 0) {
        current_sp -= (argc + 1) * sizeof(uintptr_t);
        uintptr_t *argv_base = (uintptr_t *)current_sp;

        for (int k = 0; k < argc; k++) {
            int len = strlen(argv[k]) + 1;
            current_sp -= len;
            memcpy((uint8_t *)current_sp, (uint8_t *)argv[k], len);
            argv_base[k] = current_sp;
        }
        argv_base[argc] = 0;
        
        current_sp = ROUNDDOWN(current_sp, 128);
        
        pt_regs->regs[REG_A0] = (reg_t)argc;
        pt_regs->regs[REG_A1] = (reg_t)argv_base;
        pt_regs->regs[REG_SP] = (reg_t)current_sp;
    } else {
        pt_regs->regs[REG_A0] = 0;
        pt_regs->regs[REG_A1] = 0;
    }

    switchto_context_t *pt_switchto =
        (switchto_context_t *)((ptr_t)pt_regs - sizeof(switchto_context_t));
    for (int i = 0; i < REG_SAVED_NUM; i++) {
        pt_switchto->regs[i] = 0;
    }
    pt_switchto->regs[REG_SAVED_RA] = (reg_t)ret_from_exception;
    pt_switchto->regs[REG_SAVED_SP] = (reg_t)pt_regs;
    pcb->kernel_sp = (reg_t)pt_switchto;
    pcb->user_sp = (reg_t)user_stack; // This is initial user_sp, but regs[SP] is what matters
}

pid_t do_exec(char *name, int argc, char *argv[])
{
    // 1. Find free PCB
    int i;
    for (i = 0; i < NUM_MAX_TASK; i++) {
        if (pcb[i].status == TASK_EXITED) {
            break;
        }
    }
    if (i == NUM_MAX_TASK) {
        printk("No more PCB!\n");
        return 0;
    }
    
    // 2. Load task
    ptr_t entry_point = load_task_img_name(name);
    if (entry_point == 0) {
        printk("Task '%s' not found!\n", name);
        return 0;
    }

    // 3. Init PCB
    pcb_t *p = &pcb[i];
    // If reusing, we might want to keep pid generation unique?
    // But for now, let's just use index+1 or keep existing pid if reusing?
    // Lab usually expects simple pid = index + 1.
    p->pid = i + 1;
    p->status = TASK_READY;
    p->cursor_x = 0;
    p->cursor_y = 0;
    p->wakeup_time = 0;
    p->workload = 0;
    p->finished_round = 0;
    p->weight = 1;
    p->stride = 0;
    p->pass = 0;
    p->lock_num = 0;
    strcpy(p->name, name);
    
    p->wait_list.next = &p->wait_list;
    p->wait_list.prev = &p->wait_list;

    // 4. Alloc stacks
    if (p->kernel_stack_base == 0) {
        p->kernel_stack_base = allocKernelPage(1);
        p->user_stack_base = allocUserPage(1);
    }
    
    ptr_t kernel_sp = p->kernel_stack_base + PAGE_SIZE;
    ptr_t user_sp = p->user_stack_base + PAGE_SIZE;

    // 5. Init stack context
    init_pcb_stack(kernel_sp, user_sp, entry_point, p, argc, argv);

    // 6. Add to ready queue
    list_push_back(&ready_queue, &p->list_node);

    printl("[process] Initialized task %s pcb.\n", name);
    printl("- kernel sp: 0x%x  base: 0x%x\n", p->kernel_sp, p->kernel_stack_base);
    printl("- user sp:   0x%x  base: 0x%x\n", p->user_sp, p->user_stack_base);

    return p->pid;
}

void do_exit(void)
{
    do_kill(current_running->pid);
}

int do_kill(pid_t pid)
{
    pcb_t *p = NULL;
    if (pid == 0) return 0; // Can't kill pid 0 (idle)? Or pid 0 is invalid.

    for (int i = 0; i < NUM_MAX_TASK; i++) {
        if (pcb[i].pid == pid) {
            p = &pcb[i];
            break;
        }
    }

    if (!p || p->status == TASK_EXITED) {
        return 0; // Not found or already exited
    }

    // Remove from ready/specific block queues
    if (p->status == TASK_READY || p->status == TASK_BLOCKED) {
        list_del_node(&p->list_node);
    }

    // Release and cleanup any mutex resources the process holds or waits for
    do_mutex_release_by_pcb(p);

    p->status = TASK_EXITED;
    p->pid = 0; // Mark as unused? Or keep pid to avoid reuse immediately?
    // If we set pid=0, do_waitpid might fail if it checks pid.
    // But do_waitpid checks pcb[i].pid.
    // Let's keep pid, but status is EXITED.
    // Reuse logic in do_exec checks status == TASK_EXITED.
    
    // Wake up waiting processes
    while (!list_is_empty(&p->wait_list)) {
        list_node_t *node = p->wait_list.next;
        do_unblock(node);
    }

    if (p == current_running) {
        do_scheduler();
    }

    return 1;
}

int do_waitpid(pid_t pid)
{
    pcb_t *p = NULL;
    for (int i = 0; i < NUM_MAX_TASK; i++) {
        if (pcb[i].pid == pid) {
            p = &pcb[i];
            break;
        }
    }

    if (!p) return 0;
    if (p->status == TASK_EXITED) return 0;

    // Block current process
    current_running->status = TASK_BLOCKED;
    list_push_back(&p->wait_list, &current_running->list_node);
    do_scheduler();
    
    return 1;
}

void do_process_show()
{
    printk("[PROCESS TABLE]\n");
    for (int i = 0; i < NUM_MAX_TASK; i++) {
        if (pcb[i].pid != 0 && pcb[i].status != TASK_EXITED) {
            char *status_str;
            switch (pcb[i].status) {
                case TASK_BLOCKED: status_str = "BLOCKED"; break;
                case TASK_RUNNING: status_str = "RUNNING"; break;
                case TASK_READY:   status_str = " READY "; break;
                case TASK_EXITED:  status_str = " EXITED"; break;
                default:           status_str = "UNKNOWN"; break;
            }
            printk("[%d] PID: %d  STATUS: %s  MASK: 0x%x  NAME: %s  CPU: %u\n",
                   i, pcb[i].pid, status_str, pcb[i].cpu_mask, pcb[i].name, pcb[i].cpu_id);
        }
    }
}

pid_t do_getpid()
{
    return current_running->pid;
}
