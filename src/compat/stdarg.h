#ifndef _STDARG_H
#define _STDARG_H

#include <stdarg_e.h>

#ifndef __GNUC_VA_LIST
#define __GNUC_VA_LIST
typedef __builtin_va_list __gnuc_va_list;
#endif

typedef __builtin_va_list va_list;

#endif
