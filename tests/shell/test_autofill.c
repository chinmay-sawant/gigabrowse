#define plat_dialog answer_dialog
#include "../../src/shell/autofill_ui.c"
#undef plat_dialog
#include "../test.h"
#include "../scratch.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SITE "https://shop.example/buy"
#define GOES "onsubmit=\"event.preventDefault();document.body.innerHTML='Thanks'\""
#define FORM(fields)                                                                               \
    "<!doctype html><style>body{margin:20px}input,button{display:block;width:260px;height:24px;"   \
    "margin:8px 0}</style><form id=f " GOES ">" fields "<button id=go>Go</button></form>"
#define ADDRESS                                                                                    \
    "<input id=n autocomplete=name><input id=s autocomplete=address-line1>"                        \
    "<input id=z autocomplete=postal-code><input id=c autocomplete=address-level2>"                \
    "<input id=m autocomplete=email>"
#define CARD                                                                                       \
    "<input id=o autocomplete=cc-name><input id=k autocomplete=cc-number>"                         \
    "<input id=x autocomplete=cc-exp placeholder=MM/YY><input id=v autocomplete=cc-csc>"
#define NUMBER "4111111111111111"

static Win* w;

static struct {
    int asked, answer;
    char text[600];
} dialog;

/**
 * Stand in for plat_dialog: note the question and give the answer that is wanted.
 * @param win (Win*)
 * @param kind (int)
 * @param heading (const char*)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @param mute (bool*)
 * @return (int)
 */
int answer_dialog(Win* win, int kind, const char* heading, Str msg, Str deflt, Buf* out,
                  bool* mute) {
    CHECK(kind == DIALOG_CARD);
    dialog.asked++;
    snprintf(dialog.text, sizeof dialog.text, "%s|" STR_FMT, heading, STR_ARG(msg));
    return dialog.answer;
}

/**
 * Bring the window up to date.
 * @return (void)
 */
static void settle(void) {
    app_pump(now_ms());
    win_frame(w, now_ms());
    chrome_layout(w);
}

/**
 * Check the result of a script in the page as text.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(const char* js, const char* want) {
    Buf b = {0};
    page_eval(win_tab(w)->page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Load markup as a page of the web into the tab.
 * @param html (const char*)
 * @return (void)
 */
static void load(const char* html) {
    Page* p = win_tab(w)->page;
    page_load_html(p, str_c(html), S(SITE));
    page_run(p, 2000);
    win_focus(w, FOCUS_PAGE);
    settle();
}

/**
 * Click a window point.
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void press(f32 x, f32 y) {
    win_mouse_move(w, x, y, (Mods){0}, x, y);
    win_frame(w, now_ms());
    win_mouse_down(w, x, y, 0, 1, (Mods){0}, x, y);
    win_mouse_up(w, x, y, 0, 1, (Mods){0}, x, y);
    settle();
}

/**
 * Click an element of the page.
 * @param e (Element*)
 * @return (void)
 */
static void click_on(Element* e) {
    Box* b = e ? box_of(&e->n) : NULL;
    CHECK(b != NULL);
    if (!b)
        return;
    f32 sx, sy;
    const Rect r = box_page_rect(b, true);
    page_scroll_pos(win_tab(w)->page, &sx, &sy);
    press(w->g.page.x + r.x - sx + r.w / 2, w->g.page.y + r.y - sy + r.h / 2);
    page_run(win_tab(w)->page, 500);
    settle();
}

/**
 * Click the element of the page that a selector names.
 * @param sel (const char*)
 * @return (void)
 */
static void click(const char* sel) {
    Buf js = {0};
    buf_printf(&js,
               "(e=>{document.getElementById('at')?.removeAttribute('id');"
               "e.id=e.id||'at';return e.id})(document.querySelector('%s'))",
               sel);
    Buf id = {0};
    page_eval(win_tab(w)->page, buf_str(&js), &id);
    click_on(doc_by_id(page_document(win_tab(w)->page), atom(buf_str(&id))));
    buf_free(&js);
    buf_free(&id);
}

/**
 * Press and release a key.
 * @param name (const char*)
 * @return (void)
 */
static void key(const char* name) {
    KeyInfo k = {.key = str_c(name), .code = str_c(name)};
    win_key(w, &k, true);
    win_key(w, &k, false);
    settle();
}

