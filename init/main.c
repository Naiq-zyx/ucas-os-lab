#include <common.h>
#include <asm.h>
#include <os/kernel.h>
#include <os/task.h>
#include <os/string.h>
#include <os/loader.h>
#include <type.h>

#define VERSION_BUF 50
#define NEWLINE "\n\r"

int version = 2; // version must between 0 and 9
char buf[VERSION_BUF];

// Task info array
task_info_t tasks[TASK_MAXNUM];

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
}

static void init_task_info(void)
{
    // TODO: [p1-task4] Init 'tasks' array via reading app-info sector
    // NOTE: You need to get some related arguments from bootblock first
    const unsigned long BOOTBLOCK_BASE = 0x50200000;
    const unsigned long TASK_NUM_LOC = BOOTBLOCK_BASE + 0x1fe - 4;
    const unsigned long TASK_INFO_ADDR_LOC = BOOTBLOCK_BASE + 0x1fe - 12;

    short tasknum = *(volatile short *)TASK_NUM_LOC;
    unsigned long taskinfo_offset = *(volatile unsigned long *)TASK_INFO_ADDR_LOC;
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

    for (int i = 0; i < tasknum; i++) {
        bios_putstr(tasks[i].name);
        bios_putstr(NEWLINE);
    }

}

/************************************************************/
/* Do not touch this comment. Reserved for future projects. */
/************************************************************/

int main(void)
{
    // Check whether .bss section is set to zero
    int check = bss_check();

    // Init jump table provided by kernel and bios(ΦωΦ)
    init_jmptab();

    // Init task information (〃'▽'〃)
    init_task_info();

    // Output 'Hello OS!', bss check result and OS version
    char output_str[] = "bss check: _ version: _" NEWLINE;
    char output_val[2] = {0};
    int i, output_val_pos = 0;

    output_val[0] = check ? 't' : 'f';
    output_val[1] = version + '0';
    for (i = 0; i < sizeof(output_str); ++i)
    {
        buf[i] = output_str[i];
        if (buf[i] == '_')
        {
            buf[i] = output_val[output_val_pos++];
        }
    }

    bios_putstr("Hello OS!" NEWLINE);
    bios_putstr(buf);

    long ch;
    bios_putstr("Enter task id to run (0-9), q to quit:" NEWLINE);
    while (1) {
        while ((ch = bios_getchar()) == -1) ;
        if (ch == 'q') {
            bios_putstr("Quit." NEWLINE);
            break;
        }
        if (ch == '\r' || ch == '\n') continue;
        if (ch >= '0' && ch <= '9') {
            int tid = ch - '0';
            bios_putstr(NEWLINE "[Kernel] Starting loader for task ");
            bios_putchar(ch);
            bios_putstr(" ..." NEWLINE);
            uint64_t entry = load_task_img(tid);
            if (entry) {
                void (*user_entry)(void) = (void (*)(void))entry;
                user_entry();
                bios_putstr(NEWLINE "[Kernel] Task returned." NEWLINE);
            } else {
                bios_putstr("[Kernel] Error: Invalid task id or load failed." NEWLINE);
            }
            bios_putstr("Enter task id to run (0-9), q to quit:" NEWLINE);
        } else {
            bios_putstr("[Kernel] Unknown input." NEWLINE);
        }
    }

    // Infinite while loop, where CPU stays in a low-power state (QAQQQQQQQQQQQ)
    while (1)
    {
        asm volatile("wfi");
    }

    return 0;
}
