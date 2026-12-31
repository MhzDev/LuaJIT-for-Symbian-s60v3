#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef ULLONG_MAX
#define ULLONG_MAX (~0ULL)
#endif

/* Standalone weak C99 compat shims for Symbian estlib (C89).
 * Allows embedding libluajit.a in any Symbian app without external shims,
 * while letting host apps override them with strong definitions cleanly. */

typedef struct {
    char *dst;
    size_t cap;   /* usable bytes excluding trailing '\0' */
    size_t len;   /* total bytes that would have been written */
} LjFmtOut;

static void lj_fo_putc(LjFmtOut *o, char c) {
    if (o->dst && o->len < o->cap) {
        o->dst[o->len] = c;
    }
    o->len++;
}

static void lj_fo_putn(LjFmtOut *o, const char *s, size_t n) {
    if (o->dst && o->len < o->cap) {
        size_t avail = o->cap - o->len;
        size_t copy = n < avail ? n : avail;
        memcpy(o->dst + o->len, s, copy);
    }
    o->len += n;
}

static void lj_fo_pad(LjFmtOut *o, char ch, int count) {
    while (count-- > 0) lj_fo_putc(o, ch);
}

static void lj_fo_emit_padded(LjFmtOut *o, const char *prefix, size_t plen,
                              const char *digits, size_t dlen,
                              int width, int zero_pad, int left_align, int prec_zeros) {
    size_t content_len = plen + (size_t)prec_zeros + dlen;
    int pad = (width > (int)content_len) ? (width - (int)content_len) : 0;
    if (!left_align && !zero_pad) lj_fo_pad(o, ' ', pad);
    if (plen > 0) lj_fo_putn(o, prefix, plen);
    if (!left_align && zero_pad) lj_fo_pad(o, '0', pad);
    if (prec_zeros > 0) lj_fo_pad(o, '0', prec_zeros);
    if (dlen > 0) lj_fo_putn(o, digits, dlen);
    if (left_align) lj_fo_pad(o, ' ', pad);
}

static int lj_fmt_uint64(char *buf, unsigned long long v, unsigned base, int upper) {
    static const char lo[] = "0123456789abcdef";
    static const char hi[] = "0123456789ABCDEF";
    const char *tab = upper ? hi : lo;
    char tmp[24];
    int n = 0;
    if (v == 0) {
        buf[0] = '0';
        return 1;
    }
    while (v != 0) {
        tmp[n++] = tab[v % base];
        v /= base;
    }
    for (int i = 0; i < n; i++) buf[i] = tmp[n - 1 - i];
    return n;
}

