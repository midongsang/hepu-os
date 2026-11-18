# OBS-08 野指针访问 `0x82630000` 取证结论（只定位，未交付修复）

> 状态：**故障点已定位到函数/行；把野值写进 VFS 节点字段的具体写入方（文件:行:函数）尚未在时限内指认**。
> 本报告区分「运行时+反汇编已证实」与「推断/待验证」，不把疑似当结论。
> 取证插桩均以 `#ifdef OBS08_DBG` 隔离，最终源码改动已回退为零（见末节「清理状态」）。

## 1. 复现指令

- 工作树：`wt-obs08`（分支 `obs08/repro`，HEAD `912cfc0`，含 `391e1db` + `fix/linuxhello32` + `fix/vfs-contract`）。
- 工具链：
  ```
  T=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2
  export PATH=$T/sbin:$T/usr/bin:$PATH
  export LD_LIBRARY_PATH=$T/usr/lib/x86_64-linux-gnu:$T/lib/x86_64-linux-gnu
  export QEMU_MODULE_DIR=$T/usr/lib/x86_64-linux-gnu/qemu
  ```
- 编译（主机 2 核 3GB，必须 flock + j2）：
  ```
  cd wt-obs08 && flock /tmp/hepu-build.lock -c 'make -j2'
  ```
- 启动（BIOS 目录是 `.toolchain/pkg/datadir`，不是 root2/pkg/datadir；必须 `-kernel build_v250/kernel.elf`）：
  ```
  timeout 150 qemu-system-i386 -L /home/user/Doubao/chats/38452875115179010/.toolchain/pkg/datadir \
    -kernel build_v250/kernel.elf -m 256 -display none \
    -serial file:.qemu-logs/repro6.log -no-reboot
  ```
  自检到出结果约 60–100 秒；150 秒窗口。

## 2. 失败侧 vs 对照侧关键串口行

### 失败树（`.qemu-logs/repro6.log`，本树自编 kernel.elf）

```
21  [MEM-DBG] mem_kb=0x0003FDFF kern_end=0x06133000 heap_base=0x06133000 heap_size=0x03000000 heap_end=0x09133000
627 [KHEAP-BIG] size=0x00010000 caller=0x001A185E
643 [AUTO] linuxhello start
644 [KHEAP-BIG] size=0x00010000 caller=0x001A185E
645 [OBS08-VFS] wild child=0x0x82630000 parent=0x0x091330B8 pname= fields: 0 ... 0x82630000 0x01356353 0x0A043602 0x01020200
647 [OBS08] #2 cr2=0x82630000 err=0x00000000 eip=0x00175FA9 cs=0x00000008 esp=0x061317E4 current=NULL
       stk=0xE 0x00 0x175FA9 0x08 0x212 0x1DC2E0 0x14E755 0x82630000
648 [PF] MMIO trap addr=0x0x82630000 -> poison page (no real mem touched)
651 [ELF-DBG] proc created pid=0x3 pdir=0x09158000 entry=0x08049000 usrstack=0x40010000 kstack=0x04E1A8D4 kesp=0x04E1A894
661 Hello from Linux ELF on HEPU!
664 [AUTO] linuxhello done
683 [PF] MMIO trap addr=0x0x756E694C ...   ("Linu" 小端 0x756E694C)
792 [PF] MMIO trap addr=0x0x6C656820 ...   (" hel" 小端 0x6C656820)
796 [PF] MMIO trap addr=0x0x40010004 -> poison page ... (macho_demo, err=6/7 用户态)
```

### 对照树（`wt-integrate/.qemu-logs/final-a.log`，`integrate/verified`，32 位正常）

```
21  [MEM-DBG] mem_kb=0x0003FDFF kern_end=0x0613A000 heap_base=0x0613A000 heap_size=0x03000000 heap_end=0x0913A000
637 [ELF-DBG] proc created pid=0x3 pdir=0x0915E000 entry=0x08049000 usrstack=0x40010000 kstack=0x0715FBD4 kesp=0x0715FB94
647 Hello from Linux ELF on HEPU!
650 [AUTO] linuxhello done
775 [PF] MMIO trap addr=0x0x40010004 -> poison page ...   (macho，仅此一条，无 0x82630000)
```

**两侧布局对照（实测）**

