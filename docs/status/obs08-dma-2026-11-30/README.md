# OBS-08 根因收口：e1000 RX DMA 写坏 slab 页（2026-11-30）

## 结论

OBS-08 的写入者不是 VFS、不是 `process_create`、也不是 argv 深拷贝，而是
**QEMU e1000 网卡的接收 DMA**。网卡把收到的以太网帧写进了
`0x09134000`，而这一页同时被 128 B slab 当作页头 + `vfs_root` 所在页使用。
根因是 32 位旧内存管理里的 **buddy / pmm 双套页账**：

1. `e1000_init()` 用 `mm_alloc_pages(16)`（pmm 位图）分配 64 KB RX 缓冲区，
   起始地址 `0x09134000`，32 个 RX 描述符的 `addr` 指向
   `0x09134000 + i*2048`。
2. `dma_selftest()` 的 16 KB 缓冲区走 `buddy_alloc_pages(4)`。旧 buddy 维护
   自己的空闲位图，**不检查 pmm 位图**，于是又把 `0x09134000` 这 4 页发给
   DMA 自检。
3. `dma_free_buffer(buf2)` → `buddy_free_pages(0x09134000, 4)`，该函数逐页调用
   `mm_free_page()`，把 **e1000 仍在使用的 RX 页**在 pmm 位图里清成空闲。
4. 随后 `slab_create()` 经 `mm_alloc_page()` 拿到 `0x09134000`，把它做成
   128 B slab 页；`slab->objects = page + 0x38`，`vfs_root = 0x091340b8`。
5. e1000 的 RX 描述符仍指向 `0x09134000`。QEMU SLIRP 送来一个 316 B 帧后，
   e1000 DMA 直接写入该页。故障时描述符现场：
   `addr=0x09134000 len=0x013c status=0x07`（DD/EOP 已置位）。
6. 该页头首字节就是以太网帧：`ff ff ff ff ff ff`（广播目的 MAC）、
   `52 55 0a 00 02 02`（QEMU user-net 源 MAC）、`45 10`（IPv4）。
   帧数据把 `slab->objects` 写成 `0x11400000`，把 `vfs_root` 的
   `name/type/children/next/parent/ops/priv` 整体覆盖。
7. `initrd_vfs_mount("/app")` → `vfs_create_node()` → `kmalloc(0x70)` →
   `slab_alloc_obj()` 返回 `0x11400000` → `memset(0x11400000, 0, 0x70)`
   触发写缺页（`CR2=0x11400000, err=2`）。随后 `vfs_add_child(root, child)`
   又把 `0x11400000` 写进 `root->children`，后续遍历再落到
   `0x82630000`。

所以此前的 `0x11400000`、`0x82630000`、N1 `0x091330B8`、N2 `0x09155038`
都是**受害者**；`0605304` 的 argv 深拷贝只是并存的次要问题，不能关闭 OBS-08。

## 为什么表现为“镜像布局位移敏感”

旧失败树里 e1000 RX 缓冲区是 64 KB（16 页），起始地址随内核体积/堆结束地址
移动；slab 页也从同一段空闲页里取。只要 e1000 RX 区间和 slab 页落在同一段
被 buddy 误释放的页上，DMA 就会踩坏 VFS 根节点：

- `verify-baseline.log`：e1000 RX desc0=`0x09133000`，DMA 自检=`0x09134000`；
  e1000 的 64 KB RX 区间 `0x09133000–0x09142FFF` 同时覆盖
  `0x09133000`（旧 N1 页）和 `0x09134000`（本次根页）。
- `wprx.log`：e1000 RX desc0=`0x09134000`，DMA 自检也是 `0x09134000`；
  描述符直接指向根页，故障现场最直接。

## 修复与验证

main 上的 `6759106 mm: buddy 作为 pmm 唯一后端 + 二次分配断言` 已把
buddy 改成**只在 pmm 位图上找连续空闲块**，分配前用 `mm_page_used()` 整块
预检，分配时用 `mm_alloc_page_at()` 记账；不再存在第二套 buddy 空闲位图，
DMA 自检不会再拿到 e1000 已占的页，`buddy_free_pages()` 也不会再把网卡
RX 页清成空闲。

在 `main`（HEAD `e7b9db2`）重新构建 32 位内核并启动 QEMU 256 MB：

- `e1000-diag desc[0] addr=0x07A50000`
- `[DMA] test2 ... phys=0x08808000`
- 两者不再重叠；
- `[AUTO] linuxhello start` → `linuxhello done`；
- `[EDESKTOP] first frame via registry` 正常推进；
- 无 `[PF] 0x11400000`、无 `[PF] 0x82630000`、无 WATCHDOG 复位。

证据文件：

- `failure-serial.txt`：失败树（`obs08/verify-argv`，含 `0605304`）完整串口；
- `failure-probe.txt`：故障时 slab cache、根页、e1000 描述符现场；
- `failure-baseline-serial.txt`：原始基线（不含 `0605304`）串口，含
  `[PF] 0x11400000` 与 `[PF] 0x82630000`；
- `fixed-main32-serial.txt`：main 单后端修复后的完整启动串口。

## 回归断言（2026-11-30 追加）

`kernel/mm/buddy.c` 的 `buddy_selftest()` 增加 test6/test7，专门覆盖 OBS-08
的双账重叠形态：

- test6：先 `mm_alloc_pages(16)` 占 64KB，再 `buddy_alloc_pages(4)` 要 4 页，
  断言两段物理区间不重叠；
- test7：释放前一块后重新 `buddy_alloc_pages(4)`，断言新块不落进仍被占用
  的后一块。

QEMU i386 256 MB 实跑：

```
[BUDDY] test6 pmm/buddy disjoint: PASS (pmm16=0x07A00000 b4=0x07A10000)
[BUDDY] test7 realloc after pmm free: PASS (b4b=0x07A00000)
[BUDDY] selftest: done (pass=0x00000007, fail=0x00000000)
```

证据 `regression-buddy-selftest.txt`。该断言只证明“两套分配入口共用同一套
pmm 账”，不证明任意第三方对非本分配器页调用 `buddy_free_pages()` 会被拒绝；
这条边界仍按下文保留。完整门禁输出见 `gate-2026-11-30.txt`（32/64 构建、
VFS 写读、带盘 p3 2/2/0、KUNIT 连续 3 次 ALL PASS）。

## 边界

- 以上均为 **QEMU** 结论，不等于真机验证。
- 修复依赖“所有页分配统一走 pmm/buddy 单后端”；若后续驱动重新引入私有
  页分配器，或对非本分配器持有的地址调用 `buddy_free_pages()`，同类
  DMA 覆盖仍可能复发。新增驱动应使用 `mm_alloc_pages()` 并只释放自己
  拿到的页。
