/* S3b-2: ring3 首启向导（OOBE）——仅由 desk_shell 在未配置账户时挂载。 */
#ifndef DESK_SHELL_OOBE_UI_H
#define DESK_SHELL_OOBE_UI_H

#include "hepu/desk.h"

void oobe_ui_start(int fw, int fh);
int  oobe_ui_active(void);
int  oobe_ui_take_completed(void);
void oobe_ui_render(hui_surf_t *s, int fw, int fh);
int  oobe_ui_handle_key(int code);
int  oobe_ui_handle_mouse(int x, int y, int down, int up);

#endif
