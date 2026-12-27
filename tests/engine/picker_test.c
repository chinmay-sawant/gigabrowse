#include "../../src/engine/picker.h"
#include "input_page.h"
#include <time.h>

/**
 * PickerHabits.now: 2026-12-25 10:07:30 in local time.
 * @return (f64)
 */
static f64 fixed_now(void) {
    struct tm t = {.tm_year  = 126,
                   .tm_mon   = 11,
                   .tm_mday  = 25,
                   .tm_hour  = 10,
                   .tm_min   = 7,
                   .tm_sec   = 30,
                   .tm_isdst = -1};
    return (f64)mktime(&t) * 1000;
}

/**
 * Load one field that logs its events, and open its picker with a click.
 * @param attrs (const char*) with the type
 * @return (void)
 */
static void field(const char* attrs) {
    char html[800];
    snprintf(html, sizeof html,
             "<input id=f %s><script>on(f, 'input change', e => log(e.type, "
             "f.value))</script>",
             attrs);
    load(html);
    click("f");
    CHECK(pointer_of(P)->popup != NULL);
}

/**
 * Send commands of the keyboard, separated by spaces.
 * @param names (const char*) "left" for moveLeft: and so on
 * @return (void)
 */
static void keys(const char* names) {
    static const char* const map[][2] = {{"left", "moveLeft"},
                                         {"right", "moveRight"},
                                         {"up", "moveUp"},
                                         {"down", "moveDown"},
                                         {"pageup", "scrollPageUp"},
                                         {"pagedown", "scrollPageDown"},
                                         {"home", "moveToBeginningOfLine"},
                                         {"end", "moveToEndOfLine"},
                                         {"esc", "cancelOperation"},
                                         {"cr", "insertNewline"},
                                         {"tab", "insertTab"},
                                         {"backtab", "insertBacktab"}};
    char s[200];
    snprintf(s, sizeof s, "%s", names);
    for (char *rest = s, *w; (w = strsep(&rest, " "));) {
        bool known = false;
        for (size_t i = 0; i < ARRAY_LEN(map); i++)
            if (!strcmp(w, map[i][0])) {
                cmd(map[i][1]);
                known = true;
            }
        CHECK(known);
    }
}

/**
 * Check the calendar of a date field.
 * @return (void)
 */
static void t_date(void) {
    field("type=date value=2026-12-25");
    keys("right down cr");
    VAL("f", "2027-01-02");
    LOGGED("input 2027-01-02 change 2027-01-02");
    CHECK(!pointer_of(P)->popup);
    field("type=date");
    keys("cr");
    VAL("f", "2026-12-25");
    field("type=date value=2024-02-29");
    keys("pagedown cr");
    VAL("f", "2024-03-29");
    field("type=date value=2024-02-29");
    keys("right esc");
    VAL("f", "2024-02-29");
    LOGGED("");
    CHECK(!pointer_of(P)->popup);
    field("type=date value=0001-01-01");
    keys("up up up pageup pageup home cr");
    JS("f.value.length >= 10 || f.value === ''", "true");
    field("type=date value=275760-09-13");
    keys("down down pagedown pagedown end cr");
    JS("f.value.length >= 10 || f.value === ''", "true");
}

/**
 * Check that a calendar keeps to min, max and step.
 * @return (void)
 */
static void t_limits(void) {
    field("type=date value=2026-12-10 min=2026-12-10 max=2026-12-20 step=2");
    keys("left cr");
    JS("f.validity.valid", "true");
    field("type=date value=2026-12-10 min=2026-12-10 max=2026-12-20 step=2");
    keys("right cr");
    JS("f.validity.valid", "true");
    field("type=date value=2026-12-10 min=2026-12-10 max=2026-12-20 step=2");
    keys("down down down down cr");
    JS("f.validity.valid", "true");
    field("type=date min=2030-05-05");
    keys("cr");
    JS("f.value === '' || f.value === '2030-05-05'", "true");
}

/**
 * Check weeks, months, times and a date with a time.
 * @return (void)
 */
