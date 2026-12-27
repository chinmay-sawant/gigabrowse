#include "same.h"
#include "shelf.h"
#include "foldtree.h"
#include "kit.h"
#include "spaces.h"
#include "window_priv.h"
#include "os.h"
#include <math.h>
#include <stdio.h>
#include <time.h>

#define SOON_MS 3000
#define AGAIN_MS (30 * 6e4)
#define BUSY_MS 6e4
#define AWAY_MS (30 * DAY_MS)
#define FAR_DAYS 731

static const char* const months[]   = {"jan", "feb", "mar", "apr", "may", "jun",
                                       "jul", "aug", "sep", "oct", "nov", "dec"};
static const char* const weekdays[] = {"sun", "mon", "tue", "wed", "thu", "fri", "sat"};

/**
 * Return the midnight at the end of a day.
 * @param now (f64) wall_ms
 * @param days (int) 0: of today
 * @return (f64) wall_ms
 */
f64 day_end(f64 now, int days) {
    time_t t = (time_t)(now / 1000);
    struct tm tm;
    os_local_time(t, &tm);
    tm.tm_mday += days + 1;
    tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
    tm.tm_isdst                        = -1;
    return (f64)mktime(&tm) * 1000;
}

/**
 * Return how many midnights are between now and the last day of a time.
 * @param till (f64) wall_ms
 * @param now (f64)
 * @return (int) 0: today, or it is over
 */
static int days_left(f64 till, f64 now) {
    f64 days = (till - day_end(now, 0)) / DAY_MS;
    return days <= 0 ? 0 : (int)MIN(ceil(days - 1. / 12), 9999);
}

/**
 * Write how long something is kept, as short as can be.
 * @param till (f64) wall_ms
 * @param now (f64)
 * @param out (char[UNTIL_MARK])
 * @return (const char*) out
 */
const char* until_mark(f64 till, f64 now, char out[UNTIL_MARK]) {
    int n = days_left(till, now);
    if (n)
        snprintf(out, UNTIL_MARK, n < 100 ? "%dd" : "%dw", n < 100 ? n : n / 7);
    else
        snprintf(out, UNTIL_MARK, "%s", tr("today"));
    return out;
}

/**
 * Append the last day something is kept.
 * @param till (f64) wall_ms
 * @param now (f64)
 * @param out (Buf*)
 * @return (void)
 */
void until_words(f64 till, f64 now, Buf* out) {
    int n    = days_left(till, now);
    time_t t = (time_t)(till / 1000) - 1, today = (time_t)(now / 1000);
    struct tm tm, this;
    char date[60];
    os_local_time(t, &tm);
    os_local_time(today, &this);
    words_time(date, sizeof date, tm.tm_year == this.tm_year ? "%A, %e %B" : "%e %B %Y", &tm);
    if (n < 2)
        buf_puts(out, n ? tr_text(S("tomorrow")) : tr_text(S("the end of today")));
    else
        for (const char* c = *date == ' ' ? date + 1 : date; *c; c++)
            if (c[0] != ' ' || c[1] != ' ')
                buf_putc(out, *c);
}

/**
 * Draw how long something is kept, unless that is for good.
 * @param c (Canvas*)
 * @param r (Rect) it stands at the right end of this
 * @param till (f64)
 * @param ink (Color)
 * @return (f32) the width it took, with room before it
 */
f32 until_paint(Canvas* c, Rect r, f64 till, Color ink) {
    char s[UNTIL_MARK];
    if (!(till > 0))
        return 0;
    return ui_text(c, r, str_c(until_mark(till, wall_ms(), s)), T_SMALL, ink, TX_RIGHT) + 8;
}

/**
 * Append how long something is kept to its name.
 * @param till (f64) 0: for good
 * @param b (Buf*)
 * @return (void)
 */
void until_say(f64 till, Buf* b) {
    if (!(till > 0))
        return;
    buf_puts(b, tr_text(S(", kept until ")));
    until_words(till, wall_ms(), b);
}

