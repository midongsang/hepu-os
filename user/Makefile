# ============================================================================
# 赫普OS 64位 - 用户态程序Makefile
# 编译独立ELF64用户程序
# ============================================================================

# 默认目标显式指定为 all。
# 不用靠「文件里第一个目标」：all 定义在文件末尾（变量展开时机所限），
# 若不显式指定，默认目标会变成第一个出现的具体目标（linux_pie_demo.elf），
# `make` 就只构建那一个，看着成功、产物却缺一大半。
.DEFAULT_GOAL := all

USER_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
BUILD_DIR := $(USER_DIR)build

# 编译器
CC := gcc
LD := ld
OBJCOPY := objcopy
AR := ar

# 编译选项（用户态ELF64）
CFLAGS := -m64 -march=x86-64 -mtune=generic -ffreestanding -fcf-protection=none -fno-pic -fno-pie -fno-stack-protector \
          -fno-builtin -nostdlib -nodefaultlibs -O2 -Wall -Wextra -MMD -MP \
          -I$(USER_DIR)../kernel/include -I$(USER_DIR) -I$(USER_DIR)libhepuui/include
ifeq ($(LOGD64_PROBE),1)
CFLAGS += -DHEPU_LOGD64_PROBE
endif
LDFLAGS := -m elf_x86_64 -nostdlib -static

# 链接脚本（用户态地址空间：0x400000）
LDSCRIPT := $(USER_DIR)user.ld

# 源文件
SRCS := hello.c shell.c forktest.c

# 目标
TARGETS := $(BUILD_DIR)/hello.elf $(BUILD_DIR)/shell.elf $(BUILD_DIR)/forktest.elf \
           $(BUILD_DIR)/sec_test.elf $(BUILD_DIR)/comptest.elf \
           $(BUILD_DIR)/ps.elf \
           $(BUILD_DIR)/clone_test.elf $(BUILD_DIR)/clone_stress.elf $(BUILD_DIR)/ipc_client.elf $(BUILD_DIR)/fbdesc.elf \
           $(BUILD_DIR)/udesk64.elf \
           $(BUILD_DIR)/libhepuui.a \
           $(BUILD_DIR)/desk_compositor.elf \
           $(BUILD_DIR)/hello-gui.elf \
           $(BUILD_DIR)/calculator_gui.elf \
           $(BUILD_DIR)/statprobe.elf \
           $(BUILD_DIR)/dup_test.elf \
           $(BUILD_DIR)/sys04b_test.elf \
           $(BUILD_DIR)/swap_test.elf \
           $(BUILD_DIR)/memstress.elf \
           $(BUILD_DIR)/wait4_test.elf \
           $(BUILD_DIR)/select_test.elf \
           $(BUILD_DIR)/time_test.elf \
           $(BUILD_DIR)/sig_test.elf \
           $(BUILD_DIR)/fork_sig_test.elf \
           $(BUILD_DIR)/fdstress.elf \
           $(BUILD_DIR)/mmprobe.elf \
           $(BUILD_DIR)/rwprobe.elf \
           $(BUILD_DIR)/epolltest.elf \
           $(BUILD_DIR)/vfsprobe.elf \
           $(BUILD_DIR)/s4getdents.elf \
           $(BUILD_DIR)/credtest.elf \
           $(BUILD_DIR)/sec_h0_probe.elf \
           $(BUILD_DIR)/sec_h0_stack.elf \
           $(BUILD_DIR)/sec_h0_data.elf \
           $(BUILD_DIR)/sec_h3_textwrite.elf \
           $(BUILD_DIR)/fbsyn.elf \
           $(BUILD_DIR)/install64.elf \
           $(BUILD_DIR)/socket_test64.elf \
           $(BUILD_DIR)/netpoll_test64.elf \
           $(BUILD_DIR)/sockopt_test64.elf \
           $(BUILD_DIR)/nbconn_test64.elf \
           $(BUILD_DIR)/tcp_robust_test64.elf \
           $(BUILD_DIR)/errno_test64.elf \
           $(BUILD_DIR)/vfs_test64.elf \
           $(BUILD_DIR)/p15_mount_test.elf \
           $(BUILD_DIR)/logd.elf \
           $(BUILD_DIR)/weatherd.elf \
           $(BUILD_DIR)/drvupd.elf \
           $(BUILD_DIR)/resident.elf \
           $(BUILD_DIR)/net6_test64.elf \
           $(BUILD_DIR)/net6_wire_srv64.elf \
           $(BUILD_DIR)/net6_wire_cli64.elf

