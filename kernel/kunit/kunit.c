/* ============================================================================
 * 赫普OS - 内核单元测试框架
 * ========================================================================== */

#include <stdint.h>
#include "types.h"
#include "kunit.h"
#include "vga.h"
#include "string.h"

#define KUNIT_MAX_SUITES 64

/* 64 位 lib64 没有 32 位 VGA 文本颜色接口；KUnit 仍走串口/文本输出，
 * 只在 32 位构建保留彩色结果。 */
#ifdef HEPU_KERNEL_64
#define KUNIT_SET_COLOR(fg, bg) ((void)0)
#else
#define KUNIT_SET_COLOR(fg, bg) vga_set_color(fg, bg)
#endif

static const kunit_suite_t *suites[KUNIT_MAX_SUITES];
static u32 suite_count = 0;
static u32 suite_overflow_count = 0;
static kunit_stats_t global_stats;
static int kunit_initialized = 0;

void kunit_init(void)
{
    memset(&global_stats, 0, sizeof(global_stats));
    suite_count = 0;
    suite_overflow_count = 0;
    kunit_initialized = 1;
    vga_puts("[KUNIT] unit test framework init \n");
    kunit_register_suite(&kunit_string_suite);
    kunit_register_suite(&kunit_math_suite);
    kunit_register_suite(&kunit_bitops_suite);
}

void kunit_register_suite(const kunit_suite_t *suite)
{
    if (!kunit_initialized || !suite) return;
    if (suite_count >= KUNIT_MAX_SUITES) {
        /* P2-7: 曾经静默 return 丢弃套件，测试数悄悄缩水却仍报 PASS。
         * 现在明确记账 + 双路日志，kunit_run_all() 直接判失败。 */
        suite_overflow_count++;
        vga_printf("[KUNIT] FATAL: suite table full (%u), suite '%s' dropped\n",
                   (unsigned)KUNIT_MAX_SUITES, suite->name ? suite->name : "?");
        extern void serial_puts(uint16_t, const char *);
        serial_puts(0x3F8, "[KUNIT] FATAL: suite table full (");
        serial_puts(0x3F8, suite->name ? suite->name : "?");
        serial_puts(0x3F8, ") dropped\n");
        return;
    }
    suites[suite_count++] = suite;
    vga_printf("[KUNIT] registered suite: %s(%u test)\n",
               suite->name, suite->test_count);
}

int kunit_run_suite(const kunit_suite_t *suite)
{
    if (!suite) return -1;
    u32 passed = 0, failed = 0, skipped = 0;
    vga_printf("\n=== test suite: %s ===\n", suite->name);
    extern void serial_puts(uint16_t, const char *);
    extern void serial_puthex(uint16_t, uint32_t);
    serial_puts(0x3F8, "[KUNIT] suite: ");
    serial_puts(0x3F8, suite->name);
    serial_puts(0x3F8, " (");
    serial_puthex(0x3F8, suite->test_count);
    serial_puts(0x3F8, " tests)\n");

    for (u32 i = 0; i < suite->test_count; i++) {
        const kunit_test_t *test = &suite->tests[i];
        vga_printf("  [%u/%u] %s ... ", i + 1, suite->test_count, test->name);
        kunit_result_t result = test->func();
        switch (result) {
            case KUNIT_PASS:
                KUNIT_SET_COLOR(VGA_COLOR_GREEN, VGA_COLOR_BLACK);
                vga_puts("PASS\n"); passed++; break;
            case KUNIT_FAIL:
                KUNIT_SET_COLOR(VGA_COLOR_RED, VGA_COLOR_BLACK);
                vga_puts("FAIL\n"); failed++;
                serial_puts(0x3F8, "[KUNIT-FAIL] ");
                serial_puts(0x3F8, suite->name);
                serial_puts(0x3F8, "/");
                serial_puts(0x3F8, test->name);
                serial_puts(0x3F8, "\n");
                break;
            case KUNIT_SKIP:
                KUNIT_SET_COLOR(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
                vga_puts("SKIP\n"); skipped++; break;
        }
        KUNIT_SET_COLOR(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    }
    vga_printf(" result: %u passed, %u failed, %u skipped \n", passed, failed, skipped);
    serial_puts(0x3F8, "[KUNIT] result: ");
    serial_puthex(0x3F8, passed);
    serial_puts(0x3F8, " passed, ");
    serial_puthex(0x3F8, failed);
    serial_puts(0x3F8, " failed, ");
    serial_puthex(0x3F8, skipped);
    serial_puts(0x3F8, " skipped\n");
    if (failed > 0) {
        serial_puts(0x3F8, "[KUNIT-FAIL-SUITE] ");
        serial_puts(0x3F8, suite->name);
        serial_puts(0x3F8, " failed=");
        serial_puthex(0x3F8, failed);
        serial_puts(0x3F8, "\n");
    }
    global_stats.total += suite->test_count;
    global_stats.passed += passed;
    global_stats.failed += failed;
    global_stats.skipped += skipped;
    return failed;
}

int kunit_run_all(void)
{
    extern void serial_puts(uint16_t, const char *);
    extern void serial_puthex(uint16_t, uint32_t);
    if (!kunit_initialized) {
        serial_puts(0x3F8, "[KTEST] NOT initialized -> -1\n");
        return -1;
    }
    if (suite_overflow_count > 0) {
        serial_puts(0x3F8, "[KTEST] FATAL: suite table overflowed, refusing PASS\n");
        vga_printf("[KUNIT] FATAL: %u suite(s) dropped; test run marked failed\n",
                   suite_overflow_count);
        return -1;
    }
    vga_puts("\n=== Hepu OS kernel unit tests ===\n");
    u32 total_failed = 0;
    for (u32 i = 0; i < suite_count; i++) {
        int r;
        if (!suites[i]) {
            serial_puts(0x3F8, "[KTEST] suite[");
            serial_puthex(0x3F8, i);
            serial_puts(0x3F8, "] is NULL\n");
            total_failed += 1;
            continue;
        }
        vga_printf(">>> running suite[%u] %s\n", i, suites[i]->name);
        r = kunit_run_suite(suites[i]);
        if (r != 0) {
            serial_puts(0x3F8, "[KTEST] suite[");
            serial_puthex(0x3F8, i);
            serial_puts(0x3F8, "] ");
            serial_puts(0x3F8, suites[i]->name);
            serial_puts(0x3F8, " returned 0x");
            serial_puthex(0x3F8, (uint32_t)r);
            serial_puts(0x3F8, "\n");
        }
        total_failed += (u32)r;
    }
    kunit_print_report();
    return total_failed;
}

void kunit_get_stats(kunit_stats_t *stats)
{
    if (stats) *stats = global_stats;
}

void kunit_print_report(void)
{
    vga_printf("\n=== test report ===\n");
    vga_printf(" total: %u passed: %u failed: %u skipped: %u\n",
               global_stats.total, global_stats.passed,
               global_stats.failed, global_stats.skipped);
    vga_printf(" pass rate: %u%%\n",
               global_stats.total ?
               (global_stats.passed * 100 / global_stats.total) : 0);
    if (global_stats.failed == 0) {
        KUNIT_SET_COLOR(VGA_COLOR_GREEN, VGA_COLOR_BLACK);
        vga_puts(" all tests passed !\n");
    } else {
        KUNIT_SET_COLOR(VGA_COLOR_RED, VGA_COLOR_BLACK);
        vga_printf(" has %u test failed !\n", global_stats.failed);
    }
    KUNIT_SET_COLOR(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
}