typedef struct Said {
    int v[3], n;
    size_t digits;
    int month, weekday, days;
} Said;

/**
 * Return the place of a word in a list, by its first three letters or more.
 * @param s (Str) in any case
 * @param list (const char* const*)
 * @param n (int)
 * @return (int) -1: it is not there
 */
static int named(Str s, const char* const* list, int n) {
    for (int i = 0; i < n; i++)
        if (s.n >= 3 && str_ieq(str_sub(s, 0, 3), str_c(list[i])))
            return i;
    return -1;
}

/**
 * Take a word of a date.
 * @param d (Said*)
 * @param s (Str)
 * @param now (f64)
 * @return (bool) false when it means nothing
 */
static bool take_word(Said* d, Str s, f64 now) {
    static const struct {
        const char* unit;
        int days;
    } units[] = {{"day", 1}, {"week", 7}, {"month", 30}};

    time_t t = (time_t)(now / 1000);
    struct tm tm;
    os_local_time(t, &tm);
    if (str_ieq(s, S("today")) || str_ieq(s, S("tomorrow"))) {
        d->days = str_ieq(s, S("tomorrow"));
        return true;
    }
    for (size_t i = 0; i < ARRAY_LEN(units) && d->n == 1; i++) {
        Str u = str_c(units[i].unit);
        if (str_ieq(s, u) || str_ieq(s, str_sub(u, 0, 1)) ||
            (s.n == u.n + 1 && str_ieq(str_sub(s, 0, u.n), u))) {
            d->days = (int)MIN((f64)d->v[0] * units[i].days, 1e6);
            return true;
        }
    }
    int day = named(s, weekdays, 7);
    if (day >= 0)
        d->weekday = (day - tm.tm_wday + 6) % 7 + 1;
    else if (d->month < 0)
        d->month = named(s, months, 12);
    return day >= 0 || d->month >= 0 || str_ieq(s, S("until")) || str_ieq(s, S("in"));
}

/**
 * Split what was typed into numbers and words.
 * @param s (Str)
 * @param now (f64)
 * @param d (Said*)
 * @return (bool) false when a part means nothing
 */
static bool take_apart(Str s, f64 now, Said* d) {
    for (size_t i = 0; i < s.n;) {
        size_t from = i;
        if (ch_digit(s.p[i])) {
            int v = 0;
            for (; i < s.n && ch_digit(s.p[i]) && i - from < 5; i++)
                v = v * 10 + (s.p[i] - '0');
            if (d->n == 3 || i - from > 4)
                return false;
            if (!d->n)
                d->digits = i - from;
            d->v[d->n++] = v;
        } else if (ch_alpha(s.p[i])) {
            while (i < s.n && ch_alpha(s.p[i]))
                i++;
            if (!take_word(d, str_sub(s, from, i), now))
                return false;
        } else if (!memchr(" .,-/\t", s.p[i++], 6))
            return false;
    }
    return true;
}

/**
 * Compute the midnight at the end of a date; one without a year is the next that comes.
 * @param day (int)
 * @param month (int) from 0
 * @param year (int) 0: not said
 * @param now (f64)
 * @return (f64) 0 when there is no such day
 */
static f64 date_end(int day, int month, int year, f64 now) {
    time_t t = (time_t)(now / 1000);
    struct tm today;
    os_local_time(t, &today);
    if (year && year < 100)
        year += 2000;
    for (int add = 0; add < (year ? 1 : 8); add++) {
        struct tm tm = {.tm_mday  = day,
                        .tm_mon   = month,
                        .tm_year  = year ? year - 1900 : today.tm_year + add,
                        .tm_hour  = 12,
                        .tm_isdst = -1};
        f64 noon     = (f64)mktime(&tm) * 1000;
        if (tm.tm_mday == day && tm.tm_mon == month && (year || day_end(noon, 0) > now))
            return day_end(noon, 0);
    }
    return 0;
}