# 全量构建目标：原生用户程序 + Linux 兼容层 PIE 测试程序 + 历史测试程序（SEC-12）
# 注意：真正的 all 目标在**文件末尾**定义 —— GNU Make 在**读取规则时**就展开
#       规则里的变量引用，若这里就写 $(LEGACY_TARGETS)，而它的定义在文件后面，
#       展开结果会是空 ⇒ legacy 那批程序根本不会被构建（`make` 看着成功，
#       产物却缺一大半）。故此处仅留注释，实体见文件末尾。
# all: $(TARGETS) $(PIE_DEMO) $(PIE_PROBE) $(LEGACY_TARGETS)

# ---------------------------------------------------------------------------
# Linux 兼容层测试程序（用宿主 gcc/glibc 编译成 PIE，链接基址=0）
# 验证「加载偏置 + Linux 号表翻译」这条兼容路径。
# 宿主没有 gcc -static-pie 时静默跳过（不阻塞原生构建）。
# ---------------------------------------------------------------------------
PIE_DEMO_DIR := $(USER_DIR)apps/linux_pie_demo
PIE_DEMO := $(PIE_DEMO_DIR)/linux_pie_demo.elf

$(PIE_DEMO): $(PIE_DEMO_DIR)/linux_pie_demo.c
	@if gcc -static-pie -O2 -o $@ $< 2>/dev/null; then \
		echo "Built Linux PIE demo: $@"; \
	else \
		echo "SKIP: host gcc lacks -static-pie (Linux PIE demo not built)"; \
	fi

# ---------------------------------------------------------------------------
# freestanding static-PIE 探针（无 libc，只用裸 syscall）
# 用途：把「内核侧是否正确」与「glibc 自身的 TLS/自重定位问题」隔离开 ——
# 探针只要能跑通，说明加载偏置 + R_X86_64_RELATIVE + 初始栈 auxv 都是对的。
# ---------------------------------------------------------------------------
PIE_PROBE_DIR := $(USER_DIR)apps/pie_probe
PIE_PROBE := $(PIE_PROBE_DIR)/pie_probe.elf

$(PIE_PROBE): $(PIE_PROBE_DIR)/pie_probe.c
	@if gcc -static-pie -nostdlib -fno-stack-protector \
	     -fno-asynchronous-unwind-tables -O2 -Wl,-e,_start \
	     -o $@ $< 2>/dev/null; then \
		echo "Built PIE probe: $@"; \
	else \
		echo "SKIP: host gcc lacks -static-pie (PIE probe not built)"; \
	fi

.PHONY: all clean pie

pie: $(PIE_DEMO) $(PIE_PROBE)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: $(USER_DIR)/%.c $(USER_DIR)/ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# 关键门禁探针显式依赖共享 ulib.h：否则改 printf/puts 后 make 不会重编，
# 门禁仍跑旧 ELF，出现“源码已修、串口仍旧”的假象。
$(BUILD_DIR)/forktest.o: $(USER_DIR)/ulib.h
$(BUILD_DIR)/clone_stress.o: $(USER_DIR)/ulib.h
$(BUILD_DIR)/shell.o: $(USER_DIR)/ulib.h
$(BUILD_DIR)/resident.o: $(USER_DIR)/ulib.h

$(BUILD_DIR)/hello.elf: $(BUILD_DIR)/hello.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

$(BUILD_DIR)/shell.elf: $(BUILD_DIR)/shell.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

$(BUILD_DIR)/forktest.elf: $(BUILD_DIR)/forktest.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# sec_test：用户地址访问安全回归（SEC-01）
$(BUILD_DIR)/sec_test.elf: $(BUILD_DIR)/sec_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# comptest：Linux 号表兼容测试（源码在 user/apps/，带 NT_GNU_ABI_TAG 标记）
$(BUILD_DIR)/comptest.o: $(USER_DIR)apps/comptest.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/comptest.elf: $(BUILD_DIR)/comptest.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# ps: 进程列表
$(BUILD_DIR)/ps.o: $(USER_DIR)apps/ps.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/ps.elf: $(BUILD_DIR)/ps.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<

# fbsyn: §5-4 用户态合成实测（acquire -> 画 -> flip -> release）
$(BUILD_DIR)/fbsyn.o: $(USER_DIR)apps/fbsyn.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/fbsyn.elf: $(BUILD_DIR)/fbsyn.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# install64: 系统安装向导（OPEN-04）
$(BUILD_DIR)/install64.o: $(USER_DIR)apps/install64/install64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/install64.elf: $(BUILD_DIR)/install64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# logd: OPEN-05 非驻留事件日志 worker（内核周期拉起，单次批量拉取后退出）
$(BUILD_DIR)/logd.o: $(USER_DIR)apps/logd/logd.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/logd.elf: $(BUILD_DIR)/logd.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# weatherd: S3e-2 非驻留联网天气 worker（desk_shell 按间隔拉起，单次拉取后退出）
$(BUILD_DIR)/weatherd.o: $(USER_DIR)apps/weatherd/weatherd.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/weatherd.elf: $(BUILD_DIR)/weatherd.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# drvupd: P3 非驻留驱动仓库检查 worker（desk_shell 单次拉起，拉取后退出）
$(BUILD_DIR)/drvupd.o: $(USER_DIR)apps/drvupd/drvupd.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/drvupd.elf: $(BUILD_DIR)/drvupd.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

