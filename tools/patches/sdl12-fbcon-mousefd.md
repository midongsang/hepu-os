# SDL 1.2 fbcon 鼠标 fd 补丁（HepuOS M2-04b）

SDL 1.2.15 的 fbcon 后端把鼠标 fd 存在 `this->hidden->mouse_fd`，但在这套 i386 静态链接 + 自研 raw libc 的组合下，`FB_OpenMouse()` 返回 5 后、进入 `FB_PumpEvents()` 时该字段已是 0，`FD_SET(0)` 变成等 stdin，鼠标事件永远不读。

修法：文件内加 `static int hepu_mouse_fd_cache`，`FB_OpenMouse()` 成功时记下真实 fd，`FB_PumpEvents()` 组 fd_set 与 `handle_mouse()` 的 read 都用它。

`tools/build_sdl12_fbcon.sh` 在解包后自动打这个补丁（见该脚本的 `apply_patch` 步骤）。

```diff
--- a/src/video/fbcon/SDL_fbevents.c
+++ b/src/video/fbcon/SDL_fbevents.c
@@ (HepuOS M2-04b 手工补丁，改动位置见注释)
@@
 /* The translation tables from a console scancode to a SDL keysym */
 #define NUM_VGAKEYMAPS	(1<<KG_CAPSSHIFT)
+/* HEPU: fbdev 后端把鼠标 fd 存在 this->hidden->mouse_fd 里，但实测
+ * FB_OpenMouse 返回 5 之后、进 FB_PumpEvents 时该字段已被清成 0 —
+ * 于是 FD_SET(0) 去等 stdin，鼠标事件永远不读。这里用文件内静态变量
+ * 记住真实 fd，PumpEvents 与 handle_mouse 一律用它。 */
+static int hepu_mouse_fd_cache = -1;
@@ FB_OpenMouse 返回前
+	if (mouse_fd >= 0) hepu_mouse_fd_cache = mouse_fd;
 	return(mouse_fd);
@@ handle_mouse 读取
-	nread = read(mouse_fd, &mousebuf[start], BUFSIZ-start);
+	nread = read(hepu_mouse_fd_cache >= 0 ? hepu_mouse_fd_cache : mouse_fd,
+	             &mousebuf[start], BUFSIZ-start);
@@ FB_PumpEvents 组 fd_set
-		if ( mouse_fd >= 0 ) {
-			FD_SET(mouse_fd, &fdset);
-			if ( max_fd < mouse_fd ) max_fd = mouse_fd;
+		if ( hepu_mouse_fd_cache >= 0 ) {
+			FD_SET(hepu_mouse_fd_cache, &fdset);
+			if ( max_fd < hepu_mouse_fd_cache ) max_fd = hepu_mouse_fd_cache;
 		}
@@ FB_PumpEvents 分发
-			if ( mouse_fd >= 0 ) {
-				if ( FD_ISSET(mouse_fd, &fdset) ) handle_mouse(this);
+			if ( hepu_mouse_fd_cache >= 0 ) {
+				if ( FD_ISSET(hepu_mouse_fd_cache, &fdset) ) handle_mouse(this);
 			}
```