/**
 * Understand a date or a number of days: "31 Dec", "31.12.", "2027-01-05", "Friday", "5 days".
 * @param s (Str)
 * @param now (f64) wall_ms
 * @param till (f64*) the midnight at its end
 * @return (bool) false when it is none, over, or more than two years away
 */
bool until_parse(Str s, f64 now, f64* till) {
    Said d = {.month = -1, .weekday = -1, .days = -1};
    s      = str_trim(s);
    if (!s.n || s.n > 60 || !take_apart(s, now, &d))
        return false;
    int a = d.v[0], b = d.v[1], c = d.v[2];
    if (d.days < 0 && d.weekday >= 0 && !d.n && d.month < 0)
        d.days = d.weekday;
    else if (d.days < 0 && d.n == 1 && d.month < 0 && d.weekday < 0)
        d.days = a;
    if (d.days >= 0)
        *till = d.days <= FAR_DAYS ? day_end(now, d.days) : 0;
    else if (d.month >= 0)
        *till = !d.n || c                   ? 0
                : d.digits == 4 && d.n == 2 ? date_end(b, d.month, a, now)
                                            : date_end(a, d.month, b, now);
    else if (d.digits == 4)
        *till = d.n == 3 ? date_end(c, b - 1, a, now) : 0;
    else if (d.n >= 2)
        *till = b > 12 ? date_end(b, a - 1, c, now) : date_end(a, b - 1, c, now);
    else
        *till = 0;
    return *till > now && *till <= day_end(now, FAR_DAYS);
}

/**
 * Say until when something is kept.
 * @param w (Win*)
 * @param till (f64) 0: for good
 * @return (void)
 */
static void say_kept(Win* w, f64 till) {
    Buf b = {0};
    if (till > 0) {
        buf_puts(&b, tr_text(S("Kept until ")));
        until_words(till, wall_ms(), &b);
    } else
        buf_puts(&b, tr_text(S("Kept for good")));
    buf_putc(&b, 0);
    win_toast(w, b.p, 0);
    buf_free(&b);
    session_touch();
    shelf_look();
    win_dirty(w, DIRTY_UI);
}

/**
 * Pin a tab until a time.
 * @param w (Win*)
 * @param t (Tab*)
 * @param till (f64) wall_ms; 0: for good
 * @return (void)
 */
void tab_keep(Win* w, Tab* t, f64 till) {
    tab_pin(t, true);
    for (int i = 0; i < split_count(t); i++)
        split_tab(t, i)->till = same_home(split_tab(t, i))->till = till;
    same_touch();
    say_kept(w, till);
}

/**
 * Keep a folder until a time.
 * @param w (Win*)
 * @param f (Folder*)
 * @param till (f64) wall_ms; 0: for good
 * @return (void)
 */
void folder_keep(Win* w, Folder* f, f64 till) {
    f->till = till;
    same_touch();
    say_kept(w, till);
}

/**
 * Find a tab or a folder by its id.
 * @param w (const Win*)
 * @param h (HitId)
 * @param t (Tab**) NULL when it is no tab, or gone
 * @param f (Folder**) the same for a folder
 * @return (bool) false when it is gone
 */
static bool find(const Win* w, HitId h, Tab** t, Folder** f) {
    *t = NULL;
    *f = NULL;
    for (size_t i = 0; h.kind == H_TAB && i < w->tabs.n; i++)
        if (w->tabs.p[i]->id == h.i)
            *t = w->tabs.p[i];
    for (size_t i = 0; h.kind == H_FOLDER && i < w->folders.list.n; i++)
        if (w->folders.list.p[i]->id == h.i)
            *f = w->folders.list.p[i];
    return *t || *f;
}

/**
 * Keep a tab or a folder until a time.
 * @param w (Win*)
 * @param h (HitId) by id; it may be gone
 * @param till (f64)
 * @return (void)
 */
