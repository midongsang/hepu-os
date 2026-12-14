#!/usr/bin/env python3
"""M2-05：把 SDL 1.2 的定时器改成「帧边界 + SDL_Delay 驱动」的软定时器。

用法: apply_sdl_timer_pump.py <SDL 源码根>
幂等：重复执行不会叠加。
"""
import os
import re
import sys

root = sys.argv[1]
st = os.path.join(root, 'src/timer/unix/SDL_systimer.c')
fb = os.path.join(root, 'src/video/fbcon/SDL_fbevents.c')

PUMP = '''/* HEPU_SOFTTIMER: 统一定时器泵。没有 SIGALRM/setitimer，SDL_SetTimer 的
 * 回调只能在帧边界与 SDL_Delay 的睡眠切片里推进。 */
extern int SDL_timer_running;
extern void SDL_ThreadedTimerCheck(void);
extern Uint32 SDL_alarm_interval;
extern SDL_TimerCallback SDL_alarm_callback;
void HEPU_TimerPump(void)
{
\tstatic Uint32 hepu_last_alarm = 0;
\tUint32 hepu_now;
\tif ( SDL_timer_running ) {
\t\tSDL_ThreadedTimerCheck();
\t}
\tif ( !SDL_alarm_callback || !SDL_alarm_interval ) {
\t\treturn;
\t}
\thepu_now = SDL_GetTicks();
\tif ( hepu_now - hepu_last_alarm >= SDL_alarm_interval ) {
\t\thepu_last_alarm = hepu_now;
\t\tSDL_alarm_callback(SDL_alarm_interval);
\t}
}
'''

DELAY = '''void SDL_Delay (Uint32 ms)
{
#if HAVE_NANOSLEEP
\t/* HEPU_SOFTTIMER: <=10ms 一片，每片后泵定时器；否则 SDL_SetTimer 的
\t * 回调要等到下一次事件循环，游戏里的定时逻辑会整体漂移。 */
\tstruct timespec tv;
\tUint32 left = ms;
\twhile ( left > 0 ) {
\t\tUint32 chunk = left > 10 ? 10 : left;
\t\ttv.tv_sec = chunk / 1000;
\t\ttv.tv_nsec = (chunk % 1000) * 1000000;
\t\tnanosleep(&tv, NULL);
\t\tHEPU_TimerPump();
\t\tleft -= chunk;
\t}
#else
\tint was_error;
\tstruct timeval tv;
\tUint32 then, now, elapsed;
\tthen = SDL_GetTicks();
\tdo {
\t\terrno = 0;
\t\tnow = SDL_GetTicks();
\t\telapsed = (now-then);
\t\tthen = now;
\t\tif ( elapsed >= ms ) {
\t\t\tbreak;
\t\t}
\t\tms -= elapsed;
\t\ttv.tv_sec = ms/1000;
\t\ttv.tv_usec = (ms%1000)*1000;
\t\twas_error = select(0, NULL, NULL, NULL, &tv);
\t\tHEPU_TimerPump();
\t} while ( was_error && (errno == EINTR) );
#endif
}
'''


def replace_func(src, name, body):
    m = re.search(r'\w[\w \*]*\b' + name + r'\s*\([^)]*\)\s*\{', src)
    assert m, name + ' not found'
    i = m.end() - 1
    depth = 0
    for k in range(i, len(src)):
        if src[k] == '{':
            depth += 1
        elif src[k] == '}':
            depth -= 1
            if depth == 0:
                return src[:m.start()] + body + src[k + 1:]
    raise AssertionError('unbalanced ' + name)


s = open(st).read()
changed = []
if 'HEPU_TimerPump' not in s:
    anchor = 'void SDL_StartTicks(void)'
    assert anchor in s
    s = s.replace(anchor, PUMP + '\n' + anchor, 1)
    changed.append('pump')
if 'HEPU_TimerPump();' not in s.split('void SDL_StartTicks')[0] or 'hepu_last_alarm' not in s.split('void SDL_Delay')[1][:400]:
    s = replace_func(s, 'SDL_Delay', DELAY)
    changed.append('delay')
# threaded 模式在 --disable-threads 下没有 mutex，SDL_SetTimer 会走 AddTimer
# 分支而永远不设 SDL_alarm_callback —— 保持 0，走单定时器路径。
s = s.replace('return SDL_SetTimerThreaded(1);', 'return 0;')
if 'return SDL_SetTimerThreaded' not in s:
    changed.append('init-return0')
open(st, 'w').write(s)

f = open(fb).read()
if 'HEPU_TimerPump' not in f:
    anchor = '''void FB_PumpEvents(_THIS)
{
\tfd_set fdset;'''
    assert anchor in f
    f = f.replace(anchor, '''extern void HEPU_TimerPump(void);

void FB_PumpEvents(_THIS)
{
\tfd_set fdset;
\t/* HEPU_SOFTTIMER: 帧边界推进定时回调 */
\tHEPU_TimerPump();''', 1)
    open(fb, 'w').write(f)
    changed.append('fbevents')
print('[timer-pump] %s' % (', '.join(changed) if changed else 'no change'))