/**
 * Type into a field; the list, which may cover the next one, is closed.
 * @param sel (const char*)
 * @param text (const char*)
 * @return (void)
 */
static void type(const char* sel, const char* text) {
    click(sel);
    win_edit(w, "selectAll");
    win_insert_text(w, str_c(text));
    settle();
    if (login_mode(w) == LOGIN_FILL)
        key("Escape");
}

/**
 * Press a control of the card, long enough after it came.
 * @param c (int) a LoginControl
 * @return (void)
 */
static void control(int c) {
    if (w->login)
        w->login->since -= 1000;
    const Rect r = login_rect(w, c);
    CHECK(!rect_empty(r));
    if (!rect_empty(r))
        press(r.x + r.w / 2, r.y + r.h / 2);
}

/**
 * Send an address as a user does.
 * @param name (const char*)
 * @param street (const char*)
 * @param mail (const char*)
 * @return (void)
 */
static void send_address(const char* name, const char* street, const char* mail) {
    load(FORM(ADDRESS));
    type("#n", name);
    type("#s", street);
    type("#z", "10115");
    type("#c", "Berlin");
    type("#m", mail);
    click("#go");
    settle();
}

/**
 * Send a card as a user does.
 * @param number (const char*)
 * @param ends (const char*)
 * @return (void)
 */
static void send_card(const char* number, const char* ends) {
    load(FORM(CARD));
    type("#o", "Ann Lee");
    type("#k", number);
    type("#x", ends);
    type("#v", "987");
    click("#go");
    settle();
}

/**
 * Start again with nothing kept.
 * @return (void)
 */
static void fresh(void) {
    char path[700];
    fills_close();
    snprintf(path, sizeof path, "%s/addresses", app.prof.dir);
    remove(path);
    secret_free(&secret_stand_in.cards);
    secret_stand_in            = (SecretStandIn){.owner = true};
    app.prof.set.autofill      = true;
    app.prof.set.autofill_keep = true;
    app.prof.incognito         = false;
    fills_open(&app.prof);
    fill_drop(win_tab(w));
    load("nothing");
}

/**
 * Tell whether some text is in the file of addresses.
 * @param s (const char*)
 * @return (bool)
 */
static bool in_file(const char* s) {
    char path[700];
    Buf b = {0};
    snprintf(path, sizeof path, "%s/addresses", app.prof.dir);
    FILE* f = fopen(path, "rb");
    for (int c; f && (c = fgetc(f)) != EOF;)
        buf_putc(&b, (char)c);
    if (f)
        fclose(f);
    const bool there = str_find(buf_str(&b), str_c(s)) >= 0;
    buf_free(&b);
    return there;
}

/**
 * An address that was sent is offered to be kept, a known one is not.
 * @return (void)
 */
static void keeps_address(void) {
    fresh();
    send_address("Ann Mary Lee", "Lindenweg 12", "ann@mail.example");
    CHECK(login_mode(w) == LOGIN_KEEP && !fills_count(false));
    win_navigate(w, S("about:settings"));
    page_run(win_tab(w)->page, 500);
    settle();
    CHECK(login_mode(w) == LOGIN_OFF);
    load("nothing");
    CHECK(login_mode(w) == LOGIN_KEEP);
    fill_press(w, LC_NONE);
    control(LC_SAVE);
    CHECK(login_mode(w) == LOGIN_OFF && fills_count(false) == 1);
    const FillSet* s = fills_at(false, 0);
    CHECK_STR(str_c(s->f[SET_GIVEN]), S("Ann Mary"));
    CHECK_STR(str_c(s->f[SET_FAMILY]), S("Lee"));
    CHECK(in_file("Lindenweg 12"));
    send_address("Ann Mary Lee", "Lindenweg 12", "ann@mail.example");
    CHECK(login_mode(w) == LOGIN_OFF);
    send_address("Bob Ray", "Hafen 3", "bob@mail.example");
    CHECK(login_mode(w) == LOGIN_KEEP);
    control(LC_LATER);
    CHECK(login_mode(w) == LOGIN_OFF && fills_count(false) == 1);
    send_address("Bob Ray", "Hafen 3", "bob@mail.example");
    CHECK(login_mode(w) == LOGIN_OFF);
}