$(BUILD_DIR)/clone_test.o: $(USER_DIR)apps/clone_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/clone_test.elf: $(BUILD_DIR)/clone_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

$(BUILD_DIR)/clone_stress.o: $(USER_DIR)apps/clone_stress.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/clone_stress.elf: $(BUILD_DIR)/clone_stress.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# M67 OPEN-06：双客户端并发 IPC 邮箱探针
$(BUILD_DIR)/ipc_client.o: $(USER_DIR)apps/ipc_client.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/ipc_client.elf: $(BUILD_DIR)/ipc_client.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# fbdesc：framebuffer 契约探针（KERNEL_SCOPE §5-4）
$(BUILD_DIR)/fbdesc.o: $(USER_DIR)apps/fbdesc.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
# statprobe：struct stat 布局探针（TECH_DEBT_ROUTE §5-5 第 2 批前置）
$(BUILD_DIR)/statprobe.o: $(USER_DIR)apps/statprobe.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/statprobe.elf: $(BUILD_DIR)/statprobe.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"


# P0-4: dup/dup2/dup3/fcntl 最小语义探针
$(BUILD_DIR)/dup_test.o: $(USER_DIR)apps/dup_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/dup_test.elf: $(BUILD_DIR)/dup_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# SYS-04b: link/readlink/mlock/madvise/sigprocmask/prlimit64 长尾探针
$(BUILD_DIR)/sys04b_test.o: $(USER_DIR)apps/sys04b_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/sys04b_test.elf: $(BUILD_DIR)/sys04b_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# P1-4: swap 换出/换入与 mlock 锁定位探针
$(BUILD_DIR)/swap_test.o: $(USER_DIR)apps/swap_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/swap_test.elf: $(BUILD_DIR)/swap_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# P1-4: 30 分钟自然内存压力探针
$(BUILD_DIR)/memstress.o: $(USER_DIR)apps/memstress.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/memstress.elf: $(BUILD_DIR)/memstress.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# P0-5: time/gettimeofday/clock_gettime/clock_nanosleep 探针
$(BUILD_DIR)/time_test.o: $(USER_DIR)apps/time_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/time_test.elf: $(BUILD_DIR)/time_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# P0-4b: rt_sigreturn / sa_restorer 闭环探针
$(BUILD_DIR)/sig_test.o: $(USER_DIR)apps/sig_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/sig_test.elf: $(BUILD_DIR)/sig_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# SYS-06: fork 子进程独立 getpid + 父→子 SIGUSR1
$(BUILD_DIR)/fork_sig_test.o: $(USER_DIR)apps/fork_sig_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/fork_sig_test.elf: $(BUILD_DIR)/fork_sig_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# fdstress：fd 表并发复用用例（TECH_DEBT_ROUTE §5-5 第 3 批前置）
$(BUILD_DIR)/fdstress.o: $(USER_DIR)apps/fdstress.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/fdstress.elf: $(BUILD_DIR)/fdstress.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# mmprobe：mmap/munmap/mprotect 边界用例（TECH_DEBT_ROUTE §5-5 第 4 批前置）
$(BUILD_DIR)/mmprobe.o: $(USER_DIR)apps/mmprobe.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/mmprobe.elf: $(BUILD_DIR)/mmprobe.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# rwprobe：read/write 语义用例（TECH_DEBT_ROUTE §5-5 第 5 批前置）
$(BUILD_DIR)/rwprobe.o: $(USER_DIR)apps/rwprobe.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/rwprobe.elf: $(BUILD_DIR)/rwprobe.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

$(BUILD_DIR)/fbdesc.elf: $(BUILD_DIR)/fbdesc.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# P3/K2: 64 位用户桌面。
# K2.0 起 /bin/udesk64.elf 改为多窗口用户态桌面 shell（desk_shell.c）；
# 旧 udesk32.c+udesk_wm.c 的窗口管理演示保留为 udesk-demo64.elf 供历史对照。
$(BUILD_DIR)/udesk64.o: $(USER_DIR)apps/udesk32/udesk32.c $(USER_DIR)apps/udesk32/udesk_wm.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -DHEPU_UDESK_64 -c $< -o $@

$(BUILD_DIR)/udesk_wm64.o: $(USER_DIR)apps/udesk32/udesk_wm.c $(USER_DIR)apps/udesk32/udesk_wm.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/udesk-demo64.elf: $(BUILD_DIR)/udesk64.o $(BUILD_DIR)/udesk_wm64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $(BUILD_DIR)/udesk64.o $(BUILD_DIR)/udesk_wm64.o
	@echo "Built user ELF: $@"

