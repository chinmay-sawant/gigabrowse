#include "input_page.h"
#include "server.h"

static const Str address[FILL__N] = {
    [FILL_NAME] = S("Ann Lee"),         [FILL_GIVEN] = S("Ann"),
    [FILL_FAMILY] = S("Lee"),           [FILL_COMPANY] = S("Acme"),
    [FILL_LINE1] = S("12 High St"),     [FILL_LINE2] = S("Flat 3"),
    [FILL_ROAD] = S("High St"),         [FILL_HOUSE] = S("12"),
    [FILL_ZIP] = S("N1 9GU"),           [FILL_CITY] = S("London"),
    [FILL_COUNTRY] = S("GB"),           [FILL_COUNTRY_NAME] = S("United Kingdom"),
    [FILL_TEL] = S("+44 20 7946 0000"), [FILL_EMAIL] = S("ann@example.com")};
static const Str card[FILL__N] = {[FILL_CARD_NUMBER] = S("4111111111111111"),
                                  [FILL_CARD_NAME]   = S("Ann Lee"),
                                  [FILL_CARD_MONTH]  = S("03"),
                                  [FILL_CARD_YEAR]   = S("2031"),
                                  [FILL_CARD_CODE]   = S("123")};

static FillSpot spot;
static int nsent;
static char sent[600];

/**
 * PageHost.fill_sent: write down what came.
 * @param ud (void*)
 * @param s (const FillSent*)
 * @return (void)
 */
static void on_sent(void* ud, const FillSent* s) {
    size_t n = 0;
    nsent++;
    for (int i = 0; i < FILL__N; i++)
        if (s->values[i].n && n < sizeof sent)
            n += (size_t)snprintf(sent + n, sizeof sent - n, "%d=" STR_FMT ";", i,
                                  STR_ARG(s->values[i]));
}

/**
 * Show a page of a site.
 * @param html (const char*)
 * @param url (const char*)
 * @return (void)
 */
static void show(const char* html, const char* url) {
    if (P)
        page_free(P);
    memset(&M, 0, sizeof M);
    nsent = 0;
    *sent = 0;
    P     = page_new(B, &(PageHost){.fill_sent = on_sent, .console = h_console}, 800, 600, 1);
    Buf b = {0};
    buf_puts(&b, S("<!DOCTYPE html><style>body{margin:0}input,select,textarea{display:block;width:"
                   "200px;height:20px}</style>"));
    buf_puts(&b, str_c(html));
    page_load_html(P, buf_str(&b), str_c(url));
    buf_free(&b);
    page_focus(P, true);
    page_run(P, 2000);
}

/**
 * Click a field and tell whether something is offered for it.
 * @param id (const char*)
 * @return (bool)
 */
static bool offered(const char* id) {
    click(id);
    return page_fill_at(P, &spot) && !spot.barred;
}

#define SITE "https://shop.test/"

/**
 * Check fields that say what they take.
 * @return (void)
 */
static void t_certain(void) {
    show("<form><input id=n autocomplete=name><input id=a autocomplete='shipping street-address'>"
         "<textarea id=s autocomplete=street-address></textarea><input id=c "
         "autocomplete=address-level2><input id=z autocomplete=postal-code><select id=k "
         "autocomplete=country><option value=''>-<option value=DE>Germany<option value=GB>United "
         "Kingdom</select><input id=e type=email autocomplete='home email'><input id=o "
         "autocomplete=off name=company><input id=q autocomplete=one-time-code></form>"
         "<script>f = document.forms[0]; got = []; f.addEventListener('change', e => "
         "got.push(e.target.id))</script>",
         SITE);
    CHECK(!offered("o") && !offered("q"));
    CHECK(offered("n") && spot.kind == FILL_NAME && !spot.card);
    CHECK_STR(str_c(spot.origin), S("https://shop.test"));
    CHECK(spot.kinds >> FILL_COUNTRY & 1 && spot.kinds >> FILL_EMAIL & 1);
    CHECK(page_fill(P, &spot, address) == 6);
    VAL("n", "Ann Lee");
    VAL("s", "12 High St\nFlat 3");
    VAL("c", "London");
    VAL("k", "GB");
    VAL("a", "");
    JS("got.join()", "n,s,c,z,k,e");
    CHECK(offered("a") && spot.kinds == 1u << FILL_STREET);
    CHECK(page_fill(P, &spot, address) == 1);
    VAL("a", "12 High St, Flat 3");
}

/**
 * Check fields that are guessed, in some languages and habits.
 * @return (void)
 */