/**
 * A card goes to the keychain without its code, and to no file.
 * @return (void)
 */
static void keeps_card(void) {
    fresh();
    send_card("4111 1111 1111 1112", "03/28");
    CHECK(login_mode(w) == LOGIN_OFF);
    send_card("4111 1111 1111 1111", "03/28");
    CHECK(login_mode(w) == LOGIN_KEEP);
    Buf said = {0};
    ax_name(w, ax_parent_of(w, (HitId){H_LOGIN, LC_SAVE}), &said);
    CHECK_STR(buf_str(&said), S("Addresses and cards"));
    said.n = 0;
    fill_name(w, LC_NONE, &said);
    CHECK(str_find(buf_str(&said), S("The security code is not saved.")) > 0);
    buf_free(&said);
    CHECK(!secret_stand_in.cards.n);
    control(LC_SAVE);
    CHECK(fills_count(true) == 1);
    const FillSet* s = fills_at(true, 0);
    CHECK_STR(str_c(s->f[SET_NUMBER]), S("1111"));
    CHECK_STR(str_c(s->f[SET_YEAR]), S("2028"));
    const Str kept = buf_str(&secret_stand_in.cards);
    CHECK(str_find(kept, S(NUMBER)) >= 0 && str_find(kept, S("987")) < 0);
    CHECK(!in_file("1111") && !in_file("Ann"));
    const u32 id = s->id;
    send_card(NUMBER, "04 / 2031");
    CHECK(login_mode(w) == LOGIN_KEEP && fill_offer(w)->known == id);
    control(LC_SAVE);
    CHECK(fills_count(true) == 1);
    CHECK_STR(str_c(fills_find(id)->f[SET_YEAR]), S("2031"));
    fills_open(&app.prof);
    CHECK(fills_count(true) == 1);
    CHECK_STR(str_c(fills_at(true, 0)->f[SET_HOLDER]), S("Ann Lee"));
}

/**
 * Nothing is kept in a private window or when that is off.
 * @return (void)
 */
static void keeps_nothing(void) {
    fresh();
    app.prof.incognito = true;
    send_address("Ann Lee", "Lindenweg 12", "ann@mail.example");
    send_card(NUMBER, "03/28");
    CHECK(login_mode(w) == LOGIN_OFF && !win_tab(w)->fills[0] && !win_tab(w)->fills[1]);
    app.prof.incognito         = false;
    app.prof.set.autofill_keep = false;
    send_address("Ann Lee", "Lindenweg 12", "ann@mail.example");
    CHECK(login_mode(w) == LOGIN_OFF);
    fresh();
    send_card(NUMBER, "03/28");
    secret_stand_in.state = SECRET_DENIED;
    control(LC_SAVE);
    CHECK(login_mode(w) == LOGIN_KEEP);
    secret_stand_in.state = SECRET_OK;
    control(LC_SAVE);
    CHECK(login_mode(w) == LOGIN_OFF && fills_count(true) == 1);
}

/**
 * Keep an address.
 * @param given (const char*)
 * @param line (const char*)
 * @return (u32) its id
 */
static u32 have(const char* given, const char* line) {
    Str f[SET__N];
    for (int i = 0; i < SET__N; i++)
        f[i] = S("");
    f[SET_GIVEN]   = str_c(given);
    f[SET_FAMILY]  = S("Lee");
    f[SET_LINE1]   = str_c(line);
    f[SET_ZIP]     = S("10115");
    f[SET_CITY]    = S("Berlin");
    f[SET_COUNTRY] = S("DE");
    return fills_put(0, false, f);
}

/**
 * Keep a card.
 * @return (u32) its id
 */
static u32 have_card(void) {
    Str f[SET__N];
    for (int i = 0; i < SET__N; i++)
        f[i] = S("");
    f[SET_NUMBER] = S(NUMBER);
    f[SET_HOLDER] = S("Ann Lee");
    f[SET_MONTH]  = S("03");
    f[SET_YEAR]   = S("2028");
    return fills_put(0, true, f);
}

/**
 * A disk that takes nothing loses no address, and nobody is told that it was saved.
 * @return (void)
 */