$(BUILD_DIR)/desk_shell.o: $(USER_DIR)apps/desk_shell/desk_shell.c \
                           $(USER_DIR)apps/desk_shell/wp_png.h \
                           $(USER_DIR)apps/desk_shell/wp_jpeg.h \
                           $(USER_DIR)apps/desk_shell/oobe_ui.h \
                           $(USER_DIR)../kernel/include/hepu_auth.h \
                           $(USER_DIR)libhepuui/include/hepu/desk.h \
                           $(USER_DIR)libhepuui/include/hepu/hpdesk_icons_data.h $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/wp_png.o: $(USER_DIR)apps/desk_shell/wp_png.c $(USER_DIR)apps/desk_shell/wp_png.h $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/wp_jpeg.o: $(USER_DIR)apps/desk_shell/wp_jpeg.c $(USER_DIR)apps/desk_shell/wp_jpeg.h $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/wp_jpeg_stb.o: $(USER_DIR)apps/desk_shell/wp_jpeg_stb.c $(USER_DIR)../third_party/stb/stb_image.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -Wno-unused-parameter -I$(USER_DIR).. -c $< -o $@

$(BUILD_DIR)/oobe_ui.o: $(USER_DIR)apps/desk_shell/oobe_ui.c $(USER_DIR)apps/desk_shell/oobe_ui.h \
                        $(USER_DIR)../kernel/include/hepu_auth.h \
                        $(USER_DIR)libhepuui/include/hepu/desk.h $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/udesk64.elf: $(BUILD_DIR)/desk_shell.o $(BUILD_DIR)/wp_png.o $(BUILD_DIR)/wp_jpeg.o $(BUILD_DIR)/wp_jpeg_stb.o $(BUILD_DIR)/oobe_ui.o $(BUILD_DIR)/libhepuui.a $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $(BUILD_DIR)/desk_shell.o $(BUILD_DIR)/wp_png.o $(BUILD_DIR)/wp_jpeg.o $(BUILD_DIR)/wp_jpeg_stb.o $(BUILD_DIR)/oobe_ui.o $(BUILD_DIR)/libhepuui.a
	@echo "Built user ELF: $@"

# pipe test
$(BUILD_DIR)/pipe_test.o: $(USER_DIR)apps/pipe_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/pipe_test.elf: $(BUILD_DIR)/pipe_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# SYS-01 socket loopback 验收探针
$(BUILD_DIR)/socket_test64.o: $(USER_DIR)apps/socket_test64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/socket_test64.elf: $(BUILD_DIR)/socket_test64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# P0-1: 64 位 socket select/poll 可读写事件探针（fd 高段 256..1023）
$(BUILD_DIR)/netpoll_test64.o: $(USER_DIR)apps/netpoll_test64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/netpoll_test64.elf: $(BUILD_DIR)/netpoll_test64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# P0-2: 64 位 BSD socket API 补全探针（shutdown/sockopt/accept4/getsockname）
$(BUILD_DIR)/sockopt_test64.o: $(USER_DIR)apps/sockopt_test64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/sockopt_test64.elf: $(BUILD_DIR)/sockopt_test64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# P0-2: 非阻塞 connect 探针（真实 e1000/slirp；需宿主 10.0.2.2:18082 服务）
$(BUILD_DIR)/nbconn_test64.o: $(USER_DIR)apps/nbconn_test64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/nbconn_test64.elf: $(BUILD_DIR)/nbconn_test64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# P0-4: socket 失败错误码 Linux errno 映射探针
$(BUILD_DIR)/errno_test64.o: $(USER_DIR)apps/errno_test64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/errno_test64.elf: $(BUILD_DIR)/errno_test64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# P0-3: TCP 健壮性探针（真实 e1000 + 可注入丢包/乱序/RST/ICMP 的以太网模拟器）
$(BUILD_DIR)/tcp_robust_test64.o: $(USER_DIR)apps/tcp_robust_test64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/tcp_robust_test64.elf: $(BUILD_DIR)/tcp_robust_test64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# 64 位 IPv6 socket 探针（::1 本机 UDPv6/TCPv6）
$(BUILD_DIR)/net6_test64.o: $(USER_DIR)apps/net6_test64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/net6_test64.elf: $(BUILD_DIR)/net6_test64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# 双机真实以太网 IPv6 线路线路探针（UDPv6 + TCPv6，配对 QEMU -netdev socket）
$(BUILD_DIR)/net6_wire_srv64.o: $(USER_DIR)apps/net6_wire64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -DROLE_SERVER -c $< -o $@
$(BUILD_DIR)/net6_wire_srv64.elf: $(BUILD_DIR)/net6_wire_srv64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
$(BUILD_DIR)/net6_wire_cli64.o: $(USER_DIR)apps/net6_wire64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/net6_wire_cli64.elf: $(BUILD_DIR)/net6_wire_cli64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# OPEN-06 常驻用户态调度 spike 探针（永不退出，仅测试 AP 上用户态常驻）
$(BUILD_DIR)/resident.o: $(USER_DIR)apps/resident/resident.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/resident.elf: $(BUILD_DIR)/resident.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# OPEN-08 第二 ext2 mount(2) 探针
$(BUILD_DIR)/p15_mount_test.o: $(USER_DIR)apps/p15_mount_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/p15_mount_test.elf: $(BUILD_DIR)/p15_mount_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# VFS open/mount 64 位验收探针
$(BUILD_DIR)/vfs_test64.o: $(USER_DIR)apps/vfs_test64.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/vfs_test64.elf: $(BUILD_DIR)/vfs_test64.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# epolltest：epoll/eventfd2/pselect6 最小语义探针（B 段验收）
$(BUILD_DIR)/epolltest.o: $(USER_DIR)apps/epolltest.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/epolltest.elf: $(BUILD_DIR)/epolltest.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"
	@ls -lh $@

