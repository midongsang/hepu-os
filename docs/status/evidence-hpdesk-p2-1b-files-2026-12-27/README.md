# P2-1b 证据（2026-12-27）

对应状态文档：[HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md](../HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md)

基线镜像：最终 `make -C user clean && make -C user -j4` 后由 `tools/make_single_img64.sh` 重建的 `/tmp/hepu64_single.img`（268,435,456 B，sha256 `73df5205cfa34422485e96fc1c1c4f9b3cc8dc337646ea71a8c122e5bc17e4aa`；内核未改，`hepu-kernel64.bin` 1,064,632 B，sha256 `eb2a50de0bae365c9dff3ec4e2f760b0eecfea88f302457efc43ec16c14033f4`；rootfs sha256 `7232d135dedc446f3dc05720a2ae1dfa8cd97e2693ba6f1d4af26f3bc326c48b`，见 `image-sha256.txt`）。交互测试镜像 `/tmp/p2_1b/test.img` 与 `/tmp/p2_1b/scale.img` 由最终 rootfs 经 `/tmp/p2_1b/prep.sh` 派生（skip_oobe=1、`/data/k2_wallpaper=2`、layout=0、`/data/work` 测试夹具、删除旧 `/hs-quick.txt`；scale 追加 `/data/k2_uiscale=200`）。QEMU 参数增加 `-usb -device usb-tablet` 以用 QMP 绝对指针完成点击/右键/拖拽。

## 截图（QEMU 1024×768 SMP2）

- `01-desktop-unlocked.png`：解锁后桌面；JPEG 壁纸 SANTORINI 真实悬崖城景（启动日志 `[WP-JPEG] decoded ... wallpaper-2.jpg 1600x900 arena=7803KB`、`[DESK-SHELL] wallpaper JPEG ... ok 1600x900`）。
- `02-files-initial.png`：Files 初始宽窗；顶部标签 `ROOT` + `+`，快捷条 `/ usr fonts share -`、SEARCH，左侧目录树，列表 `NAME/MODIFIED/SIZE`。
- `03-tree-data.png`：目录树点击 `/data` 展开显示 `apps/Packages/work`（串口 `tree click row=3 path=/data` / `cd /data`）。
- `04-work.png`：进入 `/data/work`：列表 5 项（alpha.txt/photo.jpg/small.png/sub/target）与快捷 `+`。
- `05-quick-pinned.png`：点 `+` 钉选 `/data/work` 后快捷条多出 `work` pill（串口 `quick pin path=/data/work n=5`）。
- `06-tabs4.png`：连按 `T` 达 4 标签（work + 3 个 ROOT），第 5 次新建被拒并提示 `MAX 4 TABS`（串口 `tab new rejected max=4`）。
- `07-tabs3.png`：`4` 切到末标签后 `X` 关闭，剩 3 标签（串口 `tab close cur=3/3`）。
- `08-search-prompt.png`：`/` 打开递归搜索，当前 `/data/work` 输入 `deep`。
- `09-search-results.png`：搜索结果 `sub/deep.txt`，路径栏 `SEARCH: deep IN /data/work`、页脚 `ENTRIES 1 SEARCH(1) DIRS 3`；串口 `search base=/data/work q=deep dirs=3 raw=1 hits=1 trunc=0`。
- `10-after-search-esc.png`：Esc 退出搜索回 `/data/work`（`search exit base=/data/work`）。
- `11-usr.png`：快捷 `/usr`，树展开 `bin/share`。
- `12-usr-share.png`：树点击 `/usr/share`，列表含 `wallpapers` 等。
- `13-wallpapers-list.png`：进入 `/usr/share/wallpapers` 列表视图（5 项）。
- `14-wallpapers-grid.png`：`G` 网格；hepu-default RGBA 占位 + 4 张 PNG/JPEG 缩略图（含 `wallpaper-2.jpg` JPEG 悬崖城景；串口 `thumb decode ... fmt=jpeg src=1600x900`）。
- `15-viewer-jpeg.png`：点击 `wallpaper-2.jpg` 打开查看器，标题 `WALLPAPER-2.JPG (JPEG 1600x900)`、页脚 `JPEG IMAGE - ESC CLOSE`（`viewer jpeg ... size=1600x900`、`viewer open ... img=2`）。
- `15b-after-viewer.png`：Esc 关闭查看器回到网格。
- `17-work-list.png`：快捷 `work` 回 `/data/work` 并切回列表视图。
- `19-after-move.png`：拖 `alpha.txt` 到 `target/` 行后，列表少 alpha、toast `MOVED alpha.txt`；串口 `drag drop ... dst=/data/work/target/alpha.txt kind=file via=list copy_rc=0 del_rc=0 ok=1`、进度 `title=MOVE done=22 total=22`。
- `21-after-dir-move.png`：拖 `sub` 目录到 `target/` 行，toast `MOVED sub`；串口 `drag drop ... dst=/data/work/target/sub kind=dir via=list copy_rc=0 del_rc=0 ok=1`。
- `22-target-dir.png`：进入 `/data/work/target` 可见 `alpha.txt` 与 `sub`。
- `24-quick-persist-reboot.png`：非快照钉选 `/data/work` 后退出冷启，Files 快捷条仍显示 `work` pill（持久化跨重启）。
- `31-compact-initial.png`：200% 缩放（逻辑 512×384）Files 初始 compact 布局：隐藏树、工具栏两行、快捷条/搜索框保留、3 行列表。
- `32-compact-tabs4.png`：200% compact 4 标签可横向显示；达到上限 `+` 隐藏。
- `33-compact-search.png`：200% compact 从 `/` 搜索 `a`，页脚 `SEARCH 75 SEARCH(75+) DIRS 30`、toast `SEARCH MATCHES FOUND`；串口 `search base=/ q=a dirs=30 raw=75 hits=75 trunc=1`。页脚右侧快捷键文字截断（`... RCLICK M`）见 `OPEN-DESK-FILES-COMPACT-01`。

