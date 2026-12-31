#ifndef _STDARG_E_H
#define _STDARG_E_H

typedef __builtin_va_list __e32_va_list;

#ifndef va_start
#define va_start(ap, param) __builtin_va_start(ap, param)
#endif
#ifndef va_arg
#define va_arg(ap, type)    __builtin_va_arg(ap, type)
#endif
#ifndef va_end
#define va_end(ap)          __builtin_va_end(ap)
#endif
#ifndef va_copy
#define va_copy(dst, src)   __builtin_va_copy(dst, src)
#endif

#endif
