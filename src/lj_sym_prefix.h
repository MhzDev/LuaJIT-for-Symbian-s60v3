/* Force-included prefix for compiling LuaJIT against the S60v3 SDK.
** Mirrors symbian/sym_prefix.h but stays harmless when preprocessing
** generated .S assembly (GCC defines __ASSEMBLER__ there).
*/
#ifndef LJ_SYM_PREFIX_H
#define LJ_SYM_PREFIX_H

#ifndef __ASSEMBLER__
#define __declspec(x)
#ifdef __cplusplus
#include <gcce/gcce.h>
#endif
#include <stddef.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif
int snprintf(char *str, size_t size, const char *fmt, ...);
int vsnprintf(char *str, size_t size, const char *fmt, va_list ap);
int remove(const char *path);
int rename(const char *oldpath, const char *newpath);
char *strdup(const char *s);
unsigned long long strtoull(const char *nptr, char **endptr, int base);
#ifdef __cplusplus
}
#endif
#endif /* !__ASSEMBLER__ */

#endif /* LJ_SYM_PREFIX_H */