__attribute__((weak))
int vsnprintf(char *str, size_t size, const char *fmt, va_list ap) {
    LjFmtOut o;
    o.dst = (str && size > 0) ? str : NULL;
    o.cap = (size > 0) ? (size - 1) : 0;
    o.len = 0;

    if (!fmt) {
        if (o.dst) o.dst[0] = '\0';
        return 0;
    }

    const char *p = fmt;
    while (*p) {
        if (*p != '%') {
            const char *start = p;
            while (*p && *p != '%') p++;
            lj_fo_putn(&o, start, (size_t)(p - start));
            continue;
        }
        p++; /* skip '%' */
        if (*p == '%') {
            lj_fo_putc(&o, '%');
            p++;
            continue;
        }

        int flag_left = 0, flag_plus = 0, flag_space = 0, flag_alt = 0, flag_zero = 0;
        for (;;) {
            if (*p == '-') flag_left = 1;
            else if (*p == '+') flag_plus = 1;
            else if (*p == ' ') flag_space = 1;
            else if (*p == '#') flag_alt = 1;
            else if (*p == '0') flag_zero = 1;
            else break;
            p++;
        }

        int width = 0;
        if (*p == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                flag_left = 1;
                width = -width;
            }
            p++;
        } else {
            while (*p >= '0' && *p <= '9') {
                if (width < 1000000) width = width * 10 + (*p - '0');
                p++;
            }
        }

        int has_prec = 0;
        int prec = 0;
        if (*p == '.') {
            has_prec = 1;
            p++;
            if (*p == '*') {
                prec = va_arg(ap, int);
                if (prec < 0) {
                    has_prec = 0;
                    prec = 0;
                }
                p++;
            } else {
                while (*p >= '0' && *p <= '9') {
                    if (prec < 1000000) prec = prec * 10 + (*p - '0');
                    p++;
                }
            }
        }

        int len_mod = 0;
        if (*p == 'h') {
            p++;
            if (*p == 'h') { len_mod = -2; p++; }
            else len_mod = -1;
        } else if (*p == 'l') {
            p++;
            if (*p == 'l') { len_mod = 2; p++; }
            else len_mod = 1;
        } else if (*p == 'z') {
            len_mod = 3;
            p++;
        } else if (*p == 'L') {
            len_mod = 4;
            p++;
        }

        char spec = *p;
        if (!spec) break;
        p++;

        if (spec == 'c') {
            char ch = (char)va_arg(ap, int);
            int pad = (width > 1) ? (width - 1) : 0;
            if (!flag_left) lj_fo_pad(&o, ' ', pad);
            lj_fo_putc(&o, ch);
            if (flag_left) lj_fo_pad(&o, ' ', pad);
        } else if (spec == 's') {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t slen = 0;
            if (has_prec) {
                while (slen < (size_t)prec && s[slen]) slen++;
            } else {
                slen = strlen(s);
            }
            int pad = (width > (int)slen) ? (width - (int)slen) : 0;
            if (!flag_left) lj_fo_pad(&o, ' ', pad);
            lj_fo_putn(&o, s, slen);
            if (flag_left) lj_fo_pad(&o, ' ', pad);
        } else if (spec == 'd' || spec == 'i') {
            long long val;
            if (len_mod == 2) val = va_arg(ap, long long);
            else if (len_mod == 1) val = va_arg(ap, long);
            else if (len_mod == 3) val = (long long)(ptrdiff_t)va_arg(ap, size_t);
            else if (len_mod == -1) val = (short)va_arg(ap, int);
            else if (len_mod == -2) val = (signed char)va_arg(ap, int);
            else val = va_arg(ap, int);

            char prefix[2];
            size_t plen = 0;
            unsigned long long mag;
            if (val < 0) {
                prefix[plen++] = '-';
                mag = 0ULL - (unsigned long long)val;
            } else {
                if (flag_plus) prefix[plen++] = '+';
                else if (flag_space) prefix[plen++] = ' ';
                mag = (unsigned long long)val;
            }

            char digits[24];
            int dlen = (has_prec && prec == 0 && mag == 0) ? 0 : lj_fmt_uint64(digits, mag, 10, 0);
            int pzeros = (has_prec && prec > dlen) ? (prec - dlen) : 0;
            int zpad = (flag_zero && !flag_left && !has_prec) ? 1 : 0;
            lj_fo_emit_padded(&o, prefix, plen, digits, (size_t)dlen, width, zpad, flag_left, pzeros);
        } else if (spec == 'u' || spec == 'o' || spec == 'x' || spec == 'X' || spec == 'p') {
            unsigned long long val;
            int upper = (spec == 'X');
            unsigned base = (spec == 'o') ? 8u : ((spec == 'u') ? 10u : 16u);
            if (spec == 'p') {
                val = (unsigned long long)(uintptr_t)va_arg(ap, void *);
                flag_alt = 1;
            } else if (len_mod == 2) val = va_arg(ap, unsigned long long);
            else if (len_mod == 1) val = va_arg(ap, unsigned long);
            else if (len_mod == 3) val = va_arg(ap, size_t);
            else if (len_mod == -1) val = (unsigned short)va_arg(ap, unsigned int);
            else if (len_mod == -2) val = (unsigned char)va_arg(ap, unsigned int);
            else val = va_arg(ap, unsigned int);

            char prefix[2];
            size_t plen = 0;
            if (flag_alt && (spec == 'p' || val != 0)) {
                if (base == 16u) {
                    prefix[plen++] = '0';
                    prefix[plen++] = upper ? 'X' : 'x';
                } else if (base == 8u) {
                    prefix[plen++] = '0';
                }
            }

            char digits[24];
            int dlen = (has_prec && prec == 0 && val == 0) ? 0 : lj_fmt_uint64(digits, val, base, upper);
            int pzeros = (has_prec && prec > dlen) ? (prec - dlen) : 0;
            if (flag_alt && base == 8u && val == 0 && pzeros == 0 && dlen == 0) {
                digits[0] = '0';
                dlen = 1;
            }
            int zpad = (flag_zero && !flag_left && !has_prec) ? 1 : 0;
            lj_fo_emit_padded(&o, prefix, plen, digits, (size_t)dlen, width, zpad, flag_left, pzeros);
        } else if (spec == 'f' || spec == 'F' || spec == 'e' || spec == 'E' || spec == 'g' || spec == 'G') {
            double val = (len_mod == 4) ? (double)va_arg(ap, long double) : va_arg(ap, double);
            double aval = (val < 0.0) ? -val : val;
            char out_spec = (spec == 'F') ? 'f' : spec;
            if ((out_spec == 'f') && aval >= 1e60 && aval <= 1.7976931348623157e308) {
                out_spec = (spec == 'F') ? 'E' : 'e';
            }
            char fspec[32];
            int k = 0;
            fspec[k++] = '%';
            if (flag_left) fspec[k++] = '-';
            if (flag_plus) fspec[k++] = '+';
            if (flag_space) fspec[k++] = ' ';
            if (flag_alt) fspec[k++] = '#';
            if (has_prec) {
                int cp = prec > 16 ? 16 : prec;
                k += sprintf(fspec + k, ".%d", cp);
            }
            fspec[k++] = out_spec;
            fspec[k] = '\0';

            char scratch[128];
            int n = sprintf(scratch, fspec, val);
            if (n < 0) n = 0;
            if (n > (int)sizeof(scratch) - 1) n = (int)sizeof(scratch) - 1;
            if (spec == 'F') {
                for (int i = 0; i < n; i++) {
                    if (scratch[i] >= 'a' && scratch[i] <= 'z') {
                        scratch[i] = (char)(scratch[i] - ('a' - 'A'));
                    }
                }
            }
            int pad = (width > n) ? (width - n) : 0;
            int is_finite = 1;
            for (int i = 0; i < n; i++) {
                char ch = scratch[i];
                if (ch == 'i' || ch == 'I' || ch == 'n' || ch == 'N') {
                    is_finite = 0;
                    break;
                }
            }
            if (flag_zero && !flag_left && is_finite) {
                int start = 0;
                if (n > 0 && (scratch[0] == '-' || scratch[0] == '+' || scratch[0] == ' ')) {
                    lj_fo_putc(&o, scratch[0]);
                    start = 1;
                }
                lj_fo_pad(&o, '0', pad);
                lj_fo_putn(&o, scratch + start, (size_t)(n - start));
            } else {
                if (!flag_left) lj_fo_pad(&o, ' ', pad);
                lj_fo_putn(&o, scratch, (size_t)n);
                if (flag_left) lj_fo_pad(&o, ' ', pad);
            }
        } else {
            lj_fo_putc(&o, '%');
            lj_fo_putc(&o, spec);
        }
    }

    if (o.dst) {
        size_t end = (o.len < o.cap) ? o.len : o.cap;
        o.dst[end] = '\0';
    }
    return (int)o.len;
}

