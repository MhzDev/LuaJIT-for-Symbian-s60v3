#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern int lj_test_snprintf(char *str, size_t size, const char *fmt, ...);
extern int lj_test_vsnprintf(char *str, size_t size, const char *fmt, va_list ap);

static int wrap_vsnprintf(char *buf, size_t sz, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = lj_test_vsnprintf(buf, sz, fmt, ap);
    va_end(ap);
    return n;
}

static void check_fmt(const char *expected, const char *fmt, ...) {
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    int n = lj_test_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n != (int)strlen(expected) || strcmp(buf, expected) != 0) {
        fprintf(stderr, "FAIL fmt='%s': got '%s' (n=%d), expected '%s'\n", fmt, buf, n, expected);
        assert(0);
    }
}

int main(void) {
    char buf[16];
    int n;

    /* Truncation and NULL buffer sizing */
    n = lj_test_snprintf(buf, 8, "0123456789ABCDEF");
    assert(n == 16 && buf[7] == '\0' && strcmp(buf, "0123456") == 0);
    n = lj_test_snprintf(NULL, 0, "hello %d", 123);
    assert(n == 9);
    n = wrap_vsnprintf(buf, sizeof(buf), "%s=%d", "x", 7);
    assert(n == 3 && strcmp(buf, "x=7") == 0);

    /* Float padding & sign */
    check_fmt("00003.50", "%08.2f", 3.5);
    check_fmt("-0003.50", "%08.2f", -3.5);
    check_fmt("+0003.50", "%+08.2f", 3.5);
    check_fmt("3.50    ", "%-8.2f", 3.5);

    /* %F uppercase on Inf / NaN (sign bit of 0.0/0.0 varies across platforms) */
    double inf = 1.0 / 0.0;
    double nanv = 0.0 / 0.0;
    check_fmt("INF", "%F", inf);
    check_fmt("-INF", "%F", -inf);
    char nanbuf[32];
    n = lj_test_snprintf(nanbuf, sizeof(nanbuf), "%F", nanv);
    assert((n == 3 && strcmp(nanbuf, "NAN") == 0) ||
           (n == 4 && strcmp(nanbuf, "-NAN") == 0));
    check_fmt("     INF", "%08.2F", inf);

    /* Huge float fallback to %e without overflow */
    char big[128];
    n = lj_test_snprintf(big, sizeof(big), "%.6f", 1e308);
    assert(n > 0 && n < 64 && strchr(big, 'e') != NULL);

    /* %Lf */
    check_fmt("12.25", "%.2Lf", (long double)12.25);

    /* Integers, sizes, hex, pointer, precision string */
    check_fmt("-9223372036854775808", "%lld", (long long)INT64_MIN);
    check_fmt("18446744073709551615", "%llu", (unsigned long long)UINT64_MAX);
    check_fmt("1a2b", "%zx", (size_t)0x1a2b);
    check_fmt("0xdead", "%#x", 0xdead);
    check_fmt("he", "%.2s", "hello");
    n = lj_test_snprintf(big, sizeof(big), "%p", (void *)0x1234);
    assert(n > 0 && strstr(big, "1234") != NULL);

    printf("test_compat_host: ALL PASSED\n");
    return 0;
}
