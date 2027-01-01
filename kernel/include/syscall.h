#ifndef SYSCALL_H
#define SYSCALL_H

#include <stdint.h>

/* 系统调用号 */
#define SYS_HEPU_INFO      0    /* 获取系统信息 */
#define SYS_HEPU_FP_VERIFY 1    /* 校验内核版权指纹 */
#define SYS_PRINT          2    /* 打印字符串 */
#define SYS_MALLOC         3    /* 内存分配 */
#define SYS_FREE           4    /* 内存释放 */
#define SYS_EXIT           5    /* 进程退出 */
#define SYS_YIELD          6    /* 让出CPU */
#define SYS_GETPID         7    /* 获取PID */
#define SYS_OPEN           8    /* 打开文件 */
#define SYS_READ           9    /* 读取文件 */
#define SYS_WRITE          10   /* 写入文件 */
#define SYS_CLOSE          11   /* 关闭文件 */
#define SYS_IPC_SEND       12   /* IPC发送 */
#define SYS_IPC_RECV       13   /* IPC接收 */
#define SYS_LSEEK          14   /* 文件定位 */
#define SYS_SLEEP          15   /* 睡眠(毫秒) */
#define SYS_PIPE           16   /* 创建管道 */
#define SYS_PIPE2          159  /* pipe2(fds, flags)：Linux 64 位 293 号翻译目标 */
#define SYS_SHMGET         17   /* 获取共享内存 */
#define SYS_SHMAT          18   /* 附加共享内存 */
#define SYS_KILL           19   /* 发送信号 */
#define SYS_SIGNAL         20   /* 设置信号处理 */
/* === V0.37 新增系统调用 === */
#define SYS_TIME           21   /* 获取系统时间(秒) */
#define SYS_GETTIMEOFDAY   22   /* 获取精确时间(微秒) */
#define SYS_SETTIMEOFDAY   23   /* 设置系统时间 */
#define SYS_STAT           24   /* 文件状态 */
#define SYS_FSTAT          25   /* 文件描述符状态 */
#define SYS_ACCESS         26   /* 检查文件访问权限 */
#define SYS_UNLINK         27   /* 删除文件 */
#define SYS_RENAME         28   /* 重命名文件 */
#define SYS_MKDIR          29   /* 创建目录 */
#define SYS_RMDIR          30   /* 删除目录 */
#define SYS_READDIR        31   /* 读取目录 */
#define SYS_CHMOD          32   /* 修改文件权限 */
#define SYS_CHOWN          33   /* 修改文件所有者 */
#define SYS_MOUNT          34   /* 挂载文件系统 */
#define SYS_UMOUNT         35   /* 卸载文件系统 */
#define SYS_IOCTL          36   /* 设备控制 */
#define SYS_MMAP           37   /* 内存映射 */
#define SYS_MUNMAP         38   /* 取消内存映射 */
#define SYS_MPROTECT       39   /* 内存保护 */
#define SYS_CLONE          40   /* 创建线程/进程 */
#define SYS_WAITPID        41   /* 等待进程结束 */
#define SYS_EXECVE         42   /* 执行程序 */
#define SYS_FORK           43   /* 分叉进程 */
#define SYS_NANOSLEEP      44   /* 高精度睡眠(纳秒) */
#define SYS_POLL           45   /* 多路复用IO */
#define SYS_SELECT         46   /* select IO多路复用 */
#define SYS_SOCKET         47   /* 创建socket */
#define SYS_BIND           48   /* 绑定地址 */
#define SYS_LISTEN         49   /* 监听连接 */
#define SYS_ACCEPT         50   /* 接受连接 */
#define SYS_CONNECT        51   /* 连接服务器 */
#define SYS_SEND           52   /* 发送数据 */
#define SYS_RECV           53   /* 接收数据 */
#define SYS_GETCWD         54   /* 获取当前工作目录 */
#define SYS_CHDIR          55   /* 切换工作目录 */
#define SYS_DUP            56   /* 复制文件描述符 */
#define SYS_DUP2           57   /* 复制到指定fd */
#define SYS_FCNTL          58   /* 文件控制 */
#define SYS_GETUID         59   /* 获取用户ID */
#define SYS_GETEUID        60   /* 获取有效用户ID */
#define SYS_GETGID         61   /* 获取组ID */
#define SYS_GETEGID        62   /* 获取有效组ID */
#ifndef SYS_MAX
/* ---- 赫普 OS 专属号 ---- */
#define SYS_SHMDT          63   /* 释放共享内存 (V3.77: 补 shmget 回收路径) */
#define SYS_BRK            64   /* 设置/查询进程堆顶 (V3.87: Linux brk 兼容) */
/* 64 位新增赫普 OS 硬件层（两边共用，加在 MAX 之前） */
#define SYS_GETPPID         65   /* 获取父 PID */
#define SYS_WAIT4           66   /* wait4 等待进程 (waitpid 是其子集) */
/* SYS_WAITPID = 41 已定义（syscall.h 原有），这里只补 wait4 */
#define SYS_FCHMOD          67   /* fchmod 文件描述符权限 */
#define SYS_FCHOWN          68   /* fchown 文件描述符所有者 */
#define SYS_LCHOWN          69   /* lchown 符号链接所有者 */
#define SYS_GETPGRP         70   /* 获取进程组 */
#define SYS_VFORK           71   /* vfork 性能增强分叉 */
#define SYS_SETUID          72   /* 设置 UID */
#define SYS_SETGID          73   /* 设置 GID */
#define SYS_GETRUSAGE       74   /* 资源占用统计 */
#define SYS_RT_SIGRETURN    75   /* 实时信号返回 */
#define SYS_CREAT           76   /* creat 简写 open */
#define SYS_LINK            77   /* 硬链接 */
/* SYS_SEND = 52, SYS_RECV = 53 已定义（syscall.h 原有），不重复 */
/* Linux glibc 专用号（带前缀 SYS_LNX64_，走翻译层） */
#define SYS_LNX64_SECCOMP     100
#define SYS_LNX64_DUP3        101
#define SYS_LNX64_SELECT      102
#define SYS_LNX64_MLOCK       103
#define SYS_LNX64_MADVISE     104
#define SYS_LNX64_SYSINFO     105
#define SYS_LNX64_ARCH_PRCTL  106
#define SYS_LNX64_GETDENTS    107
#define SYS_LNX64_SET_TID     108
#define SYS_LNX64_SET_ROBUST  109
#define SYS_LNX64_RSEQ        110
#define SYS_LNX64_READV       111
#define SYS_LNX64_WRITEV      112
#define SYS_LNX64_PSELECT6    113
#define SYS_LNX64_EPOLL_CREATE 114
#define SYS_LNX64_EPOLL_CTL    115
#define SYS_LNX64_EPOLL_WAIT   116
#define SYS_LNX64_EVENTFD2     117
#define SYS_LNX64_CLOCK_GETTIME 118
#define SYS_LNX64_NEWUNAME     119
#define SYS_LNX64_FUTEX        120
#define SYS_LNX64_GETRANDOM    121
#define SYS_LNX64_SIGACTION    122
#define SYS_LNX64_SIGPROCMASK  123
#define SYS_LNX64_TGKILL       124
#define SYS_LNX64_MREMAP       125
#define SYS_LNX64_PRLIMIT      126
#define SYS_LNX64_OPENAT       127
#define SYS_LNX64_READLINK     128
#define SYS_LNX64_CLOCK_GETRES 129
#define SYS_LNX64_CLOCK_NANOSLEEP 130
#define SYS_LNX64_NEWFSTATAT   131
#define SYS_LNX64_SCHED_YIELD  132
#define SYS_LNX64_SETSOCKOPT   133
#define SYS_LNX64_GETSOCKOPT   134
#define SYS_LNX64_SOCKETPAIR   135
#define SYS_LNX64_PREAD        136   /* pread64：动态链接器按偏移读 ELF 头/动态段 */
#define SYS_LNX64_CLONE3       137   /* clone3：struct clone_args；glibc 2.34+ pthread_create 首选路径 */
/* 赫普 OS 硬件层 syscall */
#define SYS_DISK_READ       222   /* 磁盘读取（硬件层） */
#define SYS_DISK_WRITE      223   /* 磁盘写入（硬件层） */
#define SYS_REBOOT          224   /* 系统重启 */
#define SYS_NET_STATS       225   /* 网络统计 */
#define SYS_MKFS            226   /* 文件系统格式化 */
#define SYS_HEPU_PS         227   /* 进程快照查询 */
#define SYS_HEPU_THREAD_EXIT 235  /* V0.57.8: 结束当前用户线程（不终止整进程） */
#define SYS_FB_DESC         229   /* framebuffer 契约: 查询可映射描述 (KERNEL_SCOPE §5-4) */
/* KERNEL_SCOPE §5-4 附: 前台所有权。acquire 把前台提交权交给调用进程并暂停
 * 内核 present, 返回可写的虚拟地址; 冲突返回 -EBUSY (0xFFFFFFF0), 不排队。
 * release 交还。owner 进程退出时内核强制回收, 不依赖用户态主动调。 */