static void t_guessed(void) {
    show("<form><input id=u name=username><input name=firstName id=f><input name=lastName id=l>"
         "<input name=addressLine1 id=a><input name=addressLine2 id=b><input id=c name=x1 "
         "placeholder=City><label for=z>ZIP / Postcode</label><input id=z name=x2><select id=k "
         "name=country_id><option value=1>France<option value=2>United Kingdom</select><input "
         "id=t type=tel name=x3><input id=w name=coupon_code></form>",
         SITE);
    CHECK(!offered("u") && !offered("w"));
    CHECK(offered("f") && page_fill(P, &spot, address) == 8);
    VAL("a", "12 High St");
    VAL("b", "Flat 3");
    VAL("z", "N1 9GU");
    VAL("k", "2");
    VAL("t", "+44 20 7946 0000");
    VAL("u", "");
    show("<input id=v name=vorname><input id=n name=nachname><input id=s name=strasse><input id=h "
         "name=hausnummer><input id=p name=plz><input id=o name=ort>",
         SITE);
    CHECK(offered("s") && page_fill(P, &spot, address) == 6);
    VAL("s", "High St");
    VAL("h", "12");
    VAL("o", "London");
    show("<label>Pr\xC3\xA9nom<input id=v></label><label>Nom de famille <input id=n></label>"
         "<label>Adresse<input id=s></label><label>Code postal<input id=p></label>",
         SITE);
    CHECK(offered("v") && page_fill(P, &spot, address) == 4);
    VAL("s", "12 High St, Flat 3");
    show("<input id=n name=name><input id=e name=email><textarea id=m name=message></textarea>",
         SITE);
    CHECK(!offered("n") && !offered("e") && !offered("m"));
    show("<input id=q name=address placeholder='Find an address'>", SITE);
    CHECK(!offered("q"));
}

/**
 * Check cards: ways to write the end, selects, the code that is never filled, no encryption.
 * @return (void)
 */
static void t_cards(void) {
    show("<form><input id=n autocomplete=cc-number><input id=h autocomplete=cc-name><input id=x "
         "autocomplete=cc-exp placeholder='MM / YYYY'><input id=c autocomplete=cc-csc></form>",
         SITE);
    CHECK(!offered("c"));
    CHECK(offered("n") && spot.card && spot.kind == FILL_CARD_NUMBER);
    CHECK(page_fill(P, &spot, card) == 3);
    VAL("n", "4111111111111111");
    VAL("x", "03/2031");
    VAL("c", "");
    show("<form><input id=n name=cardNumber type=tel><select id=m name=expMonth><option>Month"
         "<option value=2>02 - February<option value=3>03 - March</select><select id=y "
         "name=expYear><option>2030<option>2031</select><input id=c name=cvv></form>",
         SITE);
    CHECK(offered("n") && page_fill(P, &spot, card) == 3);
    VAL("m", "3");
    VAL("y", "2031");
    VAL("c", "");
    show("<input id=n name=cardnumber><input id=x name=expiry maxlength=4><input name=cvc>", SITE);
    CHECK(offered("x") && page_fill(P, &spot, card) == 2);
    VAL("x", "0331");
    show("<input id=n autocomplete=cc-number><input id=x autocomplete=cc-exp>", SITE);
    CHECK(offered("n") && page_fill(P, &spot, card) == 2);
    VAL("x", "03/31");
    show("<input id=n autocomplete=cc-number>", "http://shop.test/");
    CHECK(!offered("n") && spot.barred && !page_fill(P, &spot, card));
    show("<input id=n autocomplete=cc-number>", "http://localhost:8000/");
    CHECK(offered("n"));
    show("<form action='http://shop.test/pay'><input id=n autocomplete=cc-number></form>", SITE);
    CHECK(!offered("n") && spot.barred && !page_fill(P, &spot, card));
    show("<input id=n name=cardnumber>", SITE);
    CHECK(!offered("n"));
}

/**
 * Check that fields nobody sees, and those with something in them, are left alone.
 * @return (void)
 */