| 项 | 失败树 | 对照树 |
|---|---|---|
| heap_base / kern_end | `0x06133000` | `0x0613A000` |
| 正常进程 kstack | `0x04E1A8D4`（**低于** heap_base，落入 kf_pool 静态 bump 兜底区间 `0x039C2280`+24MB） | `0x0715FBD4`（主堆链区间内） |
| pdir | `0x09158000` | `0x0915E000` |
| `.text` 末端 | `0x1d5590` | `0x1d6e20` |
| `0x82630000` 陷阱 | 有 | 无 |

### 现象稳定性备注

本环境挂死**不完全确定**：`0x82630000` 陷阱在每次 linuxhello 的 `[KHEAP-BIG]` 后都确定性出现；被 MMIO 毒页兜底后，本树 linuxhello 在 repro6 里仍能 `done`。真正卡死漂移到后续 `macho_demo`（反复踩 `0x40010004`，err=6/7 用户态，CS=0x1B）。`0x82630000` 这条第一现场在所有复现中稳定可抓；`0x40010004` 在对照树也出现一次，属既有旁支。

## 3. 故障指令 / CR2 / 错误码 / 符号（本树 kernel.elf 反汇编复核）

| 字段 | 值 | 判定 |
|---|---|---|
| CR2 | `0x82630000` | 故障访问地址 |
| 错误码 | `0x0` | not-present、**读**、内核态、非 user |
| CS | `0x8` | 内核代码段 |
| EIP | `0x00175FA9` | `strcmp+0x9` |
| 指令 | `0F BE 02` = `movsbl (%edx),%eax` | 读 `[edx]`，`edx`=野指针 |
| 栈上返回地址 | `0x0014E755` | `vfs_find.part.0` 内 `call strcmp` 之后 |

反汇编复核：

```
175fa0 <strcmp>:
  175fa1: 8b 54 24 08   mov  0x8(%esp),%edx
  175fa5: 8b 4c 24 0c   mov  0xc(%esp),%ecx
  175fa9: 0f be 02      movsbl (%edx),%eax      ← 故障指令，edx=0x82630000

14e750: e8 4b 78 02 00   call 175fa0 <strcmp>
14e755: 83 c4 10         add  $0x10,%esp          ← 返回地址
```

调用点对应源码：

- `kernel/fs/vfs.c:108` `vfs_node_t *child = current->children;`
- `kernel/fs/vfs.c:142` `if (strcmp(child->name, component) == 0) {`
- `kernel/fs/vfs.c:147` `child = child->next;`

**结论（已证实）**：故障不是某段代码主动去访问 `0x82630000`，而是 `vfs_find` 在遍历一棵**早已被污染的 VFS 链表**，把一个被写坏的节点字段（`children`/`next`）当指针取到 `child`，随后 `strcmp(child->name, …)` 解引用该野指针。

## 4. 被污染对象的内存转储（repro6 `[OBS08-VFS]` 行）

`vfs_node_t` 布局（`kernel/include/vfs.h:68-88`，sizeof≈112B，落 128 字节 slab 缓存）：
`name[64]`@0；type@64、size@68、inode_num@72、permissions@76、uid@80、gid@84、links@88、children@92(0x5c)、next@96(0x60)、parent@100(0x64)、ops@104(0x68)、private_data@108。

### 节点 N1 = `0x091330B8`（slab 页 `0x09133000` 的 obj1）

```
name[0..63] : 全 0（pname 为空）
type..links : 全 0
children@92  : 0x82630000      ← 本次主故障野指针
next@96      : 0x01356353
parent@100   : 0x0A043602
ops@104      : 0x01020200
```
其前一对象（obj0=`0x09133038`）前 5 个 dword：
`0x000A0000 0x000A0F02 0x00000202 0x1A000000 0xC9A75D36`（标志位 `0x02` 形态，像页表项/PTE，待确认）。

### 节点 N2 = `0x09155038`（slab 页 `0x09155000` 的 obj0，name="dev"，devfs `/dev`）

```
name[0..63] : "dev"（完好）
type@64 起 11 个字段 dword:
  0x7070612F 0x6E69772F 0x73677261 0x6578652E 0x6D2D2D20
  0x2065646F 0x6F6D6564 0x6C656820 0x756E6F6C 0x6F204378 0x4548206E
```
小端拼接解码：`/app/winargs.exe --mode demo hel lonu x Co n HE…`，对应
`kernel/shell.c:232` 一带 `cmd_run_auto("/app/winargs.exe --mode demo hello")` 的命令行（缓冲区复用、未清尾的残留）。N2 的 `next` 即另一条陷阱的野指针 `0x6C656820`（" hel"）。

### slab 归属（prev128 转储证实）