static void keep_until(Win* w, HitId h, f64 till) {
    Tab* t;
    Folder* f;
    if (w->closing || !find(w, h, &t, &f))
        return;
    if (t)
        tab_keep(w, t, till);
    else
        folder_keep(w, f, till);
}

/**
 * Ask for a date and keep a tab or a folder until then.
 * @param w (Win*)
 * @param h (HitId) by id
 * @return (void)
 */
static void ask_date(Win* w, HitId h) {
    Buf in     = {0};
    f64 till   = 0;
    Str deflt  = S("");
    char* last = NULL;
    const char* why =
        "A date such as 31 December or 2027-01-31, a weekday, or a number of days. It is pinned "
        "until the end of that day and goes to the archive then.";
    while (plat_dialog(w, 2, "Keep until", str_c(why), deflt, &in, NULL)) {
        if (until_parse(buf_str(&in), wall_ms(), &till)) {
            keep_until(w, h, till);
            break;
        }
        free(last);
        last  = str_dupz(buf_str(&in));
        deflt = str_c(last);
        in.n  = 0;
        why   = "This is no day within the next two years. Type a date such as 31 December or "
                "2027-01-31, a weekday, or a number of days.";
    }
    free(last);
    buf_free(&in);
}

/**
 * Close a tab, or a folder with what is in it, for the archive, and offer to take that back.
 * @param w (Win*)
 * @param h (HitId) by id
 * @return (void)
 */
static void done_with(Win* w, HitId h) {
    Tab* t;
    Folder* f;
    if (!find(w, h, &t, &f))
        return;
    if (f) {
        folder_delete(w, folder_index(w, f));
        return;
    }
    bool empty = pages_is_new_tab(str_c(t->url)), alone = !t->split && w->tabs.n > 1;
    if (user_close(w, tabs_find(w, t)) && alone)
        win_toast(w, empty ? "Closed an empty tab" : "The tab is in the archive", !empty);
}

/**
 * Let the user choose how long a tab or a folder is kept.
 * @param w (Win*)
 * @param h (HitId) by id
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void until_menu(Win* w, HitId h, f32 x, f32 y) {
    static const int days[] = {1, 3, 7};
    Tab* t;
    Folder* f;
    Buf b[ARRAY_LEN(days)] = {0};
    MenuItem it[7]         = {0};
    f64 now                = wall_ms();
    if (!find(w, h, &t, &f))
        return;
    f64 till = t ? t->till : f->till;
    for (size_t i = 0; i < ARRAY_LEN(days); i++) {
        f64 end = day_end(now, days[i]);
        buf_puts(&b[i], tr_text(S("Until ")));
        until_words(end, now, &b[i]);
        buf_putc(&b[i], 0);
        it[i] = (MenuItem){b[i].p, days[i], false, till == end};
    }
    it[3] = (MenuItem){"Until a Date\xE2\x80\xA6", 10, false, false};
    it[5] = (MenuItem){"For Good", 11, false, !(till > 0) && (f || t->pinned)};
    it[6] = (MenuItem){"Done, Move to Archive", 12, false, false};
    int r = plat_menu(w, x, y, it, ARRAY_LEN(it));
    if (r == 10)
        ask_date(w, h);
    else if (r == 11)
        keep_until(w, h, 0);
    else if (r == 12)
        done_with(w, h);
    else if (r)
        keep_until(w, h, day_end(now, r));
    for (size_t i = 0; i < ARRAY_LEN(b); i++)
        buf_free(&b[i]);
}

/**
 * Tell whether a command about the archive or about keeping a tab makes sense now.
 * @param w (const Win*) or NULL
 * @param cmd (int)
 * @return (bool) false for other commands too
 */
bool until_can(const Win* w, int cmd) {
    if (cmd == CMD_ARCHIVE || cmd == CMD_BACKUPS)
        return true;
    return cmd >= CMD_DONE && cmd <= CMD_KEEP_DATE && w && w->tabs.n && !w->quick && !w->cover &&
           !win_behind(w)->fav && !app.prof.incognito;
}