#define SYS_FB_ACQUIRE      230
#define SYS_FB_RELEASE      231
/* §5-4 附 第 4 条: 双缓冲下 acquire 返回的是 **后台缓冲** 写权, 不是前台。
 * 后台画完之后必须调 flip 才提交(拷 back -> LFB), 这样撕裂天然不存在;
 * 单缓冲下 acquire 直接返回 LFB, 安全性依赖第 2 条(期间内核不 present)。
 * flip 只对 owner 有效; 单缓冲模式下调用 flip 返回 0 且不做任何事(已经是前台)。
 * 是否双缓冲由 SYS_FB_DESC 的 FB_DESC_FLAG_DOUBLE_BUFFERED 告知。 */
#define SYS_FB_FLIP         232
#define SYS_INPUT_POLL      236   /* P3: ring3 输入事件 (键盘 ASCII + 鼠标快照) */
#define SYS_EVENT_LOG_PULL  233 /* OPEN-05: 按 after_seq 游标拉取事件环；子命令含 RTC 日期 */
#define SYS_FSYNC           234 /* OPEN-05: 将 ext2 脏块缓存刷盘；fd 必须已打开 */
/* OPEN-05: 32/64 位 logd 发一条 UDP syslog；a1=buf a2=len a3=dst_ip a4=dst_port。
 * 240 是新增原生号：64 位表里 209 已被 SYSCALL_UMASK 占用，不能用 209 统一。 */