N2 前 128B 尾部出现 `0x534C4241`="SLBA"（`SLAB_MAGIC`）@`0x09155000`，其后 `0x09137000`（next slab）、`free_count=0x1C(28)`、`free_map=0x09155018`、`objects=0x09155038`。
- N2 是该 slab 页 **obj0**，**前方没有同槽邻居对象** → 溢出不是来自同缓存相邻对象的前向写越界。
- N1 是 slab 页 `0x09133000` 的 obj1（obj0=`0x09133038`，即上面 PTE 形态邻居）。

## 5. 因果链（已证实部分 + 推断部分分开标注）

### 已证实

1. 32 位内核自检到 `[AUTO] linuxhello start`，`process_create` 内为 64KB 用户栈做 `kmalloc(USER_STACK_SIZE)`，打出 `[KHEAP-BIG] size=0x10000 caller=0x1A185E`（= `process_create`，`kernel/sched/process.c:216` 一带）。
2. 紧随其后的 `vfs_find("/dev/console")`（`services/compat/binfmt_elf.c:273` 一带）遍历 VFS 树，命中早已被污染的节点 N1；`N1->children = 0x82630000`。
3. `vfs.c:142` `strcmp(child->name, …)` 以野 `child=0x82630000` 读 `[edx]` → ISR14，CR2=`0x82630000`，err=0 内核态读。
4. MMIO 毒页兜底返回 0，单次踩踏不致命；同一棵坏链被后续 `linuxc.elf`(pid4)、`init`(pid1) 反复遍历，又踩出 ASCII 野指针 `0x756E694C`("Linu")、`0x6C656820`(" hel")。
5. 污染在**启动期建树阶段**（devfs / initrd / ext2 mount）已经形成；linuxhello 的 `vfs_find` 只是撞上既有坏链，不是本次 exec 现场写坏。

### 尚未证实（写入方与 `0x82630000` 数值来源）

- **谁把命令行字节 / `0x82630000` 写进节点字段**：未指认到文件:行:函数。
- **`0x82630000` 如何构成**：低 16 位全 0、非 ASCII；既不像字符串，也未解码出对应帧号左移/段基址。候选：坏 PTE/PDE 值被当节点指针、未初始化/悬空指针、或空闲链损坏后返回的野块。
- **布局位移为何触发**：对照侧静态分析指出，`.data` +96B 跨过 4K 边界后，`.rodata/.initrd/.bss/.stack` 整体平移 +0x1000；`.bss` 内部对象顺序/尺寸不变、平移为 4K 整数倍，镜像内地址 mod 4K 余数不变 →「全局数组变大互相踩」基本排除，真正敏感的是**任何拿绝对地址/镜像大小当边界或指针**的代码。这一点在运行时只做了布局对照（heap_base 两侧差 `0x700`），尚未追到具体被翻面的判定。

## 6. 已排除的方向（含证据）

1. **段基址 / GDT 描述符被踩**：排除。err=0、CS=0x8、DS 正常加载；野值来自内存中的节点字段，而非段寄存器/段基址拼接。
2. **第一现场是 vsnprintf / 坏 `%s` 实参**：排除（本树实测）。故障 EIP=`strcmp`，不是 `kstdio.c:45` 的 `vsnprintf`；`[ELF-DBG] proc created` 那条 printf 各实参全部合法（pdir=`0x09158000`、kstack=`0x04E1A8D4`、usrstack=`0x40010000`、entry=`0x08049000`），该行在 repro6 正常打出并存活。静态代理 ELF 上的 vsnprintf 结论系其代理镜像地址，本树复核不成立。
3. **`process_create` 各分配返回值本身非法**：排除。`proc created` 行各指针在堆/栈合法区间内；野访问来自其后的 `vfs_find`，不是创建函数主动踩野地址。
4. **同 slab 相邻对象前向溢出覆盖 N2**：排除（prev128 转储）。N2 是 obj0，前方是 slab 头（SLBA@`0x09155000`），没有同槽邻居。
5. **全局数组变大导致相邻互踩**：基本排除（对照侧位移分析 + 本树布局对照）。
6. **transcomp 压缩块作为 slab 邻居源**：排除。`tc_mgr.block_map` 是静态 `tc_mgr`（`kernel/fs/transcomp.c`），不在 slab；`comp_data` 另由 `kmalloc` 提供，非同槽邻居。
7. **早期 `0xCCCCC000` 陷阱**（#1，EIP=`0x177E5F`，kfree 附近 `mov (%eax),%eax`，current=NULL）：判为独立早期噪声，未追；不与 `0x82630000` 主链相关。
8. **页表页与 slab 页帧双重占用**：排除（第二轮运行时交集检查，见第 11 节）。75 个去重 PT 帧 × 34 个 slab 页帧交集为 0；两个受害 slab 页 `0x09133000`/`0x09155000` 均不在 PT 帧集合内。obj0 邻居里 `0x000A0F02/0x00000202` 形态数据**不是**落在该帧上的真实页表项。