/**
 * Carry out a command about the archive or about keeping a tab.
 * @param w (Win*) with tabs
 * @param cmd (int)
 * @return (bool) false when it is another command
 */
bool until_run(Win* w, int cmd) {
    bool ours = cmd >= CMD_ARCHIVE && cmd <= CMD_BACKUPS;
    if (!ours || !until_can(w, cmd))
        return ours;
    HitId h = {H_TAB, win_base(w)->id};
    switch (cmd) {
    case CMD_ARCHIVE:
        show_page(w, "about:archive");
        break;
    case CMD_BACKUPS:
        show_page(w, "about:backups");
        break;
    case CMD_DONE:
        done_with(w, h);
        break;
    case CMD_KEEP_DATE:
        ask_date(w, h);
        break;
    default:
        keep_until(w, h, day_end(wall_ms(), cmd == CMD_KEEP_1 ? 1 : cmd == CMD_KEEP_3 ? 3 : 7));
        break;
    }
    return true;
}

/**
 * Look at the clocks. When the time of day has moved by more than passed, or it is not plausible
 * after the last run, it has to be steady for a day before anything goes by itself.
 * @return (bool) the time of day can be believed
 */
static bool clock_holds(void) {
    Shelf* s = &app.shelf;
    f64 wall = wall_ms(), boot = boot_ms();
    if (s->wall > 0 && fabs((wall - s->wall) - (boot - s->boot)) > HOUR_MS)
        s->sure = boot + DAY_MS;
    s->wall = wall;
    s->boot = boot;
    return boot >= s->sure;
}

/**
 * Begin to look after a profile: when its session was saved in the future or long ago, the clock
 * may be wrong.
 * @return (void)
 */
void shelf_begin(void) {
    OsStat st;
    Shelf* s = &app.shelf;
    s->due   = now_ms() + SOON_MS;
    s->wall  = wall_ms();
    s->boot  = boot_ms();
    if (!app.prof.dir)
        return;
    char* path = profile_path(&app.prof, "session");
    if (os_stat(path, &st)) {
        f64 away = s->wall - st.mtime;
        if (away < -HOUR_MS || away > AWAY_MS)
            s->sure = s->boot + DAY_MS;
    }
    free(path);
}

/**
 * Look for what is over soon.
 * @return (void)
 */
void shelf_look(void) {
    app.shelf.due = 0;
    plat_wake();
}

/**
 * Tell how long an unused tab may stay.
 * @return (f64) ms, INFINITY when it is not to go by itself
 */
static f64 patience(void) {
    static const f64 ms[] = {INFINITY, 12 * HOUR_MS, DAY_MS, 7 * DAY_MS};
    return ms[MIN(app.prof.set.tidy_after, 3)];
}

/**
 * Tell when a tab is to go to the archive by itself, with all others of its view.
 * @param t (const Tab*)
 * @return (f64) wall_ms, INFINITY for never
 */
static f64 time_of(const Tab* t) {
    if (t->pinned)
        return t->till > 0 ? t->till : INFINITY;
    f64 time = 0;
    for (int i = 0; i < split_count(t); i++) {
        const Tab* m = split_tab(t, i);
        bool stays   = m->home || m->seen <= SEEN_NEVER || sleep_never(str_c(m->url));
        time         = MAX(time, stays ? INFINITY : m->seen + patience());
    }
    return time;
}

typedef struct Look {
    f64 wall, next;
    int kept, unused;
    char* title;
} Look;

/**
 * Note that something waits, or that it is over and in use.
 * @param l (Look*)
 * @param time (f64) wall_ms
 * @return (void)
 */
static void wait_for(Look* l, f64 time) {
    l->next = MIN(l->next, time > l->wall ? time - l->wall : BUSY_MS);
}

/**
 * Tell whether all tabs in a folder can go.
 * @param w (Win*)
 * @param f (const Folder*)
 * @return (bool)
 */
