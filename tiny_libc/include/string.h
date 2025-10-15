#ifndef __INCLUDE_STRING_H
#define __INCLUDE_STRING_H

#define NEWLINE "\n\r"

int atoi(const char *s)
{
    int neg = 0; int x = 0;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') { x = x*10 + (*s - '0'); s++; }
    return neg ? -x : x;
}

void itoa(int v, char *buf)
{
    char tmp[32]; int i = 0; int neg = 0;
    if (v == 0) { buf[0] = '0'; buf[1] = '\0'; return; }
    if (v < 0) { neg = 1; v = -v; }
    while (v > 0) { tmp[i++] = '0' + (v % 10); v /= 10; }
    int p = 0; if (neg) buf[p++] = '-';
    while (i--) buf[p++] = tmp[i];
    buf[p] = '\0';
}

#endif