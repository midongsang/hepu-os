/* ============================================================================
 * HepuOS 64 位 KUnit - socket loopback 套件
 *
 * 只测内核对象生命周期，不传用户指针：socket64 的 bind/send/recv 走
 * copy_from_user/copy_to_user，内核 KUnit 栈地址不是合法用户地址，放在单元
 * 测试里会稳定 EFAULT。用户态语义由 /bin/socket_test64.elf 覆盖。
 * ========================================================================== */

#include <stdint.h>
#include "kunit.h"
#include "socket64.h"
#include "vga.h"

static kunit_result_t test_socket_create_close(void)
{
    int before = socket64_get_count();
    int fd = socket64_socket(2 /* AF_INET */, 1 /* SOCK_STREAM */, 0);
    KUNIT_ASSERT(fd >= 200, "socket fd range");
    KUNIT_ASSERT_EQ(socket64_get_count(), before + 1, "socket count +1");
    KUNIT_ASSERT_EQ(socket64_close(fd), 0, "socket close");
    KUNIT_ASSERT_EQ(socket64_get_count(), before, "socket count restore");
    return KUNIT_PASS;
}

static kunit_result_t test_socket_invalid(void)
{
    KUNIT_ASSERT(socket64_socket(0xff, 0xff, 0xff) < 0,
                 "invalid domain/type rejected");
    KUNIT_ASSERT(socket64_socket(2, 1, 0xff) < 0,
                 "invalid protocol rejected");
    KUNIT_ASSERT(socket64_close(-1) < 0, "close invalid fd");
    KUNIT_ASSERT(socket64_shutdown(-1, 2) < 0, "shutdown invalid fd");
    return KUNIT_PASS;
}

static kunit_result_t test_socket_bad_args(void)
{
    int fd = socket64_socket(2, 1, 0);
    KUNIT_ASSERT(fd >= 0, "socket create");
    /* P0-4: Linux 语义：空用户指针是 EFAULT，不是 EINVAL */
    KUNIT_ASSERT_EQ(socket64_bind(fd, 0, 0), -14 /* EFAULT */,
                    "bind NULL rejected");
    KUNIT_ASSERT_EQ(socket64_getsockname(fd, 0, 0), -14,
                    "getsockname NULL rejected");
    KUNIT_ASSERT_EQ(socket64_close(fd), 0, "cleanup");
    return KUNIT_PASS;
}

static const kunit_test_t socket64_tests[] = {
    {" socket create/close ", test_socket_create_close, "socket"},
    {" socket invalid ", test_socket_invalid, "socket"},
    {" socket bad args ", test_socket_bad_args, "socket"},
};

static const kunit_suite_t kunit_socket64_suite = {
    " socket ", socket64_tests, 3
};

void kunit_net64_register(void)
{
    kunit_register_suite(&kunit_socket64_suite);
    vga_puts("[KUNIT64] socket suite registered (3 cases)\n");
}
