#!/usr/bin/env bash
# M2-02：构建 fbcon-only 的 32 位 SDL 1.2 静态库。
#
# 目的：HepuOS 的 M2-02 探针不依赖 glibc（glibc i386 的 syscall wrapper 会走
# 不存在的 __kernel_vsyscall/vDSO），所以 SDL 必须静态链接，并且只保留 fbcon
# 后端，去掉 X11/ALSA/pthread/timer/loadso 等依赖。
#
# 依赖（Ubuntu/Debian 宿主）：
#   sudo dpkg --add-architecture i386
#   sudo apt-get install libc6-dev:i386 libgcc-11-dev:i386 gcc-multilib
# 产物：$HEPU_SDL_BUILD/build/.libs/libSDL.a
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
SYSROOT=${HEPU_I386_SYSROOT:-/tmp/i386sys}
BUILD=${HEPU_SDL_BUILD:-/tmp/SDL-1.2.15}
SRC_URL=${HEPU_SDL_SRC_URL:-http://archive.ubuntu.com/ubuntu/pool/universe/libs/libsdl1.2/libsdl1.2_1.2.15+dfsg2.orig.tar.gz}
RIVA_URL=${HEPU_SDL_RIVA_URL:-https://raw.githubusercontent.com/libsdl-org/SDL-1.2/main/src/video/fbcon/riva_mmio.h}

if [ ! -f "$SYSROOT/usr/include/i386-linux-gnu/gnu/stubs-32.h" ]; then
    echo "缺少 i386 sysroot：$SYSROOT（先装 libc6-dev:i386，或用 HEPU_I386_SYSROOT 指定）" >&2
    exit 1
fi

if [ ! -d "$BUILD" ]; then
    mkdir -p "$BUILD"
    echo "[sdl] 下载 SDL 1.2.15 源码 ..."
    curl -fsSL "$SRC_URL" -o /tmp/sdl12.tar.gz
    tar -xzf /tmp/sdl12.tar.gz -C "$BUILD" --strip-components=1
fi

# DFSG 源码包缺 riva_mmio.h（fbcon 的 riva 驱动头），从上游补回。
if [ ! -f "$BUILD/src/video/fbcon/riva_mmio.h" ]; then
    curl -fsSL "$RIVA_URL" -o "$BUILD/src/video/fbcon/riva_mmio.h"
fi

if [ ! -f "$BUILD/Makefile" ]; then
    echo "[sdl] configure fbcon-only static ..."
    (
        cd "$BUILD"
        CFLAGS="-O2 -fno-pic -fno-stack-protector -fno-asynchronous-unwind-tables \
-I$SYSROOT/usr/include -I$SYSROOT/usr/include/i386-linux-gnu \
-I/usr/include -I/usr/include/x86_64-linux-gnu" \
        ./configure \
            --disable-shared --enable-static \
            --disable-audio --disable-joystick --disable-cdrom \
            --disable-threads --enable-timers --disable-loadso \
            --disable-video-x11 --disable-video-dga --disable-video-directfb \
            --disable-video-ps3 --enable-video-fbcon \
            --host=i686-linux-gnu --build=i686-linux-gnu \
            LDFLAGS="-static" \
            CC="gcc -m32 --sysroot=$SYSROOT -B$SYSROOT/usr/lib/gcc/i686-linux-gnu/11/"
    )
fi

# M2-04b：fbcon 后端把鼠标 fd 存在 this->hidden->mouse_fd 里，实测在这套
# i386 静态 + raw libc 组合下会在 SetVideoMode 之后被清成 0，PumpEvents 于是
# FD_SET(0) 去等 stdin，鼠标事件永远不读。用文件内静态变量记住真实 fd。
# 说明见 tools/patches/sdl12-fbcon-mousefd.md。
FB="$BUILD/src/video/fbcon/SDL_fbevents.c"
if [ -f "$FB" ] && ! grep -q hepu_mouse_fd_cache "$FB"; then
    python3 - "$FB" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
s = s.replace("""#define NUM_VGAKEYMAPS	(1<<KG_CAPSSHIFT)""",
"""#define NUM_VGAKEYMAPS	(1<<KG_CAPSSHIFT)
/* HEPU M2-04b: 见 tools/patches/sdl12-fbcon-mousefd.md
 * hidden->mouse_fd/keyboard_fd 在 SetVideoMode 之后会被清成 0，用文件内
 * 静态变量记住真实 fd，PumpEvents 与 handle_* 一律用它。 */
static int hepu_mouse_fd_cache = -1;
static int hepu_kbd_fd_cache = -1;""", 1)
s = s.replace("""	FB_vgainitkeymaps(keyboard_fd);""",
"""	FB_vgainitkeymaps(keyboard_fd);
	if (keyboard_fd >= 0) hepu_kbd_fd_cache = keyboard_fd;""", 1)
s = s.replace("nread = read(keyboard_fd, keybuf, BUFSIZ);",
              "nread = read(hepu_kbd_fd_cache >= 0 ? hepu_kbd_fd_cache : keyboard_fd, keybuf, BUFSIZ);", 1)
s = s.replace("""		if ( keyboard_fd >= 0 ) {
			FD_SET(keyboard_fd, &fdset);
			if ( max_fd < keyboard_fd ) {
				max_fd = keyboard_fd;
			}
		}""",
"""		if ( hepu_kbd_fd_cache >= 0 ) {
			FD_SET(hepu_kbd_fd_cache, &fdset);
			if ( max_fd < hepu_kbd_fd_cache ) {
				max_fd = hepu_kbd_fd_cache;
			}
		}""", 1)
s = s.replace("""			if ( keyboard_fd >= 0 ) {
				if ( FD_ISSET(keyboard_fd, &fdset) ) {
					handle_keyboard(this);
				}
			}""",
"""			if ( hepu_kbd_fd_cache >= 0 ) {
				if ( FD_ISSET(hepu_kbd_fd_cache, &fdset) ) {
					handle_keyboard(this);
				}
			}""", 1)
s = s.replace("""	if ( mouse_fd < 0 ) {
		mouse_drv = MOUSE_NONE;
	}
	return(mouse_fd);""",
"""	if ( mouse_fd < 0 ) {
		mouse_drv = MOUSE_NONE;
	}
	if (mouse_fd >= 0) hepu_mouse_fd_cache = mouse_fd;
	return(mouse_fd);""", 1)
s = s.replace("nread = read(mouse_fd, &mousebuf[start], BUFSIZ-start);",
              "nread = read(hepu_mouse_fd_cache >= 0 ? hepu_mouse_fd_cache : mouse_fd, &mousebuf[start], BUFSIZ-start);", 1)
s = s.replace("""		if ( mouse_fd >= 0 ) {
			FD_SET(mouse_fd, &fdset);
			if ( max_fd < mouse_fd ) {
				max_fd = mouse_fd;
			}
		}""",
"""		if ( hepu_mouse_fd_cache >= 0 ) {
			FD_SET(hepu_mouse_fd_cache, &fdset);
			if ( max_fd < hepu_mouse_fd_cache ) {
				max_fd = hepu_mouse_fd_cache;
			}
		}""", 1)
s = s.replace("""			if ( mouse_fd >= 0 ) {
				if ( FD_ISSET(mouse_fd, &fdset) ) {
					handle_mouse(this);
				}
			}""",
"""			if ( hepu_mouse_fd_cache >= 0 ) {
				if ( FD_ISSET(hepu_mouse_fd_cache, &fdset) ) {
					handle_mouse(this);
				}
			}""", 1)
open(p, "w").write(s)
print("[sdl] fbcon mouse fd patch applied")
PYEOF
fi

make -C "$BUILD" -j"${HEPU_SDL_JOBS:-4}" >/tmp/hepu_sdl_build.log 2>&1 || {
    echo "SDL 构建失败，日志：/tmp/hepu_sdl_build.log" >&2
    tail -30 /tmp/hepu_sdl_build.log >&2
    exit 1
}

LIB="$BUILD/build/.libs/libSDL.a"
[ -f "$LIB" ] || { echo "未找到 $LIB" >&2; exit 1; }
echo "[sdl] $LIB"

# M2-05：SDL 1.2 的 timer 在没有 pthread 时走 ITIMER_REAL + SIGALRM，本内核
# 既没有 setitimer 也没有信号投递，SDL_Init(SDL_INIT_TIMER) 会失败、SDL_GetTicks
# 恒 0。改成"软定时器"：SYS_* 全部空实现，回调由 FB_PumpEvents 每帧推进，
# 计时走 clock_gettime(CLOCK_MONOTONIC)（内核实 PIT 时间，见 sys_clock_gettime）。
# 说明见 tools/patches/sdl12-fbcon-timers.md。
ST="$BUILD/src/timer/unix/SDL_systimer.c"
if [ -f "$ST" ] && ! grep -q HEPU_SOFTTIMER "$ST"; then
    python3 - "$ST" <<'PYEOF'
import re, sys
p = sys.argv[1]
s = open(p).read()

def replace_func(src, name, body):
    pat = re.compile(r'(\w[\w \*]*\b' + name + r'\s*\([^)]*\)\s*\{)', re.S)
    m = pat.search(src)
    assert m, name + " not found"
    i = m.end() - 1
    depth = 0
    for k in range(i, len(src)):
        if src[k] == '{': depth += 1
        elif src[k] == '}':
            depth -= 1
            if depth == 0:
                return src[:m.start()] + body + src[k+1:]
    raise AssertionError("unbalanced")

s = replace_func(s, 'SDL_SYS_TimerInit',
  'int SDL_SYS_TimerInit(void)\n{\n\t/* HEPU_SOFTTIMER: 无信号、无 setitimer，回调由 PumpEvents 推进；\n\t * 必须声明「支持多个定时器」，否则 SDL_AddTimer 直接报错。 */\n\treturn SDL_SetTimerThreaded(1);\n}')
s = replace_func(s, 'SDL_SYS_StartTimer',
  'int SDL_SYS_StartTimer(void)\n{\n\t/* HEPU_SOFTTIMER: 由 PumpEvents 每帧推进 */\n\treturn(0);\n}')
s = replace_func(s, 'SDL_SYS_StopTimer',
  'void SDL_SYS_StopTimer(void)\n{\n\t/* HEPU_SOFTTIMER: 无 itimer 可停 */\n}')
s = '/* HEPU_SOFTTIMER: 见 tools/patches/sdl12-fbcon-timers.md */\n' + s
open(p,'w').write(s)
print("[sdl] systimer patched")
PYEOF
fi

FB2="$BUILD/src/video/fbcon/SDL_fbevents.c"
if [ -f "$FB2" ] && ! grep -q HEPU_SOFTTIMER "$FB2"; then
    python3 - "$FB2" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
anchor = """void FB_PumpEvents(_THIS)
{
	fd_set fdset;"""
assert anchor in s, "PumpEvents anchor missing"
s = s.replace(anchor, """extern int SDL_timer_running;
extern void SDL_ThreadedTimerCheck(void);
extern Uint32 SDL_alarm_interval;
extern Uint32 (*SDL_alarm_callback)(Uint32);

void FB_PumpEvents(_THIS)
{
	fd_set fdset;
	/* HEPU_SOFTTIMER: 每帧推进 SDL_AddTimer 的回调 */
	if ( SDL_timer_running ) {
		SDL_ThreadedTimerCheck();
	}
	/* HEPU_SOFTTIMER: 单定时器（SDL_SetTimer）没有 SIGALRM 可用，按 interval
	 * 在帧边界上推进，语义与 itimer 版一致（丢掉积压的 tick，不补跑）。 */
	if ( SDL_alarm_callback && SDL_alarm_interval ) {
		static Uint32 hepu_last_alarm = 0;
		Uint32 hepu_now = SDL_GetTicks();
		if ( hepu_now - hepu_last_alarm >= SDL_alarm_interval ) {
			hepu_last_alarm = hepu_now;
			SDL_alarm_callback(SDL_alarm_interval);
		}
	}""", 1)
open(p,'w').write(s)
print("[sdl] fbevents timer pump patched")
PYEOF
fi

# HAVE_CLOCK_GETTIME 注入：configure 的探测在 --sysroot 下拿不到 clock_gettime
# 声明（缺 _POSIX_C_SOURCE），不注入的话 SDL_GetTicks 会退回 rawlibc 里那个
# 恒返回 0 的 gettimeofday，所有游戏的时间逻辑一起废掉。
CFG="$BUILD/include/SDL_config.h"
if [ -f "$CFG" ] && ! grep -q "^#define HAVE_CLOCK_GETTIME" "$CFG"; then
    sed -i 's|/\* #undef HAVE_CLOCK_GETTIME \*/|#define HAVE_CLOCK_GETTIME 1|' "$CFG"
    echo "[sdl] HAVE_CLOCK_GETTIME 注入"
fi

# 补丁必须在编译前生效，且改完源码要真的重编 —— 之前这一步漏了，重建出来的
# 库还是带 setitimer 的旧对象，链接期才炸。
(cd "$BUILD" && make -j"${HEPU_SDL_JOBS:-4}") || { echo "[sdl] make failed" >&2; exit 1; }
[ -f "$BUILD/build/.libs/libSDL.a" ] && ls -l "$BUILD/build/.libs/libSDL.a"

# M2-05：软定时器（帧边界 + SDL_Delay 切片驱动 SDL_SetTimer 回调）
python3 "$ROOT/tools/patches/apply_sdl_timer_pump.py" "$BUILD"
(cd "$BUILD" && make -j"${HEPU_SDL_JOBS:-4}") || { echo "[sdl] make failed" >&2; exit 1; }

# M2-05：fb 只认 32bpp —— 让 FB_SetVideoMode 退回「硬件原 bpp + 请求尺寸」，
# bpp 转换交给 SDL core 的 shadow surface。
python3 "$ROOT/tools/patches/apply_sdl_fb_bpp_fallback.py" "$BUILD" || exit 1
(cd "$BUILD" && make -j"${HEPU_SDL_JOBS:-4}") || { echo "[sdl] make failed" >&2; exit 1; }