#define SYS_SYSLOG_SEND     240
/* OPEN-05: 32/64 位 logd 发一条 TCP syslog；a1=buf a2=len a3=dst_ip a4=dst_port。
 * 线上为 RFC6587 octet-counting：十进制字节数 + 空格 + RFC5424 报文。
 * 每次调用建一条短命连接，发送后发 FIN 并立即释放 fd，不做连接复用。 */
#define SYS_SYSLOG_TCP_SEND 241
/* OPEN-05: 64 位 logd 发一条 TLS1.2 syslog；a1=buf a2=len a3=dst_ip a4=dst_port。
 * 内核内部用 tls12_client_open/write/close 建一条短会话，证书链与主机名
 * 按 dst_ip 的点分十进制字符串校验，信任锚优先编译期、否则 /cfg/tls-ca.der。
 * 32 位没有 TLS1.2 客户端，号表不登记该入口。 */
#define SYS_SYSLOG_TLS_SEND 242
/* M67 OPEN-06: 64 位用户态邮箱。a1=无；返回 0 成功，-1 失败。
 * 必须先 create，再 send/recv；recv 为非阻塞 1=有消息 0=空 -1=错误。 */
#define SYS_IPC_QUEUE_CREATE 243
#define SYS_EXIT_GROUP      228   /* 进程组退出 */
/* ---- 原有 syscall 保持不变（用 #ifdef 保护，若已定义则跳过） ---- */
#define SYS_GFX_INIT       200   /* 初始化VGA图形模式 (V4.02: gfxtest支持) */
#define SYS_GFX_TEXT       201   /* 切换回文本模式 (V4.02: gfxtest支持) */
#define SYS_GFX_FLIP       202   /* 提交后台缓冲区到显存 (双缓冲flip) */
#define SYS_GFX_DEMO       203   /* 内核图形演示 (展示所有绘图API) */
#define SYS_WM_DEMO        204   /* 窗口管理器演示 */
#define SYS_GAME_SNAKE     205   /* 贪吃蛇游戏 */
#define SYS_GAME_TETRIS    206   /* 俄罗斯方块游戏 */
#define SYS_GAME_MINESWEEPER 207 /* 扫雷游戏 */
#define SYS_SOCKETCALL      208   /* Linux socketcall多路复用 (V6.69: BSD Socket API) */
#define SYS_SERVICE_REGISTER 210 /* 注册用户态服务 (V6.64: 微内核服务发现) */
#define SYS_SERVICE_LOOKUP   211 /* 查找用户态服务 (V6.64: 微内核服务发现) */
#define SYS_SET_PASSWORD     212 /* 设置用户密码 (V8.46) */
#define SYS_VERIFY_PASSWORD  213 /* 验证用户密码 (V8.46) */
#define SYS_SWITCH_USER      214 /* 切换用户 (V8.46) */
#define SYS_CREATE_USER      215 /* 创建用户 (V8.46) */
#define SYS_REMOVE_USER      216 /* 删除用户 (V8.46) */
#define SYS_LOCK_USER        217 /* 锁定用户 (V8.46) */
#define SYS_UNLOCK_USER      218 /* 解锁用户 (V8.46) */
#define SYS_LIST_USERS       219 /* 列出用户 (V8.46) */
#define SYS_GET_CURRENT_USER 220 /* 获取当前用户 (V8.46) */
#define SYS_GFX_3D_DEMO      221 /* 3D图形演示 (V0.9.0: P5-5硬件加速) */
#define SYS_CAP_AUDIT     237   /* 读取能力授权审计环（拒绝记录） */
#define SYS_CRASH_QUERY   238   /* 服务崩溃现场/结构化状态查询（UNIX_LESSONS §3） */
#define SYS_LNX64_STATFS   245   /* Linux 137 statfs -> 64 位 statfs 结构 */
#define SYS_LNX64_FSTATFS  246   /* Linux 138 fstatfs */
#define SYS_LNX64_PRCTL    247   /* Linux 157 prctl 子集 */
#define SYS_LNX64_UMASK    248   /* Linux 95 umask */
#define SYS_LNX64_PPOLL    249   /* Linux 271 ppoll */
#define SYS_LNX64_SHUTDOWN 250   /* Linux 48 shutdown */
#define SYS_LNX64_SENDMSG  251   /* Linux 46 sendmsg */
#define SYS_LNX64_RECVMSG  252   /* Linux 47 recvmsg */
#define SYS_ACCEPT4        253   /* accept4(fd, addr, len, flags)：Linux 64 位 288 号翻译目标 */
#define SYS_SHM_CREATE     254   /* K0: 64 位共享内存段创建，返回段 id */
#define SYS_SHM_ATTACH     255   /* K0: 64 位共享内存段映射到当前进程，返回虚拟地址 */
/* SysV 共享内存 64 位 Linux ABI：Linux 29/30/31 -> 翻译到这里（Xorg XShm 需要） */
#define SYS_LNX64_SHMGET   256
#define SYS_LNX64_SHMAT    257
#define SYS_LNX64_SHMCTL   258
#define SYS_LNX64_MSYNC    259   /* C4: Linux msync(2)，共享文件映射写回 */
#define SYS_SHM_RELEASE    260   /* K2: 释放 SHM 段映射；owner 释放且无其他映射时回收段 */
#define SYS_SYSTEM_STATUS  261   /* S3a: 64 位桌面实时状态（电池/音频/网络）与音量静音控制 */
#define SYS_POWER_ACTION   262   /* S3a: 64 位桌面电源动作（关机/重启，仅 udesk64） */
#define SYS_TASK_SNAPSHOT  263   /* S3d-1: 64 位 ring3 用户进程快照（Tasks） */
#define SYS_TASK_KILL      264   /* S3d-1: 受控结束用户进程（仅 tasks_gui） */
#define SYS_AUTH           265   /* S3b: 桌面锁屏/登录/首启账户（状态只读，校验/创建仅 udesk64） */
#define SYS_DISPLAY        266   /* S3c: 64 位 ring3 显示信息（当前模式/色深/EDID/DPI/模式表） */
#define SYS_SYSTOOLS       267   /* S3d-2: 64 位 ring3 系统工具（设备/磁盘/日志/注册表/时钟） */
#define SYS_WEATHER_FETCH  268   /* S3e-2: 64 位 ring3 受控联网天气拉取（仅 weatherd） */
#define SYS_TASK_SAMPLE    269   /* P1-4: Tasks 系统 CPU/MEM/RX/TX 原始采样（只读） */
#define SYS_DRIVER_REPO_FETCH 270 /* P3: 64 位 ring3 受控驱动仓库索引拉取（仅 drvupd） */
#define SYS_MAX            271
#endif

/* 不受上面 ifndef 分支影响：保证号表两端一致 */
#ifndef SYS_CRASH_QUERY
#define SYS_CRASH_QUERY   238
#endif

/* 初始化系统调用 */
void syscall_init(void);

/* 系统调用处理函数 */
uint32_t syscall_handler(uint32_t num, uint32_t arg1, uint32_t arg2,
                         uint32_t arg3, uint32_t arg4);

#endif /* SYSCALL_H */
