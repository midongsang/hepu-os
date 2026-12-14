/* dlopen 探针用的共享库：一个函数 + 一个 TLS 变量 + 一个全局变量 */
__thread int m1probe_tls = 7;
int m1probe_calls;

int m1_probe_value(int x)
{
    m1probe_calls++;
    m1probe_tls += x;
    return m1probe_tls;   /* 7 + x */
}