static bool folder_may_go(Win* w, const Folder* f) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->folder && folder_within(w->tabs.p[i]->folder, f) &&
            !tab_may_go(w->tabs.p[i]))
            return false;
    return true;
}

/**
 * Archive the folders of a window whose time is over.
 * @param w (Win*)
 * @param l (Look*)
 * @return (void)
 */
static void end_folders(Win* w, Look* l) {
    for (size_t i = 0; i < w->folders.list.n;) {
        Folder* f = w->folders.list.p[i];
        if (!(f->till > 0) || f->till > l->wall || !folder_may_go(w, f)) {
            if (f->till > 0)
                wait_for(l, f->till);
            i++;
            continue;
        }
        if (!space_shut(f->space)) {
            set_z(&l->title, str_c(f->name));
            l->kept++;
        }
        folder_bin(w, (int)i);
        i = 0;
    }
}

/**
 * Archive a tab with all others of its view. What was in a locked space is not named or counted.
 * @param w (Win*)
 * @param t (Tab*)
 * @param l (Look*)
 * @return (void)
 */
static void end_view(Win* w, Tab* t, Look* l) {
    Tab* in[PANE_MAX];
    int n = split_count(t);
    for (int i = 0; i < n; i++)
        in[i] = split_tab(t, i);
    for (int i = n; i-- > 0;) {
        if (!pages_is_new_tab(str_c(in[i]->url)) && !tab_shut(in[i])) {
            set_z(&l->title, tab_label(in[i]));
            *(in[i]->pinned ? &l->kept : &l->unused) += 1;
        }
        win_close_tab(w, tabs_find(w, in[i]));
    }
}

/**
 * Archive the tabs of a window whose time is over.
 * @param w (Win*)
 * @param l (Look*)
 * @return (void)
 */
static void end_tabs(Win* w, Look* l) {
    for (int i = (int)w->tabs.n; i-- > 0;) {
        if (i >= (int)w->tabs.n)
            continue;
        Tab* t   = w->tabs.p[i];
        f64 time = time_of(t);
        if (!split_leads(t) || t->away)
            continue;
        if (time > l->wall || !tab_may_go(t)) {
            if (t->pinned || time > l->wall || win_layer(t) == L__N)
                wait_for(l, time);
            continue;
        }
        end_view(w, t, l);
        i = (int)w->tabs.n;
    }
}

/**
 * Say what went to the archive, and offer to take it back.
 * @param l (const Look*)
 * @return (void)
 */
static void tell(const Look* l) {
    int n = l->kept + l->unused;
    Buf b = {0};
    if (!n || !win_main())
        return;
    if (n == 1) {
        Str s      = str_c(l->title);
        size_t end = MIN(s.n, (size_t)50);
        while (end < s.n && end && ((u8)s.p[end] & 0xc0) == 0x80)
            end--;
        buf_printf(&b, tr("\xE2\x80\x9C" STR_FMT "%s\xE2\x80\x9D is in the archive: %s"),
                   STR_ARG(str_sub(s, 0, end)), end < s.n ? "\xE2\x80\xA6" : "",
                   l->kept ? tr("its time is over") : tr("it was not used"));
    } else
        buf_printf(&b,
                   l->unused == n ? tr("%d unused tabs are in the archive")
                   : l->unused
                       ? trn((u64)n, "%d tab is in the archive", "%d tabs are in the archive")
                       : tr("%d kept tabs are in the archive: their time is over"),
                   n);
    buf_putc(&b, 0);
    win_toast(win_main(), b.p, n);
    buf_free(&b);
}

/**
 * Archive what is over.
 * @return (f64) ms until something else is
 */
static f64 end_all(void) {
    Look l      = {.wall = wall_ms(), .next = AGAIN_MS};
    VEC(Win*) v = {0};
    for (size_t i = 0; i < app.wins.n; i++)
        if (!app.wins.p[i]->quick)
            vec_push(&v, app.wins.p[i]);
    for (size_t i = 0; i < v.n; i++) {
        end_folders(v.p[i], &l);
        end_tabs(v.p[i], &l);
        same_run();
    }
    tell(&l);
    free(l.title);
    vec_free(&v);
    return MAX(l.next, 1000);
}