static void disk_refuses(void) {
    fresh();
    const u32 id = have("Ann", "Lindenweg 12");
    CHECK(id && in_file("Lindenweg 12"));
    if (!scratch_shut(app.prof.dir, true))
        return;
    CHECK(!have("Bob", "Hafen 3"));
    CHECK(fills_count(false) == 1);
    CHECK(!fills_remove(id));
    CHECK(fills_count(false) == 1);
    send_address("Cy Ray", "Ufer 9", "cy@mail.example");
    control(LC_SAVE);
    CHECK(login_mode(w) == LOGIN_KEEP);
    scratch_shut(app.prof.dir, false);
    CHECK(fills_remove(id) && !in_file("Lindenweg"));
    scratch_shut(app.prof.dir, true);
    CHECK(!fills_undo() && !fills_count(false));
    scratch_shut(app.prof.dir, false);
    CHECK(fills_undo() && in_file("Lindenweg 12"));
    CHECK(!fills_undo());
}

/**
 * A keychain that says no once loses no card, and is asked again when the user goes on.
 * @return (void)
 */
static void keychain_refuses(void) {
    fresh();
    const u32 id = have_card();
    CHECK(fills_remove(id) && !fills_count(true));
    secret_stand_in.state = SECRET_FAILED;
    CHECK(!fills_undo());
    secret_stand_in.state = SECRET_OK;
    CHECK(fills_undo());
    Buf whole = {0};
    CHECK(fills_number(id, &whole));
    CHECK_STR(buf_str(&whole), S(NUMBER));
    secret_free(&whole);
    secret_stand_in.state = SECRET_DENIED;
    fills_open(&app.prof);
    CHECK(!fills_count(true) && fills_state() == SECRET_DENIED);
    CHECK(!have_card());
    secret_stand_in.state = SECRET_OK;
    CHECK(!fills_count(true));
    fills_retry();
    CHECK(fills_count(true) == 1);
}

/**
 * A file of addresses that is damaged, or of a newer version, is read as far as it goes.
 * @return (void)
 */
static void odd_files(void) {
    fresh();
    profile_file_write(&app.prof, "addresses",
                       S("address\t1073741823\tgiven\tAnn\tline1\tWeg 1\nfuture\tthing\t7\n"
                         "address\naddress\t-4\tgiven\tBad\naddress\t99999999999\tgiven\n\0\n"
                         "address\t5\tgiven\tCy\tgiven\tDi\tmood\tgood\tfamily"));
    fills_open(&app.prof);
    CHECK(fills_find(5) != NULL);
    CHECK_STR(str_c(fills_find(5)->f[SET_GIVEN]), S("Cy"));
    const u32 id = have("Bob", "Hafen 3");
    CHECK(id);
    const size_t n = fills_count(false);
    CHECK(in_file("future\tthing\t7"));
    fills_open(&app.prof);
    CHECK(fills_count(false) == n && fills_find(id));
    CHECK(fills_find(id) && !strcmp(fills_find(id)->f[SET_GIVEN], "Bob"));
}

/**
 * Lists of choices take a state by either of its names, and a month by what the user reads.
 * @return (void)
 */
static void fills_choices(void) {
    fresh();
    have("Ann", "Lindenweg 12");
    Str f[SET__N];
    for (int i = 0; i < SET__N; i++)
        f[i] = str_c(fills_at(false, 0)->f[i]);
    f[SET_REGION] = S("California");
    const u32 id  = fills_put(0, false, f);
    CHECK(id);
    load(FORM(ADDRESS "<select id=r autocomplete=address-level1><option>-<option>CO<option>CA"
                      "</select><input id=t maxlength=2>"));
    click("#n");
    control(LC_ROW);
    eval("r.value", "CA");
    have_card();
    load(FORM("<input id=k autocomplete=cc-number><select id=a autocomplete=cc-exp-month>"
              "<option value=0>01<option value=1>02<option value=2>03<option value=3>04</select>"
              "<select id=y autocomplete=cc-exp-year><option>2027<option>2028</select>"));
    click("#k");
    control(LC_ROW);
    eval("a.value+y.value", "22028");
}

/**
 * The list of addresses follows what is typed, and fills once one is chosen.
 * @return (void)
 */
