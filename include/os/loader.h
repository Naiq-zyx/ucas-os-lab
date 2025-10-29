#ifndef __INCLUDE_LOADER_H__
#define __INCLUDE_LOADER_H__

#include <type.h>

ptr_t load_task_img(int taskid);
ptr_t load_task_img_name(const char *taskname);

#endif