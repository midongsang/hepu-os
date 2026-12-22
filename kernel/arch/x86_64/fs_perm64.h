/* ============================================================================
 * HepuOS 64 位 - 文件权限统一闸门（H1）
 *
 * 所有 64 位文件路径操作在进入 VFS/ext2 写路径前先过这里：
 *   - 按当前进程 euid/egid 与 inode i_uid/i_gid/i_mode 判断权限；
 *   - 目录操作要求父目录 W+X，删除/重命名还检查 sticky 位；
 *   - root（euid=0）保留完整能力，不改变既有服务/安装器路径。
 *
 * 返回 0 或负的 FS_Exxx 错误码；权限不足统一 FS_EACCES(-13)。
 * ========================================================================== */
#ifndef HEPU_FS_PERM64_H
#define HEPU_FS_PERM64_H

/* 权限位数值与 access(2)/open 标志低两位一致。 */
#define FS_PERM_X   1
#define FS_PERM_W   2
#define FS_PERM_R   4
#define FS_PERM_RWX 7

/* 检查现有路径：遍历经过的目录需 X，目标按 want 检查 r/w/x。
 * 目标不存在返回 FS_ENOENT；返回 0 表示允许。 */
int fs_perm_check_path(const char *kpath, int want);

/* 在父目录创建/删除/改名前的父目录检查（父目录需 W+X）。 */
int fs_perm_check_parent_write(const char *kpath);

/* unlink/rmdir：父目录 W+X，且父目录 sticky 位下只允许属主/目录属主。 */
int fs_perm_check_delete(const char *kpath);

/* rename：两个父目录 W+X，并分别按 sticky 位检查旧项/覆盖目标。 */
int fs_perm_check_rename(const char *oldk, const char *newk);

/* link：旧路径可穿越且存在，新路径父目录可写（sticky 目标存在时按规则）。 */
int fs_perm_check_link(const char *oldk, const char *newk);

/* 创建 file/dir 的最终 mode：mode==0 保留旧调用默认值（0644/0755），
 * 非零按调用者 umask 截取。 */
int fs_perm_file_mode(int mode);
int fs_perm_dir_mode(int mode);

#endif /* HEPU_FS_PERM64_H */