static void fills_address(void) {
    fresh();
    have("Ann", "Lindenweg 12");
    have("Bob", "Hafen 3");
    load(FORM(ADDRESS));
    click("#n");
    CHECK(login_mode(w) == LOGIN_FILL && w->login->n == 2);
    eval("n.value+s.value", "");
    win_insert_text(w, S("bo"));
    settle();
    CHECK(login_mode(w) == LOGIN_FILL && w->login->n == 1);
    win_insert_text(w, S("x"));
    settle();
    CHECK(login_mode(w) == LOGIN_OFF);
    win_edit(w, "deleteBackward");
    key("Backspace");
    CHECK(login_mode(w) == LOGIN_FILL);
    Buf b = {0};
    login_name(w, LC_ROW, &b);
    CHECK(str_find(buf_str(&b), S("Bob Lee")) >= 0);
    buf_free(&b);
    control(LC_ROW);
    CHECK(login_mode(w) == LOGIN_OFF);
    eval("[n.value,s.value,z.value,c.value,m.value].join()", "Bob Lee,Hafen 3,10115,Berlin,");
    CHECK(secret_stand_in.asked == 0);
    load(FORM(ADDRESS));
    click("#n");
    key("ArrowDown");
    w->login->since -= 1000;
    key("Enter");
    eval("n.value", "Bob Lee");
    app.prof.set.autofill = false;
    load(FORM(ADDRESS));
    click("#n");
    CHECK(login_mode(w) == LOGIN_OFF);
}

/**
 * A card is filled when the owner agrees, each time, and never its code.
 * @return (void)
 */
static void fills_card(void) {
    fresh();
    have_card();
    load(FORM(CARD));
    click("#k");
    CHECK(login_mode(w) == LOGIN_FILL);
    eval("k.value", "");
    secret_stand_in.owner = false;
    control(LC_ROW);
    CHECK(secret_stand_in.asked == 1);
    CHECK(strstr(secret_stand_in.why, "1111") && strstr(secret_stand_in.why, "shop.example"));
    eval("[o.value,k.value,x.value,v.value].join()", ",,,");
    secret_stand_in.owner = true;
    for (int i = 2; i < 4; i++) {
        load(FORM(CARD));
        click("#k");
        control(LC_ROW);
        CHECK(secret_stand_in.asked == i);
        eval("[o.value,k.value,x.value,v.value].join()", "Ann Lee," NUMBER ",03/28,");
    }
    click("#v");
    CHECK(login_mode(w) == LOGIN_OFF);
}

/**
 * A card for a frame of another site: who gets it is asked first, and a no ends it. (That the frame
 * is one says the engine: autofill_test.c.)
 * @return (void)
 */
static void fills_frame(void) {
    fresh();
    have_card();
    for (int yes = 0; yes < 2; yes++) {
        load(FORM(CARD));
        click("#k");
        FillSpot* s = &w->login->fill;
        s->foreign  = true;
        snprintf(s->origin, sizeof s->origin, "https://pay.test");
        dialog.answer = yes;
        fill_with(w, (u32)w->login->ids[0]);
        CHECK(dialog.asked == yes + 1 && secret_stand_in.asked == yes);
        CHECK(strstr(dialog.text, "Give the card to pay.test?") &&
              strstr(dialog.text, "belongs to shop.example, but the form belongs to pay.test"));
        eval("k.value", "");
    }
    load(FORM(CARD));
    click("#k");
    w->login->fill.foreign = true;
    fill_with(w, (u32)w->login->ids[0]);
    eval("k.value", NUMBER);
}

/**
 * A private window fills what is kept, keeps nothing, does not note the use, leaves the page of
 * addresses to an ordinary window, and takes nothing along when it closes.
 * @return (void)
 */
