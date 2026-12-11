# Rust 构建 stamp 化证据（2026-12-11）

状态：结构验证通过；当前沙箱没有 cargo，真实 Rust 编译未在本机执行。

## 改动

`Makefile` 原来 12 条 `$(BUILD_DIR)/*.elf` 规则各自执行一次：

```sh
cd user/rust && cargo build $(RUST_CARGO_FLAGS)
```

`user/rust` 是 15 个 member 的 workspace，第一条规则就会把整个 workspace
编完，后面 11 条只是重复跑 cargo 的元数据/增量检查。

现在改成：

- `RUST_STAMP := $(BUILD_DIR)/.rust-stamp`
- `RUST_SOURCES` 用 `find` 扫 `user/rust` 全部文件（排除 `target`）
- `$(RUST_STAMP): $(RUST_SOURCES)` 执行一次 `cargo build`
- 12 个 `.elf` 规则只依赖 stamp，各自 `cp` 一次产物

## 验证

没有 cargo，所以用假 `cargo` 验证“调用次数”和“复制次数”：

```text
make_rc=0
cargo_calls=1
elf_copies=12
dryrun_rc=0
```

- `raw/make.txt`：12 个目标全部走 `CP`，没有 `CARGO`。
- `raw/make-dryrun.txt`：`make -n` 默认目标完整展开，无语法错误。
- `raw/summary.txt`：上面三行计数。

假 `cargo` 只做两件事：记录调用、退出 0；12 个产物是预先放好的空文件。
这证明的是 **Makefile 的依赖/复制结构**，不证明 Rust 代码能编译。真实
`cargo build` 仍需在带 Rust 工具链的环境跑一次。

## 边界

- `HAVE_CARGO` 为空时，`RUST_USER_ELFS` 仍为空，Rust 目标不进入默认
  `initrd` 依赖；和改动前一致。
- stamp 依赖 `user/rust` 下全部文件；新增 crate/模块、改 `Cargo.toml` 都会
  触发一次重建，不会漏依赖。
- 如果 stamp 存在但某个产物被删，`cp` 会失败而不是静默跳过；这是有意的。
