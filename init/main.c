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
#include <assert.h>
#include <os/ioimage.h>
#include <type.h>
#include <csr.h>

#define VERSION_BUF 50
#define NEWLINE "\n\r"
#define COMMANDS "Commands: list | run <name> | batch list | batch add <line> | batch write <line> | batch run | q" NEWLINE

int version = 2; // version must between 0 and 9
char buf[VERSION_BUF];

// Task info array
task_info_t tasks[TASK_MAXNUM];
static int tasknum = 0;
static unsigned long batch_offset = 0;
static unsigned int  batch_size   = 0;

static int bss_check(void)
{
    for (int i = 0; i < VERSION_BUF; ++i)
    {
        if (buf[i] != 0)
        {
            return 0;
        }
    }
    return 1;
}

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


    /* TODO: [p2-task1] set sp to simulate just returning from switch_to
     * NOTE: you should prepare a stack, and push some values to
     * simulate a callee-saved context.
     */
    switchto_context_t *pt_switchto =
        (switchto_context_t *)((ptr_t)pt_regs - sizeof(switchto_context_t));

}

static void init_pcb(void)
{
    /* TODO: [p2-task1] load needed tasks and init their corresponding PCB */


    /* TODO: [p2-task1] remember to initialize 'current_running' */

}

static void init_syscall(void)
{
    // TODO: [p2-task3] initialize system call table.
}
/************************************************************/