# vfsprobe：VFS64 伪设备后端探针（P3-6 解耦验收）
$(BUILD_DIR)/vfsprobe.o: $(USER_DIR)apps/vfsprobe.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/vfsprobe.elf: $(BUILD_DIR)/vfsprobe.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# s4getdents：P4/S4 非根目录 getdents 用户态探针
$(BUILD_DIR)/s4getdents.o: $(USER_DIR)apps/s4getdents.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/s4getdents.elf: $(BUILD_DIR)/s4getdents.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# credtest：SEC-04 非 root/无能力位用户态裸盘闸负向探针
$(BUILD_DIR)/credtest.o: $(USER_DIR)apps/credtest.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/credtest.elf: $(BUILD_DIR)/credtest.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# H0：安全基线负向探针（文件权限 / MAP_PHYS / 栈与 .data 执行）
$(BUILD_DIR)/sec_h0_probe.o: $(USER_DIR)apps/sec_h0_probe.c $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD_DIR)/sec_h0_probe.elf: $(BUILD_DIR)/sec_h0_probe.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

$(BUILD_DIR)/sec_h0_stack.o: $(USER_DIR)apps/sec_h0_probe.c $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -DH0_MODE_STACK -c $< -o $@
$(BUILD_DIR)/sec_h0_stack.elf: $(BUILD_DIR)/sec_h0_stack.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

$(BUILD_DIR)/sec_h0_data.o: $(USER_DIR)apps/sec_h0_probe.c $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -DH0_MODE_DATA -c $< -o $@
$(BUILD_DIR)/sec_h0_data.elf: $(BUILD_DIR)/sec_h0_data.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

$(BUILD_DIR)/sec_h3_textwrite.o: $(USER_DIR)apps/sec_h0_probe.c $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -DH0_MODE_TEXTWRITE -c $< -o $@
$(BUILD_DIR)/sec_h3_textwrite.elf: $(BUILD_DIR)/sec_h3_textwrite.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# ===========================================================================
# SEC-12: 历史测试程序补源码 —— 让镜像**完全**可从源码重建
# ----------------------------------------------------------------------------
# 背景：v0.33 之前，user/build/ 下有一批没有源码的历史测试二进制
#       （hello_static / hello_linux / hello2 / hello3 / hello4 / hello_c2 /
#         dynhello / dynhello2 / glibc_test / hello_libc / libtest / libtest2）。
#       它们散在镜像里，构建不可重现 —— 改一个字节都没法重做。
#       v0.33 已通过反汇编 + 寄存器转储把每个程序的语义逐条还原，
#       源码见 user/apps/legacy/。
#
# 两类构建方式：
#   ① freestanding Linux ABI 程序 —— 裸 syscall，不链 libc，
#      链接地址必须落在 Hepu 用户窗口 [0x40000000,0x80000000) 内，
#      否则内核按设计拒绝（ET_EXEC 的绝对地址烧在代码里，搬不动）。
#   ② glibc 静态程序 / 共享库 —— 用宿主 gcc 编译。
# ===========================================================================
LEGACY_DIR   := $(USER_DIR)apps/legacy
LEGACY_BUILD := $(BUILD_DIR)/legacy

# --- ① freestanding Linux ABI 程序（裸 syscall） -------------------------
LEGACY_FREESTANDING := \
	$(LEGACY_BUILD)/hello_static.elf \
	$(LEGACY_BUILD)/hello_linux.elf \
	$(LEGACY_BUILD)/hello2.elf \
	$(LEGACY_BUILD)/hello3.elf \
	$(LEGACY_BUILD)/hello4.elf \
	$(LEGACY_BUILD)/hello_c2.elf \
	$(LEGACY_BUILD)/crash_jump.elf