## 7. 剩余怀疑面（按概率排序）与下一步最小实验

> 原「① 页表页与 slab/堆帧碰撞」已在第二轮决定性实验中**排除**，见第 11 节。

### ① kheap 主链 / slab 空闲链损坏，导致同帧重复分配（use-after-free / 同槽双发）— 概率最高

- **证据**：N2 尾部命令行像是**前一占用者残留**（节点首 64B 已被 "dev" 覆盖，64..111 留旧数据）；`kernel/mm/kheap.c:32-38` 注释自承「链损坏未定位」，分配顺序 slab→主链→24MB `kf_pool` 静态 bump 兜底。失败树 64KB 内核/用户栈退到 kf_pool（kstack=`0x04E1xxxx`，低于 heap_base `0x06133000`），对照树走主链（`0x0715FBD4`），说明失败树主链更早断裂/耗尽。
- **下一步最小实验（需给出"哪个 caller 拿了两个相同指针"的直接证据）**：临时打开 `kmem_trace`（`kernel/mm/kheap.c`），在故障点回溯上一批 `kmalloc/kfree` 的 caller；在 `slab_alloc/slab_free` 打 `caller + size + ptr`，对表 N1/N2 槽位归属与最近释放记录；核对 slab `free_map` 位与主链块头是否被二次分配。

### ② 某 128B slab/堆对象越界写路径/命令行串，跨槽覆盖节点字段 — 概率中

- **证据**：N2 字段内容是命令行/路径字符串字节；遍历 128 字节缓存内「首 64B 字符数组 + 尾部字段」的堆对象，定位写超长串的分配点。
- **候选分配面**：`initrd_vfs.c:83` priv、`vfs.c:588` symlink `private_data`、`binfmt_elf_dynamic.c:296/4096` lib/interp 缓冲、ELF/PE 加载器把 argv/path 拷进 PCB 名或堆结构的长度边界；另需排查是否存在 `vfs_node_t` 重复/陈旧 sizeof 定义导致 `memset` 清零不足。
- **下一步最小实验**：在 `vfs_create_node` 打印 `node ptr + name + 返回前 sizeof 清零长度`，与故障节点地址对表；给所有 128 档 `kmalloc` caller 打点。

### ③ 陈旧硬编码绝对地址 / 边界判断被布局翻面 — 旁支，影响面已初判非本写路径

已静态复核（本树）：

- `kernel/arch/x86/syscall.c:296`：校验 syscall 表项 `fn ∈ [0x100000, 0x1A0000)`，而本镜像 `.text` 末端已到 `0x1d5590`。落在 ≥`0x1A0000` 的 handler 会被**误拒**返回 -1；影响面是 syscall 派发正确性，**不是本次野写路径**。建议另行修正上界为链接器符号（`__text_end` 之类）而非硬编码。
- `kernel/arch/x86/kernel.c:383-384`：早期探针硬读 `0x001498A0` / `0x00149800`；`kernel/arch/x86/kperf.c:42`：符号区间按 `0x100000+i*0x1000` 硬编码；`kernel/arch/x86/kernel_core.c:30`：buddy `start_addr=0x100000`。均为绝对地址假设，布局平移后可能读错，但未见其产生野写。

## 8. 最小修复评估

- **当前不交付修复**：写入方尚未指认到代码行；在未定位写入源前动 slab/堆/页表守卫，风险高且无法证明修好。
- 若后续实验坐实 ①（主链/空闲链损坏）：需先修链一致性（块头/双向链/空闲位图），风险较大，不宜在未定位链破坏点前贸然改分配器。
- 旁支 `syscall.c:296` 硬编码上界可独立修（用链接器符号替换 `0x1A0000`），但与本次野写无关，应单独立项。
- 备注（非本次根因，见第 11 节）：惰性 PT 帧/进程 pdir 帧未回写 `mm_register_page_table_page`，但位图是主守卫、白名单仅双保险；运行时实测无帧碰撞，此项**不需要**作为本次修复项。

## 9. 清理状态

