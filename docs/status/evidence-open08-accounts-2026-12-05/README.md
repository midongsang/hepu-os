# OPEN-08：64 位多用户 / 组账户库（2026-12-05）

## 结论

新增持久化本地账户/组注册表，不再是 `useradd/userdel` 的空拒绝桩：

```text
/users.conf    user=<name> uid=<n> gid=<n> role=<1|2> hash=<sha256hex>
/groups.conf   group=<name> gid=<n>
```

shell 新增：

- `useradd <name> <password> [group]`，默认组 `users`
- `userdel <name>`
- `groupadd <name>` / `groupdel <name>`
- `users` / `groups`
- `usercheck <name> <password>`：用库内 hash 验证密码并返回 role

`useradd` 按 `uid=1001+` 分配，`gid` 继承组；组删除会拒绝仍有成员的组，
默认组 `users` 受保护；重复用户名、错误密码、未知组都有明确错误路径。
OOBE 前的管理 shell（role=0）与开发者（role=2）可写账户库；普通用户会话拒绝。

## P1-5 实测

首次 boot：

```text
groupadd staff
 groupadd: 'staff' added
useradd alice alicepw staff
 useradd: 'alice' added (group=staff)
useradd bob bobpw
 useradd: 'bob' added (group=users)
usercheck alice alicepw
 usercheck: 'alice' OK role=1
usercheck alice wrong
 usercheck: 'alice' authentication FAILED
users
alice           1001      1001      1
bob             1002      1000      1
groups
users           1000      bob
staff           1001      alice
```

同一镜像重启后 `alice/bob` 和 `staff` 仍在；随后：

```text
userdel bob           -> 'bob' deleted
groupdel staff        -> refused - group still has members
userdel alice         -> 'alice' deleted
groupdel staff        -> 'staff' deleted
usercheck alice ...   -> authentication FAILED
users                 -> 空
groups                -> 只剩 users(1000)
```

host `e2fsck -fn` 对 P1 账户测试后切片：

```text
HEPU_ROOT: 104/57344 files (1.0% non-contiguous), 6411/57344 blocks
```

完整输出在 `raw/accounts.txt`、`raw/accounts-reboot.txt`、
`raw/serial-accounts*.txt`、`raw/e2fsck-accounts-p1.txt`。

## 全量回归

同一 HEAD 跑 `bash tools/gate64.sh`：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

KUnit 48/48（UP/SMP2 各一次），见 `gate-ktest.txt`；完整门禁日志 `gate64.txt`。

## 边界

- 这是**账户/组注册表与认证原语**；启动和 OOBE 仍使用 `/account.conf` 的单属主会话，
  尚未接图形登录/多会话切换，也没有 `su/login`。
- 密码 hash 无 salt，沿用 auth64 的 SHA-256；shell `useradd` 的密码作为参数会出现在
  串口/历史里，生产使用应改成隐藏输入。
- `/users.conf`、`/groups.conf` 是整文件 rewrite，没有 rename 原子替换；写失败时
  内存回滚，掉电窗口未做故障注入。
- 用户/组上限各 8，UID 从 1001 起；没有配额、家目录、文件 ACL 或进程 uid 切换。
