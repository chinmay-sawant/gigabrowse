#include "danger.h"
#include "same.h"
#include "spell.h"
#include "sync.h"
#include "window_priv.h"
#include <stdio.h>

static const struct {
    const char* name;
    int tells;
} lines[] = {
    {"search", 1},         {"bookmarks-bar", 1},
    {"restore", 1},        {"same-tabs", 1},
    {"theme", 1},          {"sidebar", 1},
    {"block", 1},          {"tab-recent", 1},
    {"reader-theme", 1},   {"reader-size", 1},
    {"reader-font", 1},    {"sleep", 1},
    {"archive", 1},        {"tidy-after", 1},
    {"clock", 1},          {"shortcuts", 1},
    {"follow", 1},         {"danger", 1},
    {"only-encrypted", 1}, {"passwords-offer", 1},
    {"passwords-lock", 1}, {"password-length", 1},
    {"password-kinds", 1}, {"password-plain", 1},
    {"spelling", 1},       {"autofill", 1},
    {"autofill-keep", 1},  {"awake", 2},
    {"unblocked", 2},      {"start-pin", 2},
    {"start-without", 2},  {"shortcut", 2},
    {"style", 2},          {"hide", 3},
    {"zoom", 2},
};

/**
 * Tell how many fields tell a line from others.
 * @param name (Str) its first field
 * @return (int) 0: it is not for other devices
 */
static int tells(Str name) {
    if (str_eq(name, S("search")) && app.prof.set.engine >= nsearch_engines)
        return 0;
    for (size_t i = 0; i < ARRAY_LEN(lines); i++)
        if (str_eq(name, str_c(lines[i].name)))
            return lines[i].tells;
    return 0;
}

/**
 * Note the settings as they are now.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_prefs_note(SyncLog* l) {
    Buf text = {0}, val = {0}, id = {0}, hold = {0};
    Map here   = {0};
    size_t pos = 0;
    Str f[4];
    profile_settings_text(&app.prof, &text);
    for (int n; (n = next_rec(&text, &pos, f, 4)) > 0;) {
        const int by = tells(f[0]);
        char key[32];
        if (!by || by > n)
            continue;
        id.n = val.n = 0;
        for (int i = 1; i < by; i++) {
            buf_puts(&id, f[i]);
            buf_putc(&id, '\t');
        }
        sync_node_key(key, 's', sync_hash(f[0], buf_str(&id), 0));
        sync_value(&val, n, f);
        sync_put(l, key, buf_str(&val));
        map_set(&here, str_c(key), l);
    }
    for (size_t i = 0; i < l->recs.n; i++) {
        SyncRec* r = l->recs.p[i];
        if (r->key[0] != 's' || r->dead || map_has(&here, str_c(r->key)))
            continue;
        sync_fields(r, &hold, f, 4);
        if (tells(f[0]))
            sync_kill(l, r);
    }
    map_free(&here);
    buf_free(&text);
    buf_free(&val);
    buf_free(&id);
    buf_free(&hold);
}

/**
 * Exchange what the records decide between two sets of settings.
 * @param a (Settings*)
 * @param b (Settings*)
 * @return (void)
 */
static void swap(Settings* a, Settings* b) {
#define SWAP(field)                                                                                \
    do {                                                                                           \
        __typeof__(a->field) held = a->field;                                                      \
        a->field                  = b->field;                                                      \
        b->field                  = held;                                                          \
    } while (0)
    if (a->engine < nsearch_engines)
        SWAP(engine);
    SWAP(bookmarks_bar);
    SWAP(restore);
    SWAP(same_tabs);
    SWAP(theme);
    SWAP(block);
    SWAP(tab_recent);
    SWAP(reader_theme);
    SWAP(reader_size);
    SWAP(reader_sans);
    SWAP(sleep);
    SWAP(archive);
    SWAP(tidy_after);
    SWAP(clock);
    SWAP(keys);
    SWAP(no_follow);
    SWAP(danger);
    SWAP(only_encrypted);
    SWAP(vault_offer);
    SWAP(vault_lock);
    SWAP(gen_length);
    SWAP(gen_kinds);
    SWAP(gen_plain);
    SWAP(spelling);
    SWAP(autofill);
    SWAP(autofill_keep);
    SWAP(awake);
    SWAP(unblocked);
    SWAP(unlisted);
    SWAP(boosts);
    SWAP(pins);
    SWAP(key_choices);
#undef SWAP
}

/**
 * Have the browser follow settings that have changed, as pages.c does for each.
 * @param sidebar (bool) where the tabs are to be
 * @return (void)
 */
static void follow(bool sidebar) {
    Settings* s = &app.prof.set;
    plat_apply_theme(s->theme);
    follow_apply();
    danger_switch(s->danger);
    danger_only_encrypted(s->only_encrypted);
    block_rules_changed();
    keys_forget();
    app.sleep_due = 0;
    same_touch();
    if (sidebar != s->sidebar && app_front())
        win_command(app_front(), CMD_SIDEBAR_MODE);
    s->sidebar = sidebar;
    spell_switch(s->spelling);
    plat_keys_changed();
    plat_marks_changed();
    start_changed(NULL);
    settings_reload();
    for (size_t i = 0; i < app.wins.n; i++) {
        chrome_layout(app.wins.p[i]);
        win_dirty(app.wins.p[i], DIRTY_UI);
    }
}

/**
 * Make the settings what the records say.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_prefs_show(SyncLog* l) {
    Buf hold = {0};
    Str f[4];
    if (!sync_waits(l, 's'))
        return;
    Profile now = profile_plain();
    for (size_t i = 0; i < l->recs.n; i++) {
        const SyncRec* r = l->recs.p[i];
        const int n      = r->key[0] == 's' && !r->dead ? sync_fields(r, &hold, f, 4) : 0;
        if (n && tells(f[0]))
            profile_setting_line(&now, f, n);
    }
    swap(&app.prof.set, &now.set);
    Map zoom      = app.prof.zoom;
    app.prof.zoom = now.zoom;
    now.zoom      = zoom;
    follow(now.set.sidebar);
    sync_shown(l, 's');
    map_free(&now.zoom);
    map_free(&now.set.awake);
    map_free(&now.set.unblocked);
    map_free(&now.set.unlisted);
    boost_clear(&now.set.boosts);
    for (size_t i = 0; i < now.set.pins.n; i++)
        free(now.set.pins.p[i].url);
    vec_free(&now.set.pins);
    vec_free(&now.set.key_choices);
    buf_free(&hold);
}