- 取证插桩位置（最终源码已回退为零改动，见 `git status`）：
  - 第一轮：`kernel/mm/paging.c` 页错误处理器顶部 OBS08 块（CR2/err/EIP/CS/ESP/pid/name/指令字节/栈 dword，前 16 次逐条）；`kernel/fs/vfs.c` `vfs_find` 循环内野指针校验 + 父节点字段/prev128 转储块。
  - 第二轮：`kernel/mm/paging.c` 新增 `obs08_pt_slab_check()`（PT/slab 帧交集自检）与 0x82630000 一次性触发；`kernel/mm/slab.c` 新增 `slab_obs08_collect()`；`kernel/mm/kheap.c` 新增 `kheap_obs08_scan()`。三处临时 `#define OBS08_DBG 1`、`paging.c` 的 `#include "serial.h"`。
- 串口原始证据：`.qemu-logs/repro1.log`…`repro6.log`（`OBS08`/`OBS08-VFS`）；`repro7.log`（PT 数组 128 截断初测）、`repro8.log`（512 去重全量交集，决定性）、`repro9.log`（kmem_trace 重复指针扫描）；构建日志 `build1.log`…`build10.log`。
- 未 push、未 merge main；主仓 `hepu-os` 未触碰。

## 10. 关键地址索引（本树 `build_v250/kernel.elf`）

| 符号/地址 | 值 |
|---|---|
| `strcmp` | `0x175FA0`（故障 EIP `0x175FA9`=+0x9） |
| `vfs_find.part.0` | `0x14E680`（返回 `0x14E755`=+0xd5） |
| `vfs_create_node` | `0x14EAE0` |
| `process_create` | `0x1A1380`（KHEAP-BIG caller `0x1A185E`） |
| `vfs_root`（静态 BSS） | `0x036C3480` |
| `kf_pool`（静态 BSS） | `0x039C2280` |
| `kmem_trace` | `0x039C0A40` |
| 堆区间 | `0x06133000`–`0x09133000` |

## 11. 第二轮决定性验证：页表页 / slab 页帧双重占用 —— 已排除

### 11.1 待验证假设

某物理帧被**同时**当作页表页（PT 表/目录帧）和 slab 对象页：页表项写入把 vnode 的 `children/next/parent/ops` 冲成表项值；N1 obj0 邻居内存的 `0x000A0F02/0x00000202` 被怀疑是落帧的真实 PTE；`0x82630000` 低 12 位全 0 也像帧号<<12 或坏 PTE 值。

### 11.2 静态登记审计（纯读代码）

`pmm.c`：`static uint32_t page_table_pages[MAX_PT_PAGES=1024]`，`mm_register_page_table_page(phys)` 追加；`is_page_table_page(page)` 扫表返回是否白名单帧。`mm_alloc_page` 判重以**位图为主**（`pmm.c:181` 先查位图位），`is_page_table_page`（`pmm.c:175`）只是保留区之后的**第二道双保险**。

`paging.c` 内帧分配与登记对照：

| 位置 | 帧用途 | 是否回写登记 |
|---|---|---|
| `:105` `paging_init` 内核目录帧 | 内核 pdir | 是（`:170`） |
| `:164` 遍历 `kernel_dir` 已存在的 PT 表 | 内核 PT 表 | 是（`:164`） |
| `:210` `get_page_entry` 惰性分配新 PT 表 | 进程/按需 PT 表 | **否** |
| `:310` `paging_create_dir` 进程页目录 | 进程 pdir | **否** |
| `:433` MMIO 毒页 / `:459` 按需数据帧 / `:497` COW 帧 | 用户数据帧（非页表） | 否（本就不需登记） |

静态上确实存在**白名单登记缺口**：`:210`、`:310` 新帧没进 `page_table_pages[]`。但二者都经 `alloc_frame()→mm_alloc_page()` 分配，位图位已置；只要位图位不被误清，`mm_alloc_page` 不会把同一帧再发给 slab。白名单缺口只有在「帧仍在用、位图位却被清掉」时才会酿成重发。

### 11.3 运行时交集检查（决定性）

方法（`obs08_pt_slab_check`，`paging.c`，`#ifdef OBS08_DBG`）：
- 收集 PT 帧：遍历 `kernel_dir`、`current_dir`、`proc_table[]` 各在用 `page_dir` 的全部 1024 个 PDE；present 项取 `frame<<12`，连同目录帧本身，**去重**后入 `pt[512]`。
- 收集 slab 帧：`slab_obs08_collect`（`slab.c`）遍历 6 个缓存的 full/partial/empty 三条链，`(uint32_t)slab & ~0xFFF` 入 `sl[128]`。
- 求交集；并单独判定受害页 `0x09133000`、`0x09155000` 是否在 PT 帧集合 / slab 集合。
- 触发：首次 `0x82630000` MMIO 陷阱时一次性执行。