static void in_private(void) {
    Win* home = w;
    fresh();
    const u32 ann = have("Ann", "Lindenweg 12"), bob = have("Bob", "Hafen 3");
    have_card();
    app_enter(private_window(S("about:blank")) ? app_private() : NULL);
    CHECK(app.prof.incognito && app.wins.n == 1 && fills_count(false) == 2);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 1);
    win_set_key(w, true);
    load(FORM(ADDRESS));
    click("#n");
    CHECK(login_mode(w) == LOGIN_FILL && w->login->n == 2);
    control(LC_ROW + 1);
    eval("n.value+s.value", "Ann LeeLindenweg 12");
    CHECK(fills_at(false, 0)->id == bob && fills_at(false, 1)->id == ann);
    load(FORM(CARD));
    click("#k");
    control(LC_ROW);
    eval("k.value", NUMBER);
    send_address("Eve Poe", "Geheimweg 1", "eve@mail.example");
    CHECK(login_mode(w) == LOGIN_OFF && !in_file("Geheimweg"));
    const size_t before = app_home()->wins.p[0]->tabs.n;
    win_command(w, CMD_AUTOFILL);
    CHECK(app.wins.p[0]->tabs.n == 1 && app_home()->wins.p[0]->tabs.n >= before);
    CHECK_STR(str_c(win_tab(home)->url), S("about:autofill"));
    win_command(w, CMD_CLOSE_WINDOW);
    for (int i = 0; i < 100 && app_private(); i++)
        apps_pump(1);
    app_enter(app_home());
    CHECK(!app_private() && fills_count(false) == 2 && fills_count(true) == 1);
    CHECK(in_file("Lindenweg 12"));
    w = home;
    CHECK(have("Cy", "Am Markt 5") && in_file("Am Markt 5"));
}

/**
 * Check that the page of addresses has some text, or not.
 * @param s (const char*)
 * @param want (bool)
 * @return (void)
 */
static void says(const char* s, bool want) {
    Buf js = {0};
    buf_printf(&js, "document.body.innerText.includes('%s')", s);
    buf_putc(&js, 0);
    eval(js.p, want ? "true" : "false");
    buf_free(&js);
}

/**
 * Addresses and cards are added, changed, removed and brought back in about:autofill.
 * @return (void)
 */
static void page(void) {
    fresh();
    win_navigate(w, S("about:autofill"));
    page_run(win_tab(w)->page, 500);
    settle();
    says("Payment cards", true);
    click("[data-do=add]");
    win_insert_text(w, S("Ann"));
    type(".line1", "Lindenweg 12");
    type(".country", "Germany");
    click("[data-do=save]");
    CHECK(fills_count(false) == 1);
    CHECK_STR(str_c(fills_at(false, 0)->f[SET_COUNTRY]), S("DE"));
    says("Lindenweg 12", true);
    click("[data-do=addcard]");
    win_insert_text(w, S("4111 1111 1111 1112"));
    type(".ends", "3/28");
    click("[data-do=save]");
    says("This is not the number", true);
    type(".number", "4111 1111 1111 1111");
    type(".ends", "13/28");
    click("[data-do=save]");
    says("Enter the date", true);
    type(".ends", "3/28");
    click("[data-do=save]");
    CHECK(fills_count(true) == 1);
    says("Visa ending in 1111", true);
    eval("document.documentElement.outerHTML.includes('411111')", "false");
    const u32 id = fills_at(true, 0)->id;
    click(".row:last-of-type [data-do=edit]");
    eval("document.documentElement.outerHTML.includes('411111')", "false");
    type(".ends", "05/2030");
    click("[data-do=save]");
    CHECK_STR(str_c(fills_find(id)->f[SET_MONTH]), S("05"));
    Buf whole = {0};
    CHECK(fills_number(id, &whole));
    CHECK_STR(buf_str(&whole), S(NUMBER));
    secret_free(&whole);
    click(".row:last-of-type [data-do=del]");
    CHECK(!fills_count(true));
    for (const f64 end = now_ms() + 400; now_ms() < end; usleep(5000))
        page_step(win_tab(w)->page, 20);
    click("[data-do=undo]");
    CHECK(fills_count(true) == 1 && fills_count(false) == 1);
}

/**
 * Test the shell with the real engine and a store in memory.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cbfillXXXXXX";
    bool busy;
    if (!mkdtemp(dir))
        return 1;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 1);
    win_set_key(w, true);
    win_open(w, S("about:blank"), true, -1);
    settle();
    keeps_address();
    keeps_card();
    keeps_nothing();
    disk_refuses();
    keychain_refuses();
    odd_files();
    fills_choices();
    fills_address();
    fills_card();
    fills_frame();
    in_private();
    page();
    app_free();
    secret_free(&secret_stand_in.cards);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
