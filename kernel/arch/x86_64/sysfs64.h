#ifndef HEPU_SYSFS64_H
#define HEPU_SYSFS64_H
/* 返回属性 id (>0) 或 0。 */
int sysfs64_id(const char *path);
int sysfs64_is_sys_path(const char *path);
int sysfs64_read(const char *path, int offset, char *ubuf, int count);
#endif