### 11.4 实测串口（`.qemu-logs/repro8.log`）

```
34  [PAGING] registered 0x00000041 page table pages          ← init 白名单 65 帧
644 [PF] MMIO trap addr=0x0x82630000 -> poison page ...
646 [OBS08-PT] dirs=0x00000003 ptframes=0x0000004B slabs=0x00000022
647 [OBS08-PT] victim 0x0x09133000 not-in-pt IN-SLAB
648 [OBS08-PT] victim 0x0x09155000 not-in-pt IN-SLAB
649 [OBS08-PT] collisions=0x00000000
663 [AUTO] linuxhello done
```

- `ptframes=0x4B=75`（去重后，未触 512 上限；首轮 repro7 数组 128 被截断到 `0x80`，已扩数组去重重跑排除漏判）。
- `slabs=0x22=34`；**交集 `collisions=0`**；两个受害页都在 slab 集合、都不在 PT 帧集合。
- 白名单 init 登记 65 帧，实际走到 75 帧 → 约 10 个惰性 PT/pdir 帧未登记，但它们与 34 个 slab 页**无一重叠**。

### 11.5 结论

- **帧双重占用假设排除**：没有任何物理帧同时是页表帧和 slab 页；PTE 形态邻居数据不是真实页表项落在该帧。`0x82630000` 不是「坏 PTE 值覆写 vnode」。
- 静态白名单缺口（`:210`/`:310` 未登记）客观存在，但被位图主守卫兜住，运行时未造成重发；**不列为本次修复项**。若日后改为页表按需回收或位图与白名单脱钩，需回头补登记。
- 剩余方向回到第 7 节：① kheap 主链 / slab 空闲链损坏致同帧重复分配；② 128B 对象越界写跨槽覆盖。下一步需用 `kmem_trace` / slab alloc-free caller 打点，拿到「同一指针被两个 caller 拿到」的直接证据。

### 11.6 kmem_trace 重复指针扫描（怀疑面① 的直接证据尝试）

在交集检查同一触发点追加 `kheap_obs08_scan()`（`kheap.c`，扫 `kmem_trace` 活跃分配：跨条目查重指针、打印两个受害 slab 页上的条目；caller 地址用 `addr2line` 反查）。实测 `.qemu-logs/repro9.log`：

```
650 [OBS08-HEAP] live=0x000001E9 overflow=0x00000806
651 [OBS08-HEAP] DUP ptr=0x0x039C2294 c1=0x00177EDA c2=0x00177EDA
652 [OBS08-HEAP] vic ptr=0x09133038 caller=0x0011D6B6 size=0x00000080
653 [OBS08-HEAP] vic ptr=0x091330B8 caller=0x0014E967 size=0x00000070   ← N1
654 … 0x09133138 … 0x09133F38 均 caller=0x0014E967 size=0x00000070（步长 0x80）
683 [OBS08-HEAP] dups=0x00000001
697 [AUTO] linuxhello done
```

caller 反查（`addr2line -e build_v250/kernel.elf`）：

| caller | 符号 | 说明 |
|---|---|---|
| `0x14E967` | `vfs_create_node` | 112B(`0x70`) vnode；obj1…obj30 同属此类，槽步长 `0x80`(128B) |
| `0x11D6B6` | `sys_malloc` | obj0，128B(`0x80`)，走 `sys_malloc` 无 brk 堆时的 `kmalloc` 回退分支（`sys_mem.c:308`） |
| `0x177EDA` | `kmalloc_aligned` | DUP 条目，kf_pool 兜底区 |

判读：