## 串口与构建/门禁/文档日志

- `serial-final-wide.txt`：最终宽窗全流程串口（JPEG 壁纸启动 → 树 → 快捷钉选 → 4 标签/关闭 → 搜索 → 网格/JPEG 缩略图/查看器 → 拖拽文件与目录 → 进入 target）；0 `PANIC/EXCEPTION/STACK SMASH`。
- `serial-persist1.txt`：非快照持久化运行（`quick pin path=/data/work n=5`）；`hs-quick-dump.txt` 为从 ext2 读出的 `/hs-quick.txt` 五行（`/`、`/usr`、`/fonts`、`/usr/share`、`/data/work`）。
- `serial-persist2.txt`：冷启读取持久化快捷目录后 Files 启动串口（截图为 `24-quick-persist-reboot.png`）；0 `PANIC/EXCEPTION/STACK SMASH`。
- `serial-scale.txt`：200% compact 运行串口（`logical=512x384 scale=200%`、4 标签、搜索 `a` 结果与截断）；0 `PANIC/EXCEPTION/STACK SMASH`。
- `build-user-clean.log`：`make -C user clean && make -C user -j4` rc=0，0 error、3 条既有 warning（`statprobe.c` shex/scat、`legacy/libtest.c` write 返回值）。
- `make-image-final.log`：`tools/make_single_img64.sh` rc=0，写入 `wallpaper-2.jpg` 到 rootfs。
- `prep-final.log`：最终 rootfs 派生测试夹具脚本输出 `PREP_OK`。
- `gate-shell-smp2.log`：`gate64.py --mode shell --smp 2 --img /tmp/hepu64_single.img ...` → `GATE64-SHELL smp=2: PASS`。
- `gate-desktop-smp2.log`：`gate64.py --mode desktop --smp 2 --img /tmp/hepu64_single.img ...` → `GATE64-DESKTOP smp=2: PASS`。
- `gen-syscall-doc-check.log`：`python3 tools/gen_syscall_doc.py --check` PASS（本片未改 syscall）。
- `check-docs.log`：`python3 tools/check_docs.py` → `warns=0 errors=0`。
- `image-sha256.txt`：内核/rootfs/最终镜像 sha256 与镜像大小。

## 夹具与脚本（/tmp/p2_1b，未入库）

- `gui.py`：QEMU 串口/HMP/QMP/截图辅助；`VM(..., snapshot=True)`；QMP `to_abs/click/rclick/drag` 绝对坐标操作；QEMU 加 `-usb -device usb-tablet`。
- `prep.sh`：从最终 `/tmp/hepu64_build/rootfs.ext2` 派生 `test.img`/`scale.img`（注入 `/data/work/{alpha.txt,photo.jpg,small.png,sub/deep.txt,target/}` 与配置、清理旧 `/hs-quick.txt`）。
- `final_wide.py`：最终宽窗全流程交互与截图/串口（本页 01–22）。
- `test_persist1.py`、`test_persist2.py`：快捷目录钉选持久化与冷启验证。
- `test_scale.py`：200% compact 验证（31–33）。
- 另保留调试用 `smoke.py`、`cal*.py`、`test1..7.py` 等，不属交付证据。