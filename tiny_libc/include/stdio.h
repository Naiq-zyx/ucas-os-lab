#ifndef INCLUDE_STDIO_H_
#define INCLUDE_STDIO_H_

#include <stdarg.h>
#include <stdint.h>

int printf(const char *fmt, ...);
int vprintf(const char *fmt, va_list va);
char *gets(char *buf, size_t n);

#endif