# 链接地址表：全部在用户窗口内。
# 关键：.note.ABI-tag 段必须**显式**放到窗口内 ——
#   ld 默认把 note 段放在 text 之前的低地址（实测落在 0x400000），
#   而内核 elf64_link_base() 取的是**最低 PT_LOAD 的 p_vaddr**，
#   于是 link_base < UWIN_START(0x40000000) ⇒ ET_EXEC 被判「链接在窗口外」而拒绝。
#   所以这里用 --section-start 把 note 钉在 0x40001000，text 放在 0x40002000，
#   两者都在用户窗口内。
LEGACY_NOTE_ADDR := 0x40001000
LEGACY_ADDR_hello_static := 0x40002000
LEGACY_ADDR_hello_linux  := 0x40002000
LEGACY_ADDR_hello2       := 0x40002000
LEGACY_ADDR_hello3       := 0x40002000
LEGACY_ADDR_hello4       := 0x40002000
LEGACY_ADDR_hello_c2     := 0x40002000
LEGACY_ADDR_crash_jump   := 0x40002000

# $(1)=目标名 $(2)=链接地址
define LEGACY_FS_RULE
$(LEGACY_BUILD)/$(1).elf: $(LEGACY_DIR)/$(1).c $(LEGACY_DIR)/common_linux_abi.h | $(LEGACY_BUILD)
	$(CC) $(CFLAGS) -c $$< -o $(LEGACY_BUILD)/$(1).o
	$(LD) $(LDFLAGS) -Ttext=$(2) --section-start=.note.ABI-tag=$(LEGACY_NOTE_ADDR) \
	      -e _start -o $$@ $(LEGACY_BUILD)/$(1).o
	@echo "Built legacy ELF: $$@"
endef

$(eval $(call LEGACY_FS_RULE,hello_static,$(LEGACY_ADDR_hello_static)))
$(eval $(call LEGACY_FS_RULE,hello_linux,$(LEGACY_ADDR_hello_linux)))
$(eval $(call LEGACY_FS_RULE,hello2,$(LEGACY_ADDR_hello2)))
$(eval $(call LEGACY_FS_RULE,hello3,$(LEGACY_ADDR_hello3)))
$(eval $(call LEGACY_FS_RULE,hello4,$(LEGACY_ADDR_hello4)))
$(eval $(call LEGACY_FS_RULE,hello_c2,$(LEGACY_ADDR_hello_c2)))
$(eval $(call LEGACY_FS_RULE,crash_jump,$(LEGACY_ADDR_crash_jump)))

# --- ② glibc 静态程序 ----------------------------------------------------
# 历史二进制是 ET_EXEC @ 0x400000 —— 落在用户窗口 [0x40000000,0x80000000)
# **之外**，内核按设计直接拒绝（绝对地址烧在代码里，搬不动）。
# 改用 -static-pie（ET_DYN）后，内核会把它加载到兼容程序区
# [0x50000000,0x60000000)，与 linux_pie_demo 走同一条已验证的路径。
LEGACY_GLIBC := \
	$(LEGACY_BUILD)/glibc_test.elf \
	$(LEGACY_BUILD)/hello_libc.elf

$(LEGACY_BUILD)/glibc_test.elf: $(LEGACY_DIR)/glibc_test.c | $(LEGACY_BUILD)
	@if $(CC) -static-pie -O2 -o $@ $< 2>/dev/null; then \
		echo "Built legacy ELF: $@"; \
	else \
		echo "SKIP: host gcc lacks -static-pie ($@)"; \
	fi

$(LEGACY_BUILD)/hello_libc.elf: $(LEGACY_DIR)/hello_libc.c | $(LEGACY_BUILD)
	@if $(CC) -static-pie -O2 -o $@ $< 2>/dev/null; then \
		echo "Built legacy ELF: $@"; \
	else \
		echo "SKIP: host gcc lacks -static-pie ($@)"; \
	fi

# --- ③ 共享库 + 动态链接程序 --------------------------------------------
# 共享库链在 0x60000000（用户窗口的「库区」），与历史二进制一致。
# 动态程序依赖 PT_INTERP —— HepuOS 当前**不支持**动态链接器加载，
# 这两个程序在内核上会被 exec 拒绝；保留它们是为了让历史资产可重建。
LEGACY_SHARED := \
	$(LEGACY_BUILD)/libtest.so \
	$(LEGACY_BUILD)/libtest2.so

$(LEGACY_BUILD)/libtest.so: $(LEGACY_DIR)/libtest.c | $(LEGACY_BUILD)
	$(CC) -shared -fPIC -O2 -Wl,-soname,libtest.so \
	      -Wl,-Ttext-segment=0x60000000 -o $@ $<
	@echo "Built legacy shared lib: $@"