/**
 * Have something done as soon as no page is on the stack.
 * @param t (ShelfTask)
 * @return (void)
 */
void shelf_ask(ShelfTask t) {
    vec_push(&app.shelf.tasks, t);
    plat_wake();
}

/**
 * Ask whether the archive is to be erased and not kept any more.
 * @param w (Win*)
 * @return (void)
 */
static void ask_never(Win* w) {
    int n = 0;
    for (size_t i = 0; i < archive_all()->n; i++)
        n += archive_shows(&app.closed.p[i]);
    if (n && !plat_dialog(w, 1, "Stop keeping closed tabs?",
                          S("What is in the archive now will be erased. The last tabs you close "
                            "can still be reopened until you quit."),
                          S(""), NULL, NULL))
        return;
    app.prof.set.archive = ARCHIVE_NEVER;
    archive_clear();
    profile_save_settings(&app.prof);
    settings_reload();
}

/**
 * Do one task.
 * @param t (ShelfTask)
 * @return (int) how many tabs or folders it brought back
 */
static int do_task(ShelfTask t) {
    Win* w = win_main() ? win_main() : win_new(NULL, true);
    if (t.what == TASK_NEVER)
        ask_never(w);
    else if (t.what == TASK_BACK)
        return archive_back(w, t.v[0], t.v[1], t.show, true);
    else {
        Backup b = {0};
        bool ok  = backup_read(t.when, &b);
        if (ok && backup_locked(&b)) {
            win_toast(w, "This backup has tabs of a locked space: unlock it first", 0);
            backup_free(&b);
            return 0;
        }
        int n = ok ? backup_restore(w, &b, (BackupPart){t.v[0], t.v[1], t.v[2], t.v[3]}) : 0;
        char m[160];
        snprintf(m, sizeof m, trn((u64)n, "One tab is back", "%d tabs are back"), n);
        win_toast(w, n ? m : "Nothing could be read from this backup", 0);
        backup_free(&b);
    }
    return 0;
}

/**
 * Do what pages have asked for.
 * @return (void)
 */
static void do_tasks(void) {
    int n      = 0;
    bool shown = false;
    for (size_t i = 0; i < app.shelf.tasks.n; i++) {
        ShelfTask t = app.shelf.tasks.p[i];
        shown |= t.show;
        n += do_task(t);
    }
    app.shelf.tasks.n = 0;
    if (!n || (shown && n == 1))
        return;
    char m[120];
    snprintf(m, sizeof m,
             n == 1 ? tr("It is back where it was") : tr("%d are back where they were"), n);
    win_toast(win_main(), m, 0);
}

/**
 * Do the tasks, and now and then archive what is over, forget what was kept for long enough, and
 * thin out the backups.
 * @param now (f64) now_ms()
 * @return (f64) when to call it again
 */
f64 shelf_run(f64 now) {
    static bool busy;
    Shelf* s = &app.shelf;
    if (app.prof.incognito || app.quitting || busy)
        return INFINITY;
    if (s->tasks.n) {
        busy = true;
        do_tasks();
        busy = false;
    }
    if (now < s->due || !app.wins.n)
        return app.wins.n ? s->due : INFINITY;
    backup_flush();
    f64 wait = AGAIN_MS;
    f64 day  = day_end(wall_ms(), 0);
    if (clock_holds()) {
        wait = end_all();
        archive_expire();
        backup_thin(wall_ms());
    } else if (s->unsaved)
        archive_expire();
    for (size_t i = 0; i < app.wins.n && day != s->day; i++)
        win_dirty(app.wins.p[i], DIRTY(L_CHROME));
    s->day        = day;
    return s->due = now + wait;
}