- **N1=`0x091330B8` 是合法分配的 vnode**（`vfs_create_node`，112B），不是同槽双发出来的野块；其 `children=0x82630000` 是节点创建**之后**被另一路写入。
- 同一 128B slab 页是**混放**的：obj0 是 `sys_malloc` 回退的 128B 缓冲，obj1 起是 vnode。obj0 内 `0x000A0000/0x000A0F02/0x00000202/0x1A000000/0xC9A75D36` 即此前看着像 PTE 的数据，实为该用户态回退缓冲里的内容。
- 受害页 `0x09155000`（N2 "dev"）在活跃 trace 中**无条目**。注意 `overflow=0x806=2054`，512 槽位已严重淘汰早期分配，因此**单凭 trace 无法区分** N2 是「已释放仍被链住（UAF）」还是「条目被淘汰」。
- 唯一 DUP `0x039C2294` 落在 kf_pool 兜底静态区，两次 caller 均为 `kmalloc_aligned`；kf_pool 是 bump-only、不回收复用，重复更像 trace 记账/对齐 raw 指针伪重复，**不是**两个不同 caller 同槽双发的实锤。
- 本轮**未取得**「同一指针被两个不同 caller 拿到」的直接证据；怀疑面①（主链/空闲链损坏）尚未被证实，也未被排除。

### 11.7 下一步最小实验（接 11.6）

- 把 `kmem_trace` 扩成带分配/释放时间戳的环形日志（不淘汰早期 vnode），或直接在 `slab_alloc/slab_free` 打 `caller+size+ptr+槽位`，对表 N1/N2 槽位的分配/释放历史。
- 单独追 `sys_malloc` 回退的 128B 缓冲（obj0）：哪个早期进程/路径在无 brk 堆时 `malloc(128)`，缓冲内 `0x000A0F02/0x1A000000` 等字节由谁写入、是否越界写到相邻 vnode 槽。
- 复核 `vfs_node_t` 在各 TU 的 sizeof 是否一致、`vfs_create_node` 的 `memset(…,sizeof(vfs_node_t))` 是否清零到字段末尾。

### 11.8 本轮取证改动（提交前已回退，未并入根因修复）

- `kernel/mm/paging.c`（+约 82 行）：`#define OBS08_DBG 1`、`#include "serial.h"`、`obs08_pt_slab_check()`、MMIO 分支一次性触发。
- `kernel/mm/slab.c`（+约 21 行）：`#define OBS08_DBG 1`、`slab_obs08_collect()`。
- `kernel/mm/kheap.c`（+约 45 行）：`#define OBS08_DBG 1`、`kheap_obs08_scan()`。
- 三处均 `#ifdef OBS08_DBG` 隔离；未改任何分配器/页表主流程逻辑。

## 12. 第三轮：vnode use-after-free 假设 —— 毒化实验未命中，倾向"链指针原地写坏"

### 12.1 静态：三处 `kfree(node)` 摘链审计

`vfs_node_t` 首字段 `char name[64]`，`type` 正好在 offset 64（`vfs.h:7,69`）；观测到的命令行串正是从 offset 64 起，符合"槽位被整体重新占用"而非逐字节越界爬入。三处释放点（本树 `vfs.c`）：

| 位置 | 函数 | 释放前摘链 | 残留引用清理 | 静态风险 |
|---|---|---|---|---|
| `vfs.c:442-443` | `vfs_rmdir` | `remove_child(node->parent, node)` | **未清** `node->next/parent/children`；`remove_child` 返回值被忽略 | 若摘链未命中（返回 -1）仍 `kfree`，节点残留父链 → UAF |
| `vfs.c:451-452` | `vfs_unlink` | `remove_child(node->parent, node)` | 同上；`fd_table[]` 可能仍持有该 `node` | 同上，外加 fd 悬空指针 |
| `vfs.c:555-556` | `vfs_symlink` 失败回滚 | 节点尚未 `vfs_add_child`，无需摘链 | — | 安全 |

`remove_child`（`vfs.c:413-423`）只更新 `parent->children` / 兄弟 `next`，**不置空被摘节点自身的 `next/parent/children`**；且调用方都不检查其返回值。

**启动期是否真的释放过 `/dev` 节点**：本轮串口日志（`repro10.log`）中**没有任何 `vfs_unlink`/`vfs_rmdir` 调用**；`hpkg_install.c:340` 的 `vfs_unlink` 属于卸载包路径，自检未触发。即本轮 vnode 基本没走 free 路径，`/dev` 节点不是被 unlink/rmdir 释放的。

### 12.2 运行时毒化判定（`repro10.log`，一次构建 + 一次启动）

插桩（均 `#ifdef OBS08_DBG`，已确认编进 ELF：`slab_free` 内 `movl $0xdeadbeef,(%eax)`；`vfs_find` 内 `cmpl $0xdeadbeef,0x0(%ebp)`）：