__attribute__((weak))
int snprintf(char *str, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(str, size, fmt, ap);
    va_end(ap);
    return n;
}

#undef remove
__attribute__((weak))
int remove(const char *path) {
    return unlink(path);
}

__attribute__((weak))
char *strdup(const char *s) {
    size_t len = strlen(s) + 1;
    char *p = (char *)malloc(len);
    if (p) memcpy(p, s, len);
    return p;
}

/* S60v3 estlib has no strtoull(); LuaJIT's tonumber uses it for base != 10. */
__attribute__((weak))
unsigned long long strtoull(const char *nptr, char **endptr, int base) {
    const char *s = nptr;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '\f' || *s == '\v') s++;
    int neg = 0;
    if (*s == '+' || *s == '-') { neg = (*s == '-'); s++; }
    int hexpref = 0;
    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; hexpref = 1; }
        else if (s[0] == '0') { base = 8; }
        else base = 10;
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        hexpref = 1;
    }
    if (base < 2 || base > 36) {
        if (endptr) *endptr = (char *)nptr;
        return 0;
    }
    const char *p = hexpref ? s + 2 : s;
    unsigned long long v = 0;
    int any = 0;
    int overflow = 0;
    for (;; p++) {
        char c = *p;
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'Z') d = c - 'A' + 10;
        else break;
        if (d >= base) break;
        if (v > (ULLONG_MAX - (unsigned long long)d) / (unsigned long long)base) {
            v = ULLONG_MAX;
            overflow = 1;
        } else {
            v = v * (unsigned long long)base + (unsigned long long)d;
        }
        any = 1;
    }
    if (!any && hexpref) {
        v = 0;
        any = 1;
        p = s + 1;
    }
    if (overflow) errno = ERANGE;
    if (endptr) *endptr = (char *)(any ? p : nptr);
    return overflow ? ULLONG_MAX : (neg ? (0ULL - v) : v);
}