static void t_kinds(void) {
    field("type=week value=2026-W53");
    keys("down cr");
    VAL("f", "2027-W01");
    field("type=month value=2026-12");
    keys("right cr");
    VAL("f", "2027-01");
    field("type=time value=14:15 step=300");
    keys("down");
    VAL("f", "15:15");
    keys("tab down cr");
    VAL("f", "15:20");
    LOGGED("input 15:15 input 15:20 change 15:20");
    field("type=time value=14:15 step=300");
    keys("down esc");
    VAL("f", "14:15");
    field("type=datetime-local value=2026-12-25T09:30");
    keys("right tab down cr");
    VAL("f", "2026-12-26T10:30");
    field("type=time step=1 value=01:02:03");
    keys("tab tab down cr");
    VAL("f", "01:02:04");
    field("type=time min=22:00 max=02:00 value=23:00");
    keys("down cr");
    JS("f.validity.valid", "true");
}

/**
 * Check the picker of colors.
 * @return (void)
 */
static void t_color(void) {
    field("type=color value=#336699");
    type("a1b2c3");
    keys("cr");
    VAL("f", "#a1b2c3");
    JS("L.at(-1)", "change #a1b2c3");
    field("type=color value=#336699");
    keys("right esc");
    VAL("f", "#336699");
    field("type=color value=#ff0000 list=l><datalist id=l><option value=#ff0000><option "
          "value=#00aa55></datalist");
    keys("tab tab right cr");
    VAL("f", "#00aa55");
}

/**
 * Check showPicker and fields that take no picker.
 * @return (void)
 */
static void t_show(void) {
    load("<input id=f type=date><input id=g type=date readonly><input id=h type=date disabled>");
    JS("try { f.showPicker(); 'shown' } catch (e) { e.name }", "NotAllowedError");
    CHECK(!pointer_of(P)->popup);
    click("g");
    CHECK(!pointer_of(P)->popup);
    click("h");
    CHECK(!pointer_of(P)->popup);
    load("<input id=f type=date value=2026-01-31><button id=b onclick='f.showPicker()'>b</button>");
    click("b");
    CHECK(pointer_of(P)->popup != NULL);
    js("f.remove(); 1");
    settle();
    CHECK(!pointer_of(P)->popup);
}

static int asked;

/**
 * Answer how the user writes dates.
 * @param locale (char*)
 * @param cap (size_t)
 * @return (void)
 */
static void asked_german(char* locale, size_t cap) {
    asked++;
    snprintf(locale, cap, "de-DE");
}

/**
 * Check the words, the first day of the week and the clock of some languages.
 * @return (void)
 */
static void t_words(void) {
    static const struct {
        const char *locale, *month;
        int first;
        bool rtl, h12;
    } cases[] = {{"en-US", "December", 7, false, true},
                 {"en-GB", "December", 1, false, false},
                 {"de-DE", "Dezember", 1, false, false},
                 {"ar-EG", "\xD8\xAF\xD9\x8A\xD8\xB3\xD9\x85\xD8\xA8\xD8\xB1", 6, true, true},
                 {"en-US-u-fw-mon-hc-h23", "December", 1, false, false},
                 {"", "December", 7, false, true},
                 {"x\xFF-nonsense", "December", 7, false, true}};

    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        snprintf(picker_habits.locale, sizeof picker_habits.locale, "%s", cases[i].locale);
        load("<input id=f type=date value=2026-12-25>");
        Picker* k = picker_new(el("f"), false);
        CHECK_STR(k->words.month[11], str_c(cases[i].month));
        CHECK(k->words.first == cases[i].first);
        CHECK(k->words.rtl == cases[i].rtl);
        CHECK(k->words.h12 == cases[i].h12);
        picker_free(k);
        click("f");
        keys(cases[i].rtl ? "left cr" : "right cr");
        VAL("f", "2026-12-26");
    }
    picker_habits.locale[0] = 0;
    picker_habits.ask       = asked_german;
    load("<input id=f type=date value=2026-12-25>");
    for (int i = 0; i < 2; i++) {
        Picker* k = picker_new(el("f"), false);
        CHECK_STR(k->words.month[11], S("Dezember"));
        CHECK_STR(str_c(k->today), S("Heute"));
        picker_free(k);
    }
    CHECK(asked == 1);
    picker_habits.ask = NULL;
    snprintf(picker_habits.locale, sizeof picker_habits.locale, "en-GB");
}

/**
 * A date is painted in the order of the user, but has the size of its value: a page that measures
 * the field learns nothing about his language.
 * @return (void)
 */
