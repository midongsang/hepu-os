/* M2-04b：控制台键盘映射表（KDGKBENT / KDSKBENT 的真实后端）。
 *
 * 背景：SDL 1.2 fbcon 在 FB_OpenKeyboard 里逐个 scancode 调 KDGKBENT，
 * 把内核的 "键盘码" 抄进 vga_keymap[table][]，再用它算 SDLK_* 和 unicode。
 * 早先 ioctl 垫片对 KDGKBENT 只回 0 不填数据，SDL 拿到的 kb_value 是栈上
 * 垃圾 -> 每个键的 keysym.sym 都是 0，游戏里等于所有键都没名字。
 *
 * 这里给一份标准 US 布局（scancode set 1 的 0..127），table 0 为无修饰、
 * 1 为 Shift。数值就是 Linux 控制台键盘码 K(type,value)，与
 * <linux/keyboard.h> 一致：KT_LATIN=0、KT_FN=1、KT_SPEC=2、KT_SHIFT=7、
 * KT_CUR=6。没定义的键填 K_HOLE(0)，SDL 会跳过。
 *
 * 不做的事：不改键盘驱动怎么收字节，也不替用户态翻译键；这张表就是
 * Linux 控制台本来就该有、之前我们缺的那份数据。
 */
#include <stdint.h>

#define K(t, v)      (((uint16_t)(t) << 8) | (uint16_t)(v))
#define KT_LATIN     0
#define KT_FN        1
#define KT_SPEC      2
#define KT_PAD       3
#define KT_CUR       6
#define KT_SHIFT     7

#define K_HOLE       K(KT_SPEC, 0)
#define K_ENTER      K(KT_SPEC, 1)
#define K_CAPS       K(KT_SPEC, 7)
#define K_NUM        K(KT_SPEC, 8)
#define K_SHIFT_V    K(KT_SHIFT, 0)
#define K_CTRL_V     K(KT_SHIFT, 2)
#define K_ALT_V      K(KT_SHIFT, 3)
#define KC(c)        K(KT_LATIN, (c))

#define NR_KEYS      128
#define NR_TABLES    8

/* table 0：无修饰（US） */
static const uint16_t map_base[NR_KEYS] = {
    /* 0x00 */ K_HOLE, KC(27) /*ESC*/, KC('1'), KC('2'), KC('3'), KC('4'),
    /* 0x05 */ KC('5'), KC('6'), KC('7'), KC('8'), KC('9'), KC('0'),
    /* 0x0B */ KC('-'), KC('='), KC(127) /*BKSP*/, KC('\t'),
    /* 0x0F */ KC('q'), KC('w'), KC('e'), KC('r'), KC('t'), KC('y'),
    /* 0x15 */ KC('u'), KC('i'), KC('o'), KC('p'), KC('['), KC(']'),
    /* 0x1B */ K_ENTER, K_CTRL_V,
    /* 0x1D */ KC('a'), KC('s'), KC('d'), KC('f'), KC('g'), KC('h'),
    /* 0x23 */ KC('j'), KC('k'), KC('l'), KC(';'), KC('\''), KC('`'),
    /* 0x29 */ K_SHIFT_V, KC('\\'),
    /* 0x2B */ KC('z'), KC('x'), KC('c'), KC('v'), KC('b'), KC('n'), KC('m'),
    /* 0x32 */ KC(','), KC('.'), KC('/'), K_SHIFT_V,
    /* 0x36 */ KC('*'), K_ALT_V, KC(' '), K_CAPS,
    /* 0x3A */ K(KT_FN, 0), K(KT_FN, 1), K(KT_FN, 2), K(KT_FN, 3),
    /* 0x3E */ K(KT_FN, 4), K(KT_FN, 5), K(KT_FN, 6), K(KT_FN, 7),
    /* 0x42 */ K(KT_FN, 8), K(KT_FN, 9), K_NUM, K(KT_SPEC, 9) /*SCROLL*/,
    /* 0x46 */ KC('7'), KC('8'), KC('9'), KC('-'),
    /* 0x4A */ KC('4'), KC('5'), KC('6'), KC('+'),
    /* 0x4E */ KC('1'), KC('2'), KC('3'), KC('0'), KC('.'),
    /* 0x53 */ K_HOLE, K_HOLE, K_HOLE, K(KT_FN, 10) /*F11*/, K(KT_FN, 11) /*F12*/,
    /* 0x58..0x7F 其余留空 */
};

