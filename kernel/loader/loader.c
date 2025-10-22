#include <os/task.h>
#include <os/string.h>
#include <os/kernel.h>
#include <os/ioimage.h>
#include <type.h>

#define NEWLINE "\n\r"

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

    img_read_bytes((void *)entry, (uint32_t)offset, (uint32_t)size);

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