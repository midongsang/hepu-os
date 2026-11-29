# 32 位构建与启动冒烟

M4 源码同时进入 32 位构建，确认 `l10n64_ui` 等新增符号能正常链接。

- 构建：`flock /tmp/hepu-build.lock -c 'make -j2'`，退出 0，`error:` 0。
- 产物：`build_v250/hepu-kernel.bin` = 3,905,325 B。
- 启动：`HEPU_EV=/tmp/hepu-m4-ev bash tools/regress/boot32.sh`，串口命中 32 位 desktop/lock 标记，脚本正常结束。
- 截图：`32-lock.png`。

边界：32 位锁屏仍为英文 `Unlock` / `ESC to lock`，Settings 也没有 64 位的 Input 页。M4 的中文化验收范围是 64 位桌面；32 位这里只证明“能编译、能启动”，不宣称已中文化。
