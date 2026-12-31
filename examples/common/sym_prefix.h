#ifndef SYM_PREFIX_H
#define SYM_PREFIX_H
#define __declspec(x)
#ifdef __cplusplus
#include <gcce/gcce.h>
#include <stddef.h>
#include <stdarg.h>
extern "C" {
int snprintf(char *str, size_t size, const char *fmt, ...);
int vsnprintf(char *str, size_t size, const char *fmt, va_list ap);
}
#else
#include <stddef.h>
#include <stdarg.h>
int snprintf(char *str, size_t size, const char *fmt, ...);
int vsnprintf(char *str, size_t size, const char *fmt, va_list ap);
int remove(const char *path);
int rename(const char *oldpath, const char *newpath);
char *strdup(const char *s);
#endif
#endif