static void t_hidden(void) {
    static const char* const ways[] = {"style='display:none'",
                                       "style='visibility:hidden'",
                                       "style='opacity:0'",
                                       "style='position:absolute;left:-9999px'",
                                       "style='position:absolute;top:-500px'",
                                       "style='width:1px;height:1px;border:0;padding:0'",
                                       "style='position:absolute;left:0;top:0;z-index:-1'",
                                       "type=hidden",
                                       "disabled",
                                       "readonly",
                                       "value=there",
                                       "style='clip-path:inset(50%)'",
                                       "style='transform:scale(0)'"};
    for (size_t i = 0; i < ARRAY_LEN(ways); i++) {
        char html[600];
        snprintf(html, sizeof html,
                 "<div style='position:relative;background:white'><input id=n autocomplete=name>"
                 "<input id=e autocomplete=email %s><input id=t autocomplete=tel></div>",
                 ways[i]);
        show(html, SITE);
        CHECK(offered("n"));
        const int did = page_fill(P, &spot, address);
        if (did != 2)
            fprintf(stderr, "with %s: %d\n", ways[i], did);
        CHECK(did == 2);
        JS("e.value === 'ann@example.com'", "false");
        CHECK(ways[i][0] != 's' || !(spot.kinds >> FILL_EMAIL & 1));
    }
    show("<input id=n autocomplete=name><div style='position:relative'><input id=e "
         "autocomplete=email><div style='position:absolute;inset:0;background:red'></div></div>",
         SITE);
    CHECK(offered("n") && page_fill(P, &spot, address) == 1);
    show("<input id=n autocomplete=name><div style='height:3000px'></div><input id=e "
         "autocomplete=email>",
         SITE);
    CHECK(offered("n") && page_fill(P, &spot, address) == 2);
    show("<input id=n autocomplete=name onchange=\"e.style.opacity=0\"><input id=e "
         "autocomplete=email><script>n.oninput = () => { t.type = 'hidden' }</script><input id=t "
         "autocomplete=tel>",
         SITE);
    CHECK(offered("n") && page_fill(P, &spot, address) == 1);
    show("<input id=n autocomplete=name onchange=\"document.body.innerHTML=''\"><input id=e "
         "autocomplete=email>",
         SITE);
    CHECK(offered("n") && page_fill(P, &spot, address) == 1);
    show("<input id=n autocomplete=name><input id=e autocomplete=email>", SITE);
    CHECK(offered("n"));
    const FillSpot was = spot;
    click("e");
    CHECK(!page_fill(P, &was, address));
}

/**
 * Check a frame that is another site to its page.
 * @return (void)
 */
static void t_frames(void) {
    show("<iframe id=f sandbox=allow-scripts srcdoc=\"<input autocomplete=name "
         "style='width:200px;height:20px'>\"></iframe>",
         SITE);
    page_run(P, 1000);
    Rect r = rect("f");
    at(r.x + 30, r.y + 20);
    click_n(1);
    CHECK(!page_fill_at(P, &spot) || (spot.barred && !page_fill(P, &spot, address)));
}

static Route routes[] = {
    {"/shop", "text/html", "<body style='margin:0'>", 0, 0, NULL, 0},
    {"/pay", "text/html",
     "<style>body{margin:0}input{display:block;width:200px;height:20px}</style><input id=k "
     "autocomplete=cc-number><input id=x autocomplete=cc-exp><input id=o autocomplete=cc-name>"
     "<input id=m autocomplete=email><input id=v autocomplete=cc-csc>",
     0, 0, NULL, 0},
    {.path = NULL}};

/**
 * Put a frame with fields for a card into a page of a shop, and click in one of them.
 * @param shop (const char*) host
 * @param pay (const char*) host
 * @param attr (const char*) of the frame
 * @param y (f32) in the frame
 * @return (bool) something is offered
 */
static bool pays(const char* shop, const char* pay, const char* attr, f32 y) {
    char s[600];
    show("", SITE);
    snprintf(s, sizeof s, "http://%s:%d/shop", shop, srv_port);
    page_navigate(P, str_c(s));
    CHECK(page_run(P, 8000));
    page_focus(P, true);
    snprintf(s, sizeof s,
             "document.body.innerHTML = `<iframe %s style='position:absolute;left:10px;top:10px;"
             "width:600px;height:200px;border:0' src='http://%s:%d/pay'></iframe>`; 1",
             attr, pay, srv_port);
    js(s);
    CHECK(page_run(P, 8000));
    at(40, 10 + y);
    click_n(1);
    return page_fill_at(P, &spot) && !spot.barred;
}

/**
 * Check a card in a frame of another site: it may be filled when the host has asked, the rest of
 * the form not, and nothing where the way is open or the frame has no origin.
 * @return (void)
 */
