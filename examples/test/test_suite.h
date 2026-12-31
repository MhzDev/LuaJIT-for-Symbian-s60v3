#ifndef LUAJIT_TEST_SUITE_H
#define LUAJIT_TEST_SUITE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    LJTEST_FAIL  = 0,
    LJTEST_PASS  = 1,
    LJTEST_INFO  = 2,
    LJTEST_BENCH = 3
};

/* Host callbacks provided by main.cpp */
unsigned int ljtest_now_ms(void);
unsigned int ljtest_now_us(void);
void ljtest_sys_info(char *buf, size_t sz);
const char *ljtest_log_dir(void);
const char *ljtest_data_dir(void);
int ljtest_symbian_err(void);
int ljtest_free_ram_kb(void);

/* Runner API */
int ljtest_count(void);
const char *ljtest_name(int idx);
int ljtest_run_one(int idx, char *detail, size_t detail_sz, int *elapsed_ms);

#ifdef __cplusplus
}
#endif

#endif /* LUAJIT_TEST_SUITE_H */