$(LEGACY_BUILD)/libtest2.so: $(LEGACY_DIR)/libtest2.c | $(LEGACY_BUILD)
	$(CC) -shared -fPIC -O2 -Wl,-soname,libtest2.so \
	      -Wl,-Ttext-segment=0x60000000 -o $@ $<
	@echo "Built legacy shared lib: $@"

LEGACY_DYNAMIC := \
	$(LEGACY_BUILD)/dynhello.elf \
	$(LEGACY_BUILD)/dynhello2.elf

$(LEGACY_BUILD)/dynhello.elf: $(LEGACY_DIR)/dynhello.c $(LEGACY_BUILD)/libtest.so | $(LEGACY_BUILD)
	$(CC) -O2 -L$(LEGACY_BUILD) -Wl,-rpath,$(LEGACY_BUILD) -o $@ $< -l:libtest.so
	@echo "Built legacy ELF: $@"

$(LEGACY_BUILD)/dynhello2.elf: $(LEGACY_DIR)/dynhello2.c $(LEGACY_BUILD)/libtest2.so | $(LEGACY_BUILD)
	$(CC) -O2 -nostartfiles -L$(LEGACY_BUILD) -Wl,-rpath,$(LEGACY_BUILD) -o $@ $< -l:libtest2.so
	@echo "Built legacy ELF: $@"


# ---------------------------------------------------------------------------
# K0/K1: libhepuui + 用户态合成器 + hello-gui + calculator_gui
# ---------------------------------------------------------------------------
LIBHEPUUI_DIR := $(USER_DIR)libhepuui
$(BUILD_DIR)/libhepuui.a: $(LIBHEPUUI_DIR)/src/desk_client.c $(LIBHEPUUI_DIR)/src/ui_draw.c \
                          $(LIBHEPUUI_DIR)/src/ui_lang.c $(LIBHEPUUI_DIR)/src/ui_lang_catalog.h \
                          $(LIBHEPUUI_DIR)/src/ui_ime.c $(LIBHEPUUI_DIR)/src/ui_ime_cfg.c \
                          $(LIBHEPUUI_DIR)/src/ui_display_cfg.c $(LIBHEPUUI_DIR)/src/ui_color_cfg.c \
                          $(LIBHEPUUI_DIR)/src/ui_cursor_modern.c \
                          $(LIBHEPUUI_DIR)/src/ui_cursor_modern_data.c \
                          $(USER_DIR)../kernel/arch/x86_64/cursor_modern.h \
                          $(USER_DIR)../kernel/shared/ime/ime_data.c $(USER_DIR)../kernel/shared/ime/ime_data_table.c \
                          $(LIBHEPUUI_DIR)/include/hepu/desk.h $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $(LIBHEPUUI_DIR)/src/desk_client.c -o $(BUILD_DIR)/desk_client.o
	$(CC) $(CFLAGS) -c $(LIBHEPUUI_DIR)/src/ui_draw.c -o $(BUILD_DIR)/ui_draw.o
	$(CC) $(CFLAGS) -c $(LIBHEPUUI_DIR)/src/ui_lang.c -o $(BUILD_DIR)/ui_lang.o
	$(CC) $(CFLAGS) -c $(LIBHEPUUI_DIR)/src/ui_ime.c -o $(BUILD_DIR)/ui_ime.o
	$(CC) $(CFLAGS) -c $(LIBHEPUUI_DIR)/src/ui_ime_cfg.c -o $(BUILD_DIR)/ui_ime_cfg.o
	$(CC) $(CFLAGS) -c $(LIBHEPUUI_DIR)/src/ui_display_cfg.c -o $(BUILD_DIR)/ui_display_cfg.o
	$(CC) $(CFLAGS) -c $(LIBHEPUUI_DIR)/src/ui_color_cfg.c -o $(BUILD_DIR)/ui_color_cfg.o
	$(CC) $(CFLAGS) -I$(USER_DIR)../kernel/arch/x86_64 -c $(LIBHEPUUI_DIR)/src/ui_cursor_modern.c -o $(BUILD_DIR)/ui_cursor_modern.o
	$(CC) $(CFLAGS) -I$(USER_DIR)../kernel/arch/x86_64 -c $(LIBHEPUUI_DIR)/src/ui_cursor_modern_data.c -o $(BUILD_DIR)/ui_cursor_modern_data.o
	$(CC) $(CFLAGS) -c $(USER_DIR)../kernel/shared/ime/ime_data.c -o $(BUILD_DIR)/ui_ime_data.o
	$(CC) $(CFLAGS) -c $(USER_DIR)../kernel/shared/ime/ime_data_table.c -o $(BUILD_DIR)/ui_ime_table.o
	$(AR) rcs $@ $(BUILD_DIR)/desk_client.o $(BUILD_DIR)/ui_draw.o $(BUILD_DIR)/ui_lang.o \
	  $(BUILD_DIR)/ui_ime.o $(BUILD_DIR)/ui_ime_cfg.o $(BUILD_DIR)/ui_display_cfg.o $(BUILD_DIR)/ui_color_cfg.o \
	  $(BUILD_DIR)/ui_cursor_modern.o $(BUILD_DIR)/ui_cursor_modern_data.o \
	  $(BUILD_DIR)/ui_ime_data.o $(BUILD_DIR)/ui_ime_table.o
	@echo "Built static lib: $@"

