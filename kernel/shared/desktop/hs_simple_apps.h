#ifndef HS_SIMPLE_APPS_H
#define HS_SIMPLE_APPS_H

/* M68 P2-7: replace the four "App content rebuilding" placeholders with
 * real Calculator / Notes / About windows. Browser remains out of this task. */
int hs_simple_apps_create(int app);
int hs_simple_apps_handle_key(int key);
int hs_simple_apps_click(int x, int y);
int hs_simple_apps_text_focus(void);
int hs_simple_apps_text_insert_utf8(const char *s);
int hs_simple_apps_text_backspace_utf8(void);
int hs_simple_apps_text_caret(int *x, int *y, int *h);

#endif