int main(void)
{
    // Init jump table provided by kernel and bios(ΦωΦ)
    init_jmptab();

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

    // Init interrupt (^_^)
    init_exception();
    printk("> [INIT] Interrupt processing initialization succeeded.\n");

    // Init system call table (0_0)
    init_syscall();
    printk("> [INIT] System call initialized successfully.\n");

    // Init screen (QAQ)
    init_screen();
    printk("> [INIT] SCREEN initialization succeeded.\n");

    // TODO: [p2-task4] Setup timer interrupt and enable all interrupt globally
    // NOTE: The function of sstatus.sie is different from sie's
    


    bios_putstr(COMMANDS);

    long ch;
    char namebuf[40];
    int nb_len = 0;
    while (1) {
        bios_putstr("> ");
        nb_len = 0;
        while (1) {
            ch = bios_getchar();
            if (ch == -1) continue;
            if (ch == '\r' || ch == '\n') { bios_putstr(NEWLINE); break; }
            if (ch == '\b' || ch == 127) { // backspace
                if (nb_len > 0) { nb_len--; bios_putstr("\b \b"); }
                continue;
            }
            if (nb_len < (int)sizeof(namebuf)-1) {
                namebuf[nb_len++] = (char)ch;
                bios_putchar((int)ch);
            }
        }
        namebuf[nb_len] = '\0';

        if (nb_len == 0) continue;
        if (strcmp(namebuf, "q") == 0) break;
        if (strcmp(namebuf, "list") == 0) {
            bios_putstr("Available tasks:" NEWLINE);
            for (int i = 0; i < tasknum; ++i) {
                bios_putchar('0' + i);
                bios_putstr(": ");
                bios_putstr(tasks[i].name);
                bios_putstr(NEWLINE);
            }
            continue;
        }

        // run <name>
        if (strncmp(namebuf, "run ", 4) == 0) {
            char *tname = namebuf + 4;
            bios_putstr("[Kernel] Loading ");
            bios_putstr(tname);
            bios_putstr(" ..." NEWLINE);
            uint64_t entry = load_task_img_name(tname);
            if (entry) {
                void (*user_entry)(void) = (void (*)(void))entry;
                user_entry();
                bios_putstr(NEWLINE "[Kernel] Task returned." NEWLINE);
            } else {
                bios_putstr("[Kernel] Load failed or not found." NEWLINE);
            }
            continue;
        }

        // batch list: show current batch content
        if (strcmp(namebuf, "batch list") == 0) {
            if (batch_size == 0) {
                bios_putstr("[Kernel] No batch region." NEWLINE);
                continue;
            }
            static char content[4096];
            if (batch_size > sizeof(content)) {
                bios_putstr("[Kernel] Batch size too big." NEWLINE);
                continue;
            }
            img_read_bytes(content, (uint32_t)batch_offset, batch_size);
            // print until first 0
            unsigned int i = 0; int empty = 1;
            while (i < batch_size && content[i]) {
                empty = 0;
                // print a line
                while (i < batch_size && content[i] && content[i] != '\n') {
                    bios_putchar((int)content[i++]);
                }
                bios_putstr(NEWLINE);
                // skip newline(s)
                while (i < batch_size && (content[i] == '\n' || content[i] == '\r')) i++;
            }
            if (empty) bios_putstr("[Batch] empty." NEWLINE);
            continue;
        }

        // batch add <content>: append one line into batch file
        if (strncmp(namebuf, "batch add ", 10) == 0) {
            if (batch_size == 0) {
                bios_putstr("[Kernel] No batch region." NEWLINE);
                continue;
            }
            static char content[4096];
            if (batch_size > sizeof(content)) {
                bios_putstr("[Kernel] Batch size too big." NEWLINE);
                continue;
            }
            img_read_bytes(content, (uint32_t)batch_offset, batch_size);

            // Find end (first 0)
            unsigned int pos = 0;
            while (pos < batch_size && content[pos] != 0) pos++;
            const char *line = (strncmp(namebuf, "bw ", 3) == 0) ? (namebuf + 3) : (namebuf + 10);
            unsigned int linelen = strlen(line);
            if (pos + linelen + 1 >= batch_size) {
                bios_putstr("[Kernel] Batch full." NEWLINE);
                continue;
            }
            memcpy((uint8_t*)content + pos, (const uint8_t*)line, linelen);
            content[pos + linelen] = '\n';
            img_write_bytes(content, (uint32_t)batch_offset, batch_size);
            bios_putstr("[Kernel] Appended." NEWLINE);
            continue;
        }

        // batch write <content>: overwrite batch file with a single line
        if (strncmp(namebuf, "batch write ", 12) == 0) {
            if (batch_size == 0) {
                bios_putstr("[Kernel] No batch region." NEWLINE);
                continue;
            }
            static char content[4096];
            if (batch_size > sizeof(content)) {
                bios_putstr("[Kernel] Batch size too big." NEWLINE);
                continue;
            }
            // zero buffer then write the line and a trailing \n
            memset((uint8_t*)content, 0, sizeof(content));
            const char *line = namebuf + 12;
            unsigned int linelen = strlen(line);
            if (linelen + 1 >= batch_size) {
                bios_putstr("[Kernel] Line too long." NEWLINE);
                continue;
            }
            memcpy((uint8_t*)content, (const uint8_t*)line, linelen);
            content[linelen] = '\n';
            img_write_bytes(content, (uint32_t)batch_offset, batch_size);
            bios_putstr("[Kernel] Overwritten." NEWLINE);
            continue;
        }

        // batch run: run batch according to file lines
        if (strcmp(namebuf, "batch run") == 0) {
            // keep 'br' as alias
            if (batch_size == 0) {
                bios_putstr("[Kernel] No batch region." NEWLINE);
                continue;
            }
            static char content[4096];
            img_read_bytes(content, (uint32_t)batch_offset, batch_size);
            // Parse lines: each line is a program name; special token PIPE for I/O pass not needed as we use shared buffer
            unsigned int i = 0;
            while (i < batch_size && content[i]) {
                // extract one line
                char line[64]; unsigned int l = 0;
                while (i < batch_size && content[i] && content[i] != '\n' && l < sizeof(line)-1) {
                    line[l++] = content[i++];
                }
                
                // skip newline
                while (i < batch_size && (content[i] == '\n' || content[i] == '\r')) i++;
                line[l] = '\0';
                if (l == 0) continue;

                bios_putstr("[Batch] run ");
                bios_putstr(line);
                bios_putstr(NEWLINE);

                uint64_t entry = load_task_img_name(line);
                if (entry) { ((void(*)(void))entry)(); }
                else { bios_putstr("[Batch] not found." NEWLINE); break; }
            }
            bios_putstr("[Batch] done." NEWLINE);
            continue;
        }
        // fallback: support previous task_id input
        if (nb_len == 1 && namebuf[0] >= '0' && namebuf[0] <= '9') {
            int tid = namebuf[0] - '0';
            uint64_t entry = load_task_img(tid);
            if (entry) {
                void (*user_entry)(void) = (void (*)(void))entry;
                user_entry();
            } else {
                bios_putstr("[Kernel] Invalid id." NEWLINE);
            }
            bios_putstr(NEWLINE);
            continue;
        }

        // If the program reaches here, there must be an error in user's input
        bios_putstr("Unknown command. " COMMANDS);
    }

    // Infinite while loop, where CPU stays in a low-power state (QAQQQQQQQQQQQ)
    while (1)
    {
        // If you do non-preemptive scheduling, it's used to surrender control
        do_scheduler();

        // If you do preemptive scheduling, they're used to enable CSR_SIE and wfi
        // enable_preempt();
        // asm volatile("wfi");
    }

    return 0;
}
