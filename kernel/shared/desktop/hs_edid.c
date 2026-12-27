/* ============================================================================
 * hs_edid.c —— 引导器 EDID 摘要读取与 DPI 估算（32/64 共用）
 *
 * 原来这两个函数定义在 hpdesk.c 里。S4 收口把旧内核态桌面 hpdesk.c 从
 * 64 位内核构建中退役后，64 位里仍在用它们的两处 ——
 *   - syscall64_full.c 的 SYS_DISPLAY 信息（wmm/hmm/首选模式/DPI）
 *   - desktop64.c 启动时按 EDID 首选尺寸决定初始几何
 * 需要一个不属于任何桌面的中立落点，于是搬到这里，32/64 都只依赖引导器
 * 写入的物理内存摘要，不依赖桌面状态。
 *
 * 摘要布局（M70-5：stage2 vbe_read_edid 写在 0x6200）：
 *   +0 "HEDD" +4 w_mm +6 h_mm +8 pref_w +10 pref_h +12 clk(10kHz) +16 flags
 * ========================================================================== */

#include <stdint.h>

int hs_edid_summary(int *wmm, int *hmm, int *pw, int *ph)
{
    volatile uint32_t *e = (volatile uint32_t *)0x6200;
    if (e[0] != 0x44444548u) return 0;
    uint32_t a = e[1], b = e[2];
    int W = (int)(a & 0xFFFFu), H = (int)((a >> 16) & 0xFFFFu);
    int PW = (int)(b & 0xFFFFu), PH = (int)((b >> 16) & 0xFFFFu);
    if (W < 30 || W > 2000 || H < 30 || H > 2000) return 0;
    if (PW < 640 || PW > 4096 || PH < 480 || PH > 2304) return 0;
    if (wmm) *wmm = W;
    if (hmm) *hmm = H;
    if (pw) *pw = PW;
    if (ph) *ph = PH;
    return 1;
}

int hs_edid_dpi(void)
{
    int wmm, hmm, pw, ph;
    if (!hs_edid_summary(&wmm, &hmm, &pw, &ph)) return 0;
    extern uint32_t math64_isqrt(uint32_t);
    uint32_t px_diag = math64_isqrt((uint32_t)(pw * pw + ph * ph));
    uint32_t mm_diag = math64_isqrt((uint32_t)(wmm * wmm + hmm * hmm));
    if (!mm_diag) return 0;
    return (int)((px_diag * 254u + mm_diag * 5u) / (mm_diag * 10u));
}
