#pragma once

#include <rex/types.h>

#define REX_MAX_BENCH_RESULTS 12

typedef struct rex_bench_result {
    const char *name;
    uint64_t    total_ticks;
    uint64_t    ops;
    uint64_t    ticks_x100; /* fixed-point ticks/op * 100 */
} rex_bench_result_t;

/* Returns 0 if all self-tests pass, non-zero otherwise. */
int    rex_run_selftests_and_benchmarks(void);
void   rex_run_benchmarks_only(void);
size_t rex_get_bench_results(const rex_bench_result_t **out_arr);