static void t_own_order(void) {
    static const struct {
        const char *locale, *date, *month, *moment;
    } cases[] = {{"en-US", "12/05/2026", "12/2026", "12/05/2026 21:30"},
                 {"en-GB", "05/12/2026", "12/2026", "05/12/2026 21:30"},
                 {"de-DE", "05.12.2026", "12.2026", "05.12.2026 21:30"},
                 {"hi-IN", "05/12/2026", "12/2026", "05/12/2026 21:30"},
                 {"ja-JP", "2026/12/05", "2026/12", "2026/12/05 21:30"}};

    int wide = 0;
    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        Buf b[4] = {0};
        snprintf(picker_habits.locale, sizeof picker_habits.locale, "%s", cases[i].locale);
        CHECK(picker_own(CTL_DATE, S("2026-12-05"), &b[0]));
        CHECK_STR(buf_str(&b[0]), str_c(cases[i].date));
        CHECK(picker_own(CTL_MONTH, S("2026-12"), &b[1]));
        CHECK_STR(buf_str(&b[1]), str_c(cases[i].month));
        CHECK(picker_own(CTL_DATETIME, S("2026-12-05T21:30"), &b[2]));
        CHECK_STR(buf_str(&b[2]), str_c(cases[i].moment));
        CHECK(!picker_own(CTL_TIME, S("21:30"), &b[3]) && !picker_own(CTL_DATE, S("1"), &b[3]));
        for (int k = 0; k < 4; k++)
            buf_free(&b[k]);
        load("<input id=f type=date value=2026-12-05 style='width:auto'>");
        const int now = atoi(str_dupz(js("String(f.offsetWidth)")));
        CHECK(now > 0 && (!i || now == wide));
        wide = now;
        CHECK_STR(val("f"), S("2026-12-05"));
    }
    snprintf(picker_habits.locale, sizeof picker_habits.locale, "en-GB");
}

/**
 * Type into a field in the user's own way and leave it.
 * @param locale (const char*)
 * @param kind (const char*)
 * @param text (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void typed(const char* locale, const char* kind, const char* text, const char* want) {
    char attrs[60];
    snprintf(picker_habits.locale, sizeof picker_habits.locale, "%s", locale);
    snprintf(attrs, sizeof attrs, "type=%s", kind);
    field(attrs);
    type(text);
    js("f.blur(); 1");
    CHECK_STR(val("f"), str_c(want));
}

/**
 * Check that dates and times are read the way the user writes them.
 * @return (void)
 */
static void t_typed(void) {
    static const struct {
        const char *locale, *kind, *text, *want;
    } cases[] = {{"de-DE", "date", "25.12.2026", "2026-12-25"},
                 {"de-DE", "date", "5.1.", "2026-01-05"},
                 {"de-DE", "date", "3.4.85", "1985-04-03"},
                 {"en-US", "date", "12/25/2026", "2026-12-25"},
                 {"en-US", "date", "4/3/27", "2027-04-03"},
                 {"en-US", "date", "25/12/2026", "2026-12-25"},
                 {"en-GB", "date", "4/3/27", "2027-03-04"},
                 {"en-US", "date", "2026-12-25", "2026-12-25"},
                 {"ja-JP", "date", "2026/1/5", "2026-01-05"},
                 {"en-US", "date", "2/30/2026", ""},
                 {"en-US", "date", "soon", ""},
                 {"en-US", "date", "1", ""},
                 {"en-US", "date", "99999999999999999999/1/1", ""},
                 {"en-US", "date", "1/2/3/4/5/6/7/8/9", ""},
                 {"en-US", "time", "9", "09:00"},
                 {"en-US", "time", "930", "09:30"},
                 {"en-US", "time", "9:30 pm", "21:30"},
                 {"en-US", "time", "12am", "00:00"},
                 {"de-DE", "time", "21.30", "21:30"},
                 {"de-DE", "time", "25.30", ""},
                 {"en-US", "month", "12/2027", "2027-12"},
                 {"en-US", "month", "3 28", "2028-03"},
                 {"en-US", "week", "5/2027", "2027-W05"},
                 {"en-US", "datetime-local", "12/25/2026 9:30 PM", "2026-12-25T21:30"}};

    for (size_t i = 0; i < ARRAY_LEN(cases); i++)
        typed(cases[i].locale, cases[i].kind, cases[i].text, cases[i].want);
    snprintf(picker_habits.locale, sizeof picker_habits.locale, "en-US");
    field("type=date");
    type("12/25/2026");
    enter();
    LOGGED("input  input  input  input  input  input  input  input  input  input  input "
           "2026-12-25 change 2026-12-25");
    snprintf(picker_habits.locale, sizeof picker_habits.locale, "en-GB");
}

