#include <os/task.h>
#include <os/string.h>
#include <os/kernel.h>
#include <type.h>

#define NEWLINE "\n\r"

// Temporary sector buffer for unaligned image reads
static uint8_t sd_tmpbuf[SECTOR_SIZE];

static void read_image_bytes(void *dst, uint32_t img_offset, uint32_t size)
{
    if (size == 0) return;
    uint8_t *pdst = (uint8_t *)dst;
    uint32_t cur_off = img_offset;

    uint32_t cur_sector = cur_off / SECTOR_SIZE;
    uint32_t first_remain = cur_off % SECTOR_SIZE;

    // Beginning sector (incomplete)
    if (first_remain) {
        bios_sd_read((unsigned long)sd_tmpbuf, 1, cur_sector);
        uint32_t read_size = SECTOR_SIZE - first_remain;
        if (read_size > size) read_size = size;
        memcpy(pdst, sd_tmpbuf + first_remain, read_size);
        pdst += read_size;
        cur_off += read_size;
        size -= read_size;
        cur_sector++;
    }

    // Middle full sectors
    uint32_t full_sectors = size / SECTOR_SIZE;
    if (full_sectors) {
        bios_sd_read((unsigned long)pdst, full_sectors, cur_sector);
        uint32_t read_size = full_sectors * SECTOR_SIZE;
        pdst += read_size;
        cur_off += read_size;
        size -= read_size;
        cur_sector += full_sectors;
    }

    // Trailing sector (incomplete)
    if (size) {
        bios_sd_read((unsigned long)sd_tmpbuf, 1, cur_sector);
        memcpy(pdst, sd_tmpbuf, size);
    }
}

uint64_t load_task_img(int taskid)
{
    /**
     * TODO:
     * 1. [p1-task3] load task from image via task id, and return its entrypoint
     * 2. [p1-task4] load task via task name, thus the arg should be 'char *taskname'
     */

    if (taskid < 0 || taskid >= TASK_MAXNUM) {
        bios_putstr("[loader] Error: invalid task id" NEWLINE);
        return 0;
    }
    task_info_t *ti = &tasks[taskid];
    if (ti->size == 0) {
        bios_putstr("[loader] Error: empty task slot" NEWLINE);
        return 0;
    }

    bios_putstr("[loader] Loading task ");
    bios_putstr(ti->name);
    bios_putstr(" ... ");

    unsigned long offset = ti->offset;       // byte offset inside image
    unsigned long size   = ti->size;         // size in bytes
    unsigned long entry  = ti->entry_point;  // entry point (load/link address)

    read_image_bytes((void *)entry, (uint32_t)offset, (uint32_t)size);

    bios_putstr("success" NEWLINE);
    return entry;
}

uint64_t load_task_img_name(const char *taskname)
{
    if (!taskname) return 0;
    int taskid = -1;
    for (int i = 0; i < TASK_MAXNUM; ++i) {
        if (tasks[i].size == 0)
            continue;
        if (strcmp(tasks[i].name, taskname) == 0) {
            taskid = i; break;
        }
    }
    if (taskid < 0) {
        bios_putstr("[loader] Error: task not found by name" NEWLINE);
        return 0;
    }
    return load_task_img(taskid);
}