$(BUILD_DIR)/desk_compositor.o: $(USER_DIR)apps/desk_compositor/desk_compositor.c \
                                $(LIBHEPUUI_DIR)/include/hepu/desk.h $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/desk_compositor.elf: $(BUILD_DIR)/desk_compositor.o $(BUILD_DIR)/libhepuui.a $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $(BUILD_DIR)/desk_compositor.o $(BUILD_DIR)/libhepuui.a
	@echo "Built user ELF: $@"

$(BUILD_DIR)/hello_gui.o: $(USER_DIR)apps/hello_gui/hello_gui.c \
                          $(LIBHEPUUI_DIR)/include/hepu/desk.h $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/hello-gui.elf: $(BUILD_DIR)/hello_gui.o $(BUILD_DIR)/libhepuui.a $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $(BUILD_DIR)/hello_gui.o $(BUILD_DIR)/libhepuui.a
	@echo "Built user ELF: $@"

$(BUILD_DIR)/calculator_gui.o: $(USER_DIR)apps/calculator_gui/calculator_gui.c \
                               $(LIBHEPUUI_DIR)/include/hepu/desk.h $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/calculator_gui.elf: $(BUILD_DIR)/calculator_gui.o $(BUILD_DIR)/libhepuui.a $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $(BUILD_DIR)/calculator_gui.o $(BUILD_DIR)/libhepuui.a
	@echo "Built user ELF: $@"

# K2.2: desk_shell 首批应用（终端/文件/任务/设置/便签）
K2_GUI_APPS := terminal_gui files_gui tasks_gui settings_gui notes_gui editor_gui about_gui systools_gui
TARGETS += $(addprefix $(BUILD_DIR)/,$(addsuffix .elf,$(K2_GUI_APPS)))
# S3d-1: files_gui 查看器复用 desk_shell 的 ring3 PNG 解码器（wp_png.o）
K2_EXTRA_files_gui := $(BUILD_DIR)/wp_png.o $(BUILD_DIR)/wp_jpeg.o $(BUILD_DIR)/wp_jpeg_stb.o
define K2_GUI_RULE
$(BUILD_DIR)/$(1).o: $(USER_DIR)apps/k2apps/$(1).c \
                    $(USER_DIR)../kernel/include/hepu_auth.h \
                    $(USER_DIR)../kernel/include/hepu_display.h \
                    $(USER_DIR)../kernel/include/hepu_systools.h \
                    $(USER_DIR)../kernel/include/hepu_task.h \
                    $(LIBHEPUUI_DIR)/include/hepu/desk.h $(USER_DIR)ulib.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $$< -o $$@
$(BUILD_DIR)/$(1).elf: $(BUILD_DIR)/$(1).o $(BUILD_DIR)/libhepuui.a $(LDSCRIPT) $(K2_EXTRA_$(1))
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $$@ $(BUILD_DIR)/$(1).o $(K2_EXTRA_$(1)) $(BUILD_DIR)/libhepuui.a
	@echo "Built user ELF: $$@"
endef
$(foreach a,$(K2_GUI_APPS),$(eval $(call K2_GUI_RULE,$(a))))

LEGACY_TARGETS := $(LEGACY_FREESTANDING) $(LEGACY_GLIBC) $(LEGACY_SHARED) $(LEGACY_DYNAMIC)

$(LEGACY_BUILD):
	mkdir -p $(LEGACY_BUILD)

legacy: $(LEGACY_TARGETS)

# 全量构建目标（放在文件末尾：见上方关于变量展开时机的说明）
all: $(TARGETS) $(PIE_DEMO) $(PIE_PROBE) $(LEGACY_TARGETS)

clean:
	rm -rf $(BUILD_DIR)

$(BUILD_DIR)/wait4_test.o: $(USER_DIR)apps/wait4_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/wait4_test.elf: $(BUILD_DIR)/wait4_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

$(BUILD_DIR)/select_test.o: $(USER_DIR)apps/select_test.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR)/select_test.elf: $(BUILD_DIR)/select_test.o $(LDSCRIPT)
	$(LD) $(LDFLAGS) -T $(LDSCRIPT) -o $@ $<
	@echo "Built user ELF: $@"

# 头文件依赖（-MMD -MP 生成；clean 后首轮无 .d 时 wildcard 为空）
-include $(wildcard $(BUILD_DIR)/*.d)
