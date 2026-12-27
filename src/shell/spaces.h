#ifndef SHELL_SPACES_H
#define SHELL_SPACES_H

#define JAR_NEW (-1)

Browser* jar_browser(int id);
Browser* jar_open(int id);
Browser* tab_browser(const Tab* t);
int space_jar(int i);
int jars_list(int out[SPACE_MAX]);
int jar_new(void);
bool jar_used(int id);
void jar_names(int id, int but, Buf* out);
bool jar_erase(int id);
void jars_clear(void);
void jars_begin(void);
void jars_listen(void);
void jars_end(void);
void jars_fit(void);
void jars_tab_back(const Tab* t, int id);
void jars_set_resume(bool anyway);
void jars_comfort(const App* a);
void jars_pump(void);
f64 jars_seal(f64 now);
void jars_trim(void);
size_t jars_heap(void);
void space_choose_jar(Win* w, int i, int jar);
void space_clear(Win* w, int i);
void space_wipe(void);

void tab_set_jar(Tab* t, int jar);

Fav* fav_push(Settings* s, Str url, Str title, int jar);
void fav_cut(Settings* s, int i);
void favs_fit(void);
int favs_count(const Win* w, bool shown);
int fav_place(const Tab* t);
bool fav_can(const Tab* t);
bool fav_add(Tab* t, int at);
void fav_remove(Tab* t);
void fav_leave(Tab* t, bool pin);
void fav_part(Tab* t);
void fav_move(Tab* t, int to);
bool fav_step(Tab* t, int by, bool go);
void fav_menu(Win* w, int i, f32 x, f32 y);
void fav_note(const Tab* t, Buf* b);
f32 favs_layout(Win* w, Geom* g, f32 y);
Rect fav_rect(const Win* w, int i);
HitId favs_hit(const Win* w, f32 x, f32 y);
void favs_rows(const Win* w, HitIds* out);
int fav_arrow(const Win* w, int i, bool along, int by);
bool fav_drag(Win* w, Tab* t, f32 x, f32 y);
bool fav_drop(Win* w, Tab* t, f32 x, f32 y);
void favs_paint(Win* w, Canvas* c, const Theme* t, f64 now);
void favs_paint_lifted(Win* w, Canvas* c, const Theme* t, f64 now);

#define LOCK_MAX 1440

#define LOCK_USUAL 5
bool space_shut(int i);
bool space_quiet(int i);
bool tab_shut(const Tab* t);
bool tab_quiet(const Tab* t);
int locks_elsewhere(int near);
void locks_uncover(Win* w);
void locks_cover(Win* w);
int locks_next(Win* w, int i);
void locks_set(Win* w, int i, int minutes);
void locks_toggle(Win* w);
void locks_shut(int i);
void locks_ask(int i);
void locks_all(void);
void locks_touch(const Win* w);
f64 locks_pump(f64 now);
bool locks_allow(int cmd);
bool locks_refuse(Win* w, int cmd);

bool locks_hold(int jar, bool shut);

enum { LOCK_KEY = 32 };

bool folder_seal(const char* folder, const char* file, const u8* key);
bool folder_unseal(const char* file, const char* folder, const u8* key);

bool session_key(const char* dir, bool make, u8* key);
void session_key_forget(void);
void session_hold(char file, Str sealed);
void session_held(char file, Buf* out);
bool session_seal(const char* dir, Str text, Buf* out);
bool session_unseal(const char* dir, Str sealed, Buf* out);

#define SPACE_DRAWN 12
const char* look_name(int i);
Icon look_drawn(const char* name);
void look_clean(Str in, char* out);
const char* space_icon(int i);
bool space_mark(Canvas* c, int i, f32 cx, f32 cy, f32 size, Color ink);
void space_tone(Theme* t, int i, f32 tall);
Color theme_ground(const Theme* t, f32 y);
bool theme_blends(const Theme* t);
void theme_fill(Canvas* c, const Theme* t, Rect r);

void spaces_pump(void);
#endif