/**
 * Check that a picker paints nothing beside its card and the shadow of that.
 * @return (void)
 */
static void t_paint(void) {
    load("<input id=f type=datetime-local "
         "style='position:absolute;left:150px;top:120px;outline:0'>");
    int n = 0;
    for (int open = 0; open < 2; open++) {
        Surface* s = surface_new(800, 600);
        if (open)
            click("f");
        page_update_rendering(P);
        page_paint(P, s);
        for (int y = 0; y < 90; y++)
            for (int x = 0; x < 800; x++) {
                const u8* c = (const u8*)(s->px + (size_t)y * (size_t)s->stride + x);
                n += c[0] < 250;
            }
        surface_free(s);
    }
    CHECK(n == 0);
}

/**
 * Check that a page may do anything in the events that a picker or a typed date causes.
 * @return (void)
 */
static void t_hostile(void) {
    static const char* const does[]  = {"f.remove()",
                                        "f.type = 'text'",
                                        "f.type = 'file'",
                                        "f.type = 'color'",
                                        "f.disabled = true",
                                        "f.value = '1999-01-01'",
                                        "f.max = '2000-01-01'; f.step = 1e300",
                                        "f.min = '275760-09-13'",
                                        "f.replaceWith(f.cloneNode())",
                                        "f.blur()",
                                        "try { f.showPicker() } catch {}",
                                        "document.body.innerHTML = ''",
                                        "document.open(); document.write('gone')",
                                        "location.reload()"};
    static const char* const kinds[] = {"date", "datetime-local", "time", "color", "week"};
    for (size_t i = 0; i < ARRAY_LEN(does) * ARRAY_LEN(kinds) * 2; i++) {
        const bool typing = i % 2, late = i / 2 / ARRAY_LEN(does) % 2;
        char html[400];
        snprintf(html, sizeof html, "<input id=f type=%s><script>f.on%s = () => { %s }</script>",
                 kinds[i / 2 / ARRAY_LEN(does)], late ? "change" : "input",
                 does[i / 2 % ARRAY_LEN(does)]);
        load(html);
        click("f");
        if (typing)
            type("1/2/2030 9:30");
        keys("down down right tab down down cr tab");
        cmd("pageDown");
        at(700, 500);
        click_n(1);
        settle();
    }
    CHECK(P != NULL);
}

/**
 * Press every place of a picker, in turn and with the views it leads to; only valid values come.
 * @param attrs (const char*)
 * @return (void)
 */
static void sweep(const char* attrs) {
    f32 w, h;
    char html[300];
    snprintf(html, sizeof html, "<input id=f %s>", attrs);
    load(html);
    Picker* k = picker_new(el("f"), true);
    picker_size(k, &w, &h);
    CHECK(w > 50 && h > 50 && w < 600 && h < 600);
    for (int pass = 0; pass < 3; pass++)
        for (f32 y = -5; y < h + 5; y += 13)
            for (f32 x = -5; x < w + 5; x += 11) {
                picker_mouse(k, x, y, 0);
                picker_mouse(k, x, y, 1);
                picker_mouse(k, x, y, 2);
                picker_wheel(k, x, y, pass ? 40 : -40);
                control_set_value(el("f"), picker_value(k));
            }
    JS("f.validity.valid", "true");
    picker_free(k);
}

/**
 * Run all of it.
 * @return (int)
 */
int main(void) {
    setup();
    picker_habits.now = fixed_now;
    snprintf(picker_habits.locale, sizeof picker_habits.locale, "en-GB");
    t_date();
    t_limits();
    t_kinds();
    t_color();
    t_show();
    t_words();
    t_own_order();
    t_typed();
    t_paint();
    t_hostile();
    sweep("type=date");
    sweep("type=date min=2026-12-20 max=2027-02-03 step=3");
    sweep("type=datetime-local step=1");
    sweep("type=month max=2030-01");
    sweep("type=week");
    sweep("type=time min=09:00 max=17:00 step=900");
    sweep("type=color");
    teardown();
    TEST_DONE();
}