static void t_pays(void) {
    CHECK(pays("127.0.0.1", "localhost", "", 10) && spot.card && spot.foreign);
    FillSpot other = spot;
    other.foreign  = false;
    CHECK(!page_fill(P, &other, card));
    Str all[FILL__N];
    for (int i = 0; i < FILL__N; i++)
        all[i] = card[i].n ? card[i] : address[i];
    CHECK(page_fill(P, &spot, all) == 3);
    Buf b = {0};
    page_eval(page_frame(P, 0), S("[k.value, x.value, o.value, m.value, v.value].join()"), &b);
    CHECK_STR(buf_str(&b), S("4111111111111111,03/31,Ann Lee,,"));
    buf_free(&b);
    CHECK(!pays("127.0.0.1", "localhost", "", 70));
    CHECK(pays("localhost", "localhost", "", 10) && !spot.foreign);
    CHECK(!pays("127.0.0.1", "localhost", "sandbox='allow-scripts allow-forms'", 10));
    CHECK(!pays("127.0.0.1", "web-platform.test", "", 10));
    CHECK(!pays("web-platform.test", "localhost", "", 10));
}

/**
 * Check what the host is told when a form is sent.
 * @return (void)
 */
static void t_sent(void) {
    static const char form[] =
        "<form onsubmit='return false'><input id=n autocomplete=name><input id=a "
        "autocomplete=address-line1><input id=c autocomplete=address-level2><select id=k "
        "autocomplete=country><option value=DE selected>Germany</select><input id=p "
        "autocomplete=cc-number><input id=x autocomplete=cc-exp><input id=s autocomplete=cc-csc>"
        "<button id=b>Buy</button></form>";
    show(form, SITE);
    click("b");
    CHECK(!nsent);
    click("n");
    type("bob");
    click("a");
    type("road");
    click("b");
    CHECK(!nsent);
    click("c");
    type("rome");
    click("b");
    CHECK(nsent >= 1);
    CHECK_STR(str_c(sent), S("1=bob;6=road;11=rome;13=DE;"));
    nsent = 0;
    click("p");
    type("4111111111111111");
    click("x");
    type("0331");
    click("s");
    type("987");
    *sent = 0;
    click("b");
    CHECK(strstr(sent, "17=4111111111111111;21=0331;"));
    CHECK(!strstr(sent, "987"));
    show("<form onsubmit='return false'><input id=n autocomplete=name><input id=a "
         "autocomplete=address-line1><input id=c autocomplete=address-level2><select "
         "autocomplete=country><option value=''>-<option>Italy</select><select "
         "autocomplete=address-level1><option selected disabled>Please choose<option>Lazio</select>"
         "<button id=b>Buy</button></form>",
         SITE);
    click("n");
    type("bob");
    click("a");
    type("road");
    click("c");
    type("rome");
    click("b");
    CHECK_STR(str_c(sent), S("1=bob;6=road;11=rome;"));
    show("<form onsubmit='return false'><input id=n autocomplete=name><input id=a "
         "autocomplete=address-line1><input id=c autocomplete=address-level2><button "
         "id=b>Buy</button></form><script>n.value = a.value = c.value = 'planted'</script>",
         SITE);
    click("n");
    click("b");
    CHECK(!nsent);
}

/**
 * Check which fields are kept from programs that work with pages, whatever the page calls them.
 * @return (void)
 */
static void t_secret(void) {
    show("<div class=yes><input type=password><input id=was type=password><input "
         "autocomplete='section-a One-Time-Code'><input type=search autocomplete=current-password>"
         "<input name=loginOTP><input aria-label='Your 2FA code'><input placeholder=CVC>"
         "<input id=card_number><select name=cc-exp-month autocomplete=cc-exp-month></select>"
         "<textarea name=recoveryPhrase></textarea></div>"
         "<div class=no><input name=q><input type=email><input autocomplete=street-address>"
         "<input type=checkbox name=show_password><textarea name=notes></textarea>"
         "<input name=hotpot><select name=size></select></div>",
         SITE);
    js("was.type = 'text'");
    int n[2]    = {0};
    Document* d = page_document(P);
    for (Node* k = &d->n; k; k = node_walk(k, &d->n, false)) {
        if (!is_el(k) || control_type(as_el(k)) == CTL_NONE)
            continue;
        const bool yes = str_eq(el_get(as_el(k->parent), A_class), S("yes"));
        if (control_type(as_el(k)) == CTL_OPTION)
            continue;
        CHECK(control_is_secret(as_el(k), S("")) == yes);
        n[yes]++;
    }
    CHECK(n[0] == 7 && n[1] == 10);
}

/**
 * Run all of it.
 * @return (int)
 */
int main(void) {
    srv_start(routes);
    setup();
    t_certain();
    t_guessed();
    t_cards();
    t_hidden();
    t_frames();
    t_pays();
    t_sent();
    t_secret();
    teardown();
    TEST_DONE();
}
