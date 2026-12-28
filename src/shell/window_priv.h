#ifndef SHELL_WINDOW_PRIV_H
#define SHELL_WINDOW_PRIV_H
#include "shell.h"

#define PG(...)                                                                                    \
    do {                                                                                           \
        app.in_page++;                                                                             \
        __VA_ARGS__;                                                                               \
        app.in_page--;                                                                             \
    } while (0)

void set_z(char** d, Str s);
void session_touch(void);
Tab* tab_of_page(Page* p);
Tab* tab_make(Win* w, Str url, Str title);
void tab_insert(Win* w, Tab* t, int at);
SessTab tab_record(const Tab* t);
Tab* tab_from(Win* w, const SessTab* x);
void tabs_take(Win* w, Tab* const* v, size_t n);
void tab_to_space(Win* w, int i, int space);
Tab* win_behind(const Win* w);
void win_drop_tab(Win* w, int i);
void win_step_off(Win* w, bool view);
void drag_start(Win* w, Tab* t, f32 x, f32 y, Tab* from);
int next_active(Win* w, bool view);
Win* window_beside(Win* w);
Tab* tab_with_id(int id);
void tab_ensure(Tab* t);
void tab_reload(Tab* t);
void tab_fit(Tab* t);
void tab_clear(Tab* t);
void tab_bury(Tab* t);
void tab_follow(Tab* t, const Tab* from);
bool tab_may_leave(Tab* t);
int view_returns(const Tab* t);
void pane_close(Tab* t);
Tab* tab_open_at(Win* w, const Tab* from, Str url, const SessTab* past, bool fg, int at);
bool user_close(Win* w, int i);
bool tab_may_return(const Tab* t);
PageHost tab_host(Tab* t);
void find_close(Win* w);
void addr_sync(Tab* t);
const char* space_label(int i);
TextField* addr_field(Win* w);
void addr_edited(Win* w, bool complete);
bool bar_lists_tab(Win* w, const Tab* t);
void bar_go(Win* w, Str url, BarMode mode, bool new_tab);
bool bar_complete_search(Win* w);
void bar_search_edited(Win* w);
void bar_search_drop(Win* w);
bool bar_search_key(Win* w, Str cmd);
void bar_search_place(const Win* w, Geom* g);
void bar_search_paint(const Win* w, Canvas* c, const Theme* t);
void win_update_title(Win* w);
void win_close_popups(Win* w);
bool is_web_url(Str u);
void win_field_press(Win* w, TextField* f, Rect box, f32 x, int clicks, bool shift);
void take_place(Tab* t);
void win_file_name(Str title, const char* ext, Buf* out);
void win_page_name(const Tab* t, const char* ext, Buf* out);
Tab* tab_under(Win* w, HitId h);
void pagetip_host(void* ud, Str s);
Str pagetip_text(Win* w);
Rect pagetip_rect(Win* w);
void pagetip_paint(Win* w, Canvas* c, const Theme* t);
bool swipe_wheel(Win* w, f32 dx, f32 dy, WheelPhase phase);
void welcome_pump(void);
void swipe_finish(Win* w);
void space_glide(Win* w, int to);
void swipe_drop(Win* w);
f64 swipe_run(Win* w, f64 now);
void pins_keep(Win* w, bool all);
void pins_give(Win* w);
void pins_of(Session* s);
void pins_add(Win* w, SessWin* sw);
void restore_window(const SessWin* sw, const char* instead);
void pins_save(void);
void settings_reload(void);
void reveal_move(Win* w, f32 x, f32 y);
void reveal_leave(Win* w);
f64 reveal_tick(Win* w, f64 now);
f64 stage_tick(Win* w, f64 now);
bool stage_leave(Win* w);
void fullpage_set(Win* w, bool on);
bool fullpage_checked(const Win* w, int cmd, bool set);
bool fullpage_command(Win* w, int cmd);
void fullpage_escape(Win* w);
void fullpage_move(Win* w, f32 x, f32 y);
void fullpage_leave(Win* w);
f64 fullpage_tick(Win* w, f64 now);
void split_renumber(SessWin* w, const int* to, size_t n);
void show_page(Win* w, const char* url);
void spaces_changed(void);
void reopen_tab(Win* w, bool foreground, bool asleep);
int app_stuck(Page* p, f64 ms);
void stuck_over(void);
bool stuck_shown(void);
bool win_drag_cancel(Win* w);
#endif
