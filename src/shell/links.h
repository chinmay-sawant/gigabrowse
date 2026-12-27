#ifndef SHELL_LINKS_H
#define SHELL_LINKS_H
#include "net.h"

struct Page;
struct Win;
struct Tab;
struct Settings;

typedef enum { LINK_WINDOW, LINK_QUICK, LINK_SPACE, LINK_TAB, LINK__N } LinkPlace;

typedef struct LinkRule {
    char* what;
    char *from, *program;
    u8 place;
    int space;
} LinkRule;

typedef VEC(LinkRule) LinkRules;

typedef struct LinkGoal {
    u8 place;
    int space, rule;
} LinkGoal;

#define LINK_RULES 200
#define LINK_PATTERN 300
#define LINK_LONGEST (1u << 20)

bool link_pattern(Str typed, Buf* out);
bool link_matches(Str pattern, const Url* u);
void link_site(Str url, Buf* out);
void link_pattern_text(Str pattern, Buf* out);
void link_part_text(Str pattern, Buf* out);
LinkGoal link_goal(Str url, Str from);
void link_goal_text(u8 place, int space, Buf* out);
bool link_rule_put(int i, const LinkRule* r);
void link_rule_remove(int i);
void link_rule_move(int i, int by);
void link_undo(void);
void link_space_gone(int i, int to);
void link_rules_free(LinkRules* l);
void link_line(const LinkRule* r, Buf* out);
void link_load(struct Settings* s, const Str f[3]);
int link_site_rule(Str url);
bool link_opens_in(Str url, int space);
void link_site_place(struct Win* w, Str url, u8 place, int space);
void link_site_usual(struct Win* w, Str url);
void link_site_menu(struct Win* w, Str url, f32 x, f32 y);
bool link_allowed(Str url, Buf* out);
void link_arrived(Str url, Str from);
void links_start(void);
void links_pump(void);
void links_shown(void);
void links_free(void);

struct Win* quick_open(Str url);
void quick_summon(void);
void quick_keep(struct Win* w, int space);
void tab_hand_over(struct Tab* t, struct Win* to, int space);
struct Win* win_main(void);
#define QUICK_WINDOWS 8
int quick_count(void);
struct Win* quick_aside(struct Win* w, bool foreground);
bool quick_has(const struct Page* p);
bool quick_command(struct Win* w, int cmd);
bool quick_fits(int cmd);
bool quick_escape(struct Win* w);
void quick_menu(struct Win* w);
void quick_label(const struct Win* w, Buf* out);
void quick_size(const struct Win* w);

typedef struct QuickKey {
    bool ctrl, alt, shift, cmd;
    char name[8];
} QuickKey;

const char* quick_key_read(Str typed, QuickKey* out);
void quick_key_write(const QuickKey* k, char out[40]);
void quick_key_text(const char* key, Buf* out);
const char* quick_key_set(Str typed);

bool plat_quick_key(const QuickKey* k);
void plat_default_browser_ask(void);
int plat_default_browser(void);
void plat_programs(void (*each)(void* ud, Str id, Str name), void* ud);
#endif