/* table 1：Shift（US） */
static const uint16_t map_shift[NR_KEYS] = {
    /* 0x00 */ K_HOLE, KC(27), KC('!'), KC('@'), KC('#'), KC('$'),
    /* 0x05 */ KC('%'), KC('^'), KC('&'), KC('*'), KC('('), KC(')'),
    /* 0x0B */ KC('_'), KC('+'), KC(127), KC('\t'),
    /* 0x0F */ KC('Q'), KC('W'), KC('E'), KC('R'), KC('T'), KC('Y'),
    /* 0x15 */ KC('U'), KC('I'), KC('O'), KC('P'), KC('{'), KC('}'),
    /* 0x1B */ K_ENTER, K_CTRL_V,
    /* 0x1D */ KC('A'), KC('S'), KC('D'), KC('F'), KC('G'), KC('H'),
    /* 0x23 */ KC('J'), KC('K'), KC('L'), KC(':'), KC('"'), KC('~'),
    /* 0x29 */ K_SHIFT_V, KC('|'),
    /* 0x2B */ KC('Z'), KC('X'), KC('C'), KC('V'), KC('B'), KC('N'), KC('M'),
    /* 0x32 */ KC('<'), KC('>'), KC('?'), K_SHIFT_V,
    /* 0x36 */ KC('*'), K_ALT_V, KC(' '), K_CAPS,
    /* 0x3A */ K(KT_FN, 0), K(KT_FN, 1), K(KT_FN, 2), K(KT_FN, 3),
    /* 0x3E */ K(KT_FN, 4), K(KT_FN, 5), K(KT_FN, 6), K(KT_FN, 7),
    /* 0x42 */ K(KT_FN, 8), K(KT_FN, 9), K_NUM, K(KT_SPEC, 9),
    /* 0x46 */ KC('7'), KC('8'), KC('9'), KC('-'),
    /* 0x4A */ KC('4'), KC('5'), KC('6'), KC('+'),
    /* 0x4E */ KC('1'), KC('2'), KC('3'), KC('0'), KC('.'),
    /* 0x53 */ K_HOLE, K_HOLE, K_HOLE, K(KT_FN, 10), K(KT_FN, 11),
};

/* KDSKBENT 之后的可写副本（现在只支持改 US 两张表，改完即生效） */
static uint16_t map_user[2][NR_KEYS];
static int map_user_loaded = 0;

static void map_ensure(void)
{
    if (map_user_loaded) return;
    for (int i = 0; i < NR_KEYS; i++) {
        map_user[0][i] = map_base[i];
        map_user[1][i] = map_shift[i];
    }
    map_user_loaded = 1;
}

/* 返回 0 成功；-1 越界/无此表 */
int kbdmap64_get(int table, int index, uint16_t *out)
{
    if (!out || index < 0 || index >= NR_KEYS) return -1;
    map_ensure();
    if (table < 0 || table >= NR_TABLES) return -1;
    /* table0/1 有真实内容；2..7 回 K_HOLE，符合"没定义"的语义 */
    *out = (table < 2) ? map_user[table][index] : K_HOLE;
    return 0;
}

int kbdmap64_set(int table, int index, uint16_t val)
{
    if (index < 0 || index >= NR_KEYS) return -1;
    map_ensure();
    if (table < 0 || table >= 2) return -1;   /* 只允许改 US 的两张表 */
    map_user[table][index] = val;
    return 0;
}