- `slab.c` `slab_free()` 释放成功后，把该对象槽首 4B 写 `0xDEADBEEF`、其余按 `cache->obj_size` 填 `0xDD`。
- `vfs.c` `vfs_find` 遍历每个 `child` 时打印：地址、`name` 前两个 dword、`type`@64、`children`@92、`next`@96，并标注 `***POISON-HEAD***` / `***POISON-TYPE***`。

**结果**：

```
[OBS08-UAF] child=0x091488B8 n0=0x74786667 n1=0x2E747365 type=0x0 children=0x0 next=0x09148838
…（17 个文件节点，name 为 ASCII 文件名，type=0，children=0，next 按 0x80 递减）…
[OBS08-UAF] child=0x09148038 n0=0x656C6163 n1=0x7261646E type=0x0 children=0x0 next=0x11400F00
[OBS08-UAF] child=0x11400F00 (wild, no deref)
[OBS08-UAF] child=0x11400E80 (wild, no deref) … 0x11400000 …
[OBS08-UAF] child=0x82630000 (wild, no deref)   ← 主故障地址
[PF] MMIO trap addr=0x82630000 -> poison page ...
```

- **`POISON` 标记计数 = 0**：遍历路径上没有任何对象首 4B=`0xDEADBEEF` 或 `type=0xDDDDDDDD`。
- 判据 A（已 free 仍挂链，毒值可被遍历读到）：**未命中**。
- 判据 B（被遍历对象本体非毒值，但 `children/next` 仍是野值）：**符合**。可读节点的 `name/type/children` 自洽（ASCII 文件名、type=0、children=0），只有链指针 `next`/`children` 变野。

### 12.3 坏链形态与早期出现时点

- 一段目录链表含 17 个文件节点（`0x091488B8`…`0x09148038`，槽步长 `0x80`），末节点 `0x09148038` 的 `next=0x11400F00`；随后链走进 `0x11400F00→0x11400E80→…→0x11400000→0x82630000`。`0x11400xxx` 步长 `0x80`、落在 256MB RAM 之外（`mem_kb=0x3FDFF`≈256MB，`0x11400000`≈272MB）。
- `0x11400000` 在启动早期就已触发 MMIO 陷阱：`repro10.log:498`，位于 `[VVRAM] auto-mount failed to read MBR` 之后、`[KUNIT]` 之前，早于 linuxhello。污染在启动极早期已形成。

### 12.4 结论与保留（不把疑似写成已定位）

- **倾向判据 B**：链上 vnode 本体完好，是 `next/children` 链指针被原地写坏；不像"free 后槽位原样残留被遍历"。
- **判据 A 测试偏弱，不能据此完全排除 UAF**，两点保留：
  1. 本轮启动 vnode 未走 free（无 unlink/rmdir），毒化主要覆盖其他 slab 档；vnode 槽位是否被毒过未直接观测到。
  2. 若节点被 free 后**槽位又被复用**，毒值会被新占用者覆盖，判据 A 会漏报——这与"本体看着像活节点"并不矛盾。
- 尚未取得"同一 vnode 指针被 free 后仍被链引用"的直接证据；`0x11400xxx` / `0x82630000` 的数值来源仍未解码。

### 12.5 下一步最小实验

- 在 `slab_alloc`/`slab_free` 同时记录 `caller + size + 槽位地址 + 分配/释放序号`（不毒化、做环形日志），对表 `0x09148xxx`、`0x091330B8`、`0x09155038` 这些槽位的分配/释放历史，区分"从未释放的活节点被写坏"与"释放后复用、旧链未摘"。
- 追 `0x11400F00` 这条链的来源：它是末节点 `0x09148038` 的 `next`，上一步写入者是 `vfs_add_child`（`vfs.c:80-86`）或 mount 接管（`vfs.c:174-184`）；核对挂载/重挂载时是否把一个坏指针链挂到了目录 `children`。
- 复核 `initrd_vfs_mount` / `ext2 mount` 建树循环：`entry->name` 长度、`priv` 指针与节点字段的写入边界。

### 12.6 本轮取证改动（提交前已回退，未并入根因修复）

- `kernel/mm/slab.c`：`#define OBS08_DBG 1`，`slab_free` 成功后毒化对象槽（首 4B `0xDEADBEEF`，其余 `0xDD`）。
- `kernel/fs/vfs.c`：`#define OBS08_DBG 1`，`vfs_find` 遍历处打印 `child/name/type/children/next` 与毒值标注。
- 均 `#ifdef OBS08_DBG` 隔离；未改释放/分配主流程逻辑。串口证据：`.qemu-logs/repro10.log`，构建 `build12.log`。
