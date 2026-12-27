#include "../../src/shell/passkey_ask.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"
#include "../scratch.h"
#include <openssl/x509.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SITE "https://login.example.com"
#define PAGE                                                                                       \
    "<!doctype html><style>body{margin:300px 40px}input,button{display:block;width:260px;"         \
    "height:30px;margin:20px 0}</style><input id=u autocomplete='username webauthn'>"              \
    "<button id=make onclick='make()'>Make</button><button id=get onclick='get()'>Get</button>"    \
    "<script>r='none';const B=(s)=>new TextEncoder().encode(s);"                                   \
    "const S=(b)=>new TextDecoder().decode(b);let stop=new AbortController();"                     \
    "async function run(f){r='waits';try{const c=await f();last=c;r=c?'ok '+c.id.length:'null'}"   \
    "catch(e){r=e.name}}"                                                                          \
    "function make(more={},name='ann'){return run(()=>navigator.credentials.create({"              \
    "signal:stop.signal,publicKey:{challenge:B('make'),rp:{id:'example.com',name:'Example'},"      \
    "user:{id:B(name),name,displayName:name},pubKeyCredParams:[{type:'public-key',alg:-7}],"       \
    "authenticatorSelection:{residentKey:'preferred'},...more}}))}"                                \
    "function get(more={},top={}){return run(()=>navigator.credentials.get({signal:stop.signal,"   \
    "publicKey:{challenge:B('get'),rpId:'example.com',...more},...top}))}</script>"

static Win* w;

/**
 * Let time go by for the window, the page and the keys.
 * @return (void)
 */
static void settle(void) {
    for (int i = 0; i < 3; i++) {
        if (win_tab(w)->page)
            page_run(win_tab(w)->page, 5);
        app_pump(5);
        win_frame(w, now_ms());
        chrome_layout(w);
    }
}

/**
 * Wait until the card is at a step.
 * @param step (int) a PasskeyStep
 * @return (void)
 */
static void wait_step(int step) {
    int is = -1;
    for (int i = 0; i < 600 && is != step; i++) {
        settle();
        is = passkey_shown(w) ? passkey_shown(w)->step : PK_OFF;
        if (is != step)
            usleep(5000);
    }
    CHECK(is == step);
    if (is != step)
        fprintf(stderr, "  step %d, not %d\n", is, step);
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
 * Run a script in the page.
 * @param js (const char*)
 * @return (void)
 */
static void script(const char* js) {
    Buf b = {0};
    page_eval(win_tab(w)->page, str_c(js), &b);
    buf_free(&b);
    settle();
}

/**
 * Load the page.
 * @param url (const char*)
 * @return (void)
 */
static void load(const char* url) {
    Page* p = win_tab(w)->page;
    page_load_html(p, S(PAGE), str_c(url));
    page_run(p, 1000);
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
    win_mouse_down(w, x, y, 0, 1, (Mods){0}, x, y);
    win_mouse_up(w, x, y, 0, 1, (Mods){0}, x, y);
    settle();
}

/**
 * Click the element of the page with an id.
 * @param id (const char*)
 * @return (void)
 */
static void click(const char* id) {
    Element* e = doc_by_id(page_document(win_tab(w)->page), atom(str_c(id)));
    Box* b     = e ? box_of(&e->n) : NULL;
    CHECK(b != NULL);
    if (!b)
        return;
    const Rect r = box_page_rect(b, false);
    press(w->g.page.x + r.x + r.w / 2, w->g.page.y + r.y + r.h / 2);
}

/**
 * Press and release a key.
 * @param name (const char*)
 * @return (void)
 */
static void key(const char* name) {
    KeyInfo k = {.key = str_c(name), .code = str_c(name)};
    if (passkey_shown(w))
        passkey_shown(w)->since -= 1000;
    win_key(w, &k, true);
    win_key(w, &k, false);
    settle();
}

/**
 * Press a control of the card, long enough after it came.
 * @param c (int) a PasskeyControl
 * @return (void)
 */
static void control(int c) {
    if (passkey_shown(w))
        passkey_shown(w)->since -= 1000;
    const Rect r = passkey_rect(w, c);
    CHECK(!rect_empty(r));
    if (!rect_empty(r))
        press(r.x + r.w / 2, r.y + r.h / 2);
}

/**
 * Start again: an empty store that opens when it is asked for, no keys, a new page.
 * @return (void)
 */
static void fresh(void) {
    for (int i = 0; i < SOFT_MAX; i++) {
        soft_free(soft_plugged[i]);
        soft_plugged[i] = NULL;
    }
    passkeys_open(app.prof.dir);
    secret_free(&secret_stand_in.keys);
    secret_stand_in.state = SECRET_OK;
    secret_stand_in.owner = true;
    secret_stand_in.asked = 0;
    app.prof.incognito    = false;
    passkey_drop(win_tab(w));
    load(SITE "/");
}

/**
 * Plug a security key in.
 * @param kind (SoftKind)
 * @param pin (const char*)
 * @return (SoftKey*)
 */
static SoftKey* plug(SoftKind kind, const char* pin) {
    SoftKey* k = soft_plugged[0] = soft_new(kind);
    k->store                     = true;
    snprintf(k->pin, sizeof k->pin, "%s", pin);
    return k;
}

/**
 * Make a passkey on this Mac.
 * @param name (const char*) of the user
 * @return (void)
 */
static void have(const char* name) {
    char js[60];
    snprintf(js, sizeof js, "make({},'%s'),0", name);
    script(js);
    wait_step(PK_MAKE);
    key("Enter");
    eval("r.slice(0,2)", "ok");
}

/**
 * A passkey is made after a question, and signs in after another. Clicks right after the card came
 * are not for it, and the page hears nothing while the user thinks.
 * @return (void)
 */
static void here(void) {
    fresh();
    click("make");
    wait_step(PK_MAKE);
    passkey_press(w, PKC_DO);
    eval("r", "waits");
    CHECK(!passkeys_count() && !secret_stand_in.asked);
    control(PKC_DO);
    eval("r", "ok 43");
    CHECK(passkeys_count() == 1 && secret_stand_in.asked == 1);
    CHECK_STR(str_c(secret_stand_in.why), S("create a passkey for example.com"));
    CHECK_STR(str_c(passkey_at(0)->rp), S("example.com"));
    eval("JSON.stringify([last.authenticatorAttachment,last.response.getTransports(),"
         "last.getClientExtensionResults()])",
         "[\"platform\",[\"internal\"],{}]");
    eval("S(last.response.clientDataJSON)",
         "{\"type\":\"webauthn.create\",\"challenge\":\"bWFrZQ\",\"origin\":"
         "\"https://login.example.com\",\"crossOrigin\":false}");
    click("get");
    wait_step(PK_PICK);
    key("Enter");
    eval("r", "ok 43");
    eval("S(last.response.userHandle)", "ann");
    CHECK_STR(str_c(secret_stand_in.why), S("sign in to example.com"));
    CHECK(passkey_at(0)->used > 0);
    script("get({rpId:'com'}),0");
    eval("r", "SecurityError");
    script("get({rpId:'example.org'}),0");
    eval("r", "SecurityError");
}

/**
 * The user says no, to the card or to macOS. After that only a click lets the page ask again.
 * @return (void)
 */
static void refusals(void) {
    fresh();
    secret_stand_in.owner = false;
    click("make");
    wait_step(PK_MAKE);
    control(PKC_DO);
    CHECK(passkey_shown(w) && passkey_shown(w)->note);
    eval("r", "waits");
    key("Escape");
    CHECK(!passkey_shown(w));
    eval("r", "NotAllowedError");
    load(SITE "/");
    script("make(),0");
    eval("r", "NotAllowedError");
    CHECK(!passkey_shown(w));
    click("make");
    wait_step(PK_MAKE);
    control(PKC_CANCEL);
    eval("r", "NotAllowedError");
    CHECK(!passkeys_count());
}

/**
 * Several accounts, one that is there already, one that is replaced, and none at all.
 * @return (void)
 */
static void several(void) {
    fresh();
    for (int i = 0; i < 7; i++) {
        char name[20];
        snprintf(name, sizeof name, "user%d", i);
        have(name);
        usleep(2000);
    }
    have("user3");
    CHECK(passkeys_count() == 7);
    click("get");
    wait_step(PK_PICK);
    const PasskeyAsk* p = passkey_shown(w);
    CHECK(p->rows.n == 7);
    CHECK_STR(p->rows.p[0].name, S("user3"));
    CHECK(!rect_empty(passkey_rect(w, PKC_ROW + 4)));
    key("ArrowUp");
    CHECK(p->at == 6 && p->first == 2);
    key("ArrowDown");
    CHECK(p->at == 0 && p->first == 0);
    control(PKC_ROW + 2);
    eval("S(last.response.userHandle)", "user5");
    script("id=last.rawId,make({excludeCredentials:[{type:'public-key',id}]},'other'),0");
    wait_step(PK_SAY);
    eval("r", "waits");
    key("Enter");
    eval("r", "InvalidStateError");
    click("u");
    script("make({excludeCredentials:[{type:'public-key',id}]},'other'),0");
    wait_step(PK_SAY);
    key("Escape");
    eval("r", "NotAllowedError");
    click("u");
    script("make({excludeCredentials:[{type:'public-key',id}]},'other'),0");
    wait_step(PK_SAY);
    win_tab(w)->passkey->due = 1;
    wait_step(PK_OFF);
    eval("r", "NotAllowedError");
    click("u");
    script("get({allowCredentials:[{type:'public-key',id:B('elsewhere'),transports:["
           "'internal']}]}),0");
    wait_step(PK_SAY);
    key("Enter");
    eval("r", "NotAllowedError");
    script("make({pubKeyCredParams:[{type:'public-key',alg:-257}],authenticatorSelection:"
           "{authenticatorAttachment:'platform'}}),0");
    wait_step(PK_SAY);
    key("Enter");
    eval("r", "NotAllowedError");
    load(SITE "/");
    have("ann");
    script("id=last.rawId,(async()=>{for(n=0;n<9;n++)await "
           "make({excludeCredentials:[{type:'public-key',id}]},'o');})"
           "(),0");
    wait_step(PK_SAY);
    for (int i = 0; i < 5 && passkey_shown(w); i++)
        key("Enter");
    CHECK(!passkey_shown(w));
}

/**
 * The tab has gone while macOS asked for the user: what is there already must stay.
 * @param ud (const void*)
 * @return (bool)
 */
static bool unwanted(const void* ud) { return false; }

/**
 * What a site computes to believe a signature.
 * @return (void)
 */
static void believed(void) {
    passkeys_open(app.prof.dir);
    secret_free(&secret_stand_in.keys);
    secret_stand_in.owner = true;
    AuthnAsk a = {.create = true, .rp = S("example.com"), .user = S("u"), .algs = {-7}, .nalgs = 1};
    AuthnAnswer made = {0}, got = {0}, again = {0};
    a.prf = true;
    CHECK(passkey_make(&a, S("{client}"), NULL, NULL, &made) == AUTHN_OK);
    CHECK(passkey_make(&a, S("{client}"), unwanted, NULL, &again) == AUTHN_DENIED);
    authn_answer_free(&again);
    CHECK(passkeys_count() == 1 && str_eq(passkey_at(0)->id, made.id));
    a.create = false;
    vec_push(&a.salts, (AuthnSalts){S(""), S("one"), S("two"), true});
    CHECK(passkey_sign(&a, made.id, S("{client2}"), &got) == AUTHN_OK);
    const u8* p   = (const u8*)made.spki.p;
    EVP_PKEY* key = d2i_PUBKEY(NULL, &p, (long)made.spki.n);
    EVP_MD_CTX* m = EVP_MD_CTX_new();
    u8 hash[32];
    sha256(S("{client2}"), hash);
    CHECK(key && EVP_DigestVerifyInit(m, NULL, EVP_sha256(), NULL, key) == 1 &&
          EVP_DigestVerifyUpdate(m, got.auth.p, got.auth.n) == 1 &&
          EVP_DigestVerifyUpdate(m, hash, sizeof hash) == 1 &&
          EVP_DigestVerifyFinal(m, (const u8*)got.sig.p, got.sig.n) == 1);
    EVP_MD_CTX_free(m);
    EVP_PKEY_free(key);
    CHECK(made.prf_on && got.prf_first.n == 32 && !str_eq(got.prf_first, got.prf_second));
    CHECK(passkey_sign(&a, made.id, S("x"), &again) == AUTHN_OK);
    CHECK_STR(again.prf_second, got.prf_second);
    authn_answer_free(&again);
    a.rp = S("evil.example");
    CHECK(passkey_sign(&a, made.id, S("x"), &again) == AUTHN_DENIED);
    authn_answer_free(&again);
    authn_answer_free(&made);
    authn_answer_free(&got);
    vec_free(&a.salts);
}

/**
 * The way over a security key: none is there, one comes with a PIN, a wrong PIN, a touch.
 * @return (void)
 */
static void with_key(void) {
    fresh();
    click("make");
    wait_step(PK_MAKE);
    control(PKC_KEY);
    wait_step(PK_KEY);
    CHECK(passkey_shown(w)->state == RUN_WAITS);
    control(PKC_CANCEL);
    eval("r", "NotAllowedError");
    SoftKey* k = plug(SOFT_CTAP21, "2468");
    k->touched = false;
    click("make");
    wait_step(PK_MAKE);
    key("Tab");
    key("Enter");
    wait_step(PK_PIN);
    eval("document.activeElement.id", "make");
    win_insert_text(w, S("246"));
    key("Enter");
    CHECK(passkey_shown(w)->step == PK_PIN);
    win_insert_text(w, S("9x"));
    win_edit(w, "deleteBackward");
    key("Enter");
    for (int i = 0; i < 600 && passkey_shown(w) && !passkey_shown(w)->wrong; i++) {
        settle();
        usleep(2000);
    }
    wait_step(PK_PIN);
    CHECK(passkey_shown(w)->wrong && passkey_shown(w)->left == 7 && !passkey_shown(w)->pin.n);
    win_insert_text(w, S("2468"));
    key("Enter");
    wait_step(PK_KEY);
    for (int i = 0; i < 400 && passkey_shown(w)->state != RUN_TOUCH; i++) {
        settle();
        usleep(2000);
    }
    CHECK(passkey_shown(w)->state == RUN_TOUCH);
    eval("r", "waits");
    k->touched = true;
    wait_step(PK_OFF);
    eval("r", "ok 43");
    eval("last.authenticatorAttachment", "cross-platform");
    CHECK(!passkeys_count());
    *k->pin = 0;
    click("get");
    wait_step(PK_OFF);
    eval("S(last.response.userHandle)", "ann");
}

/**
 * Two windows want the same key: the one in front has it, and the other goes on when it is there.
 * @return (void)
 */
static void two_windows(void) {
    static const char want[] = "make({authenticatorSelection:{authenticatorAttachment:"
                               "'cross-platform'}}),0";
    Win* const first         = w;
    fresh();
    script(want);
    wait_step(PK_KEY);
    CHECK(passkey_shown(first)->run != NULL);
    w = win_new(NULL, true);
    win_resize(w, 1200, 900, 1);
    win_set_key(first, false);
    win_set_key(w, true);
    settle();
    CHECK(passkey_shown(first)->run != NULL);
    load(SITE "/");
    script(want);
    wait_step(PK_KEY);
    settle();
    CHECK(passkey_shown(w)->run && !passkey_shown(first)->run);
    key("Escape");
    wait_step(PK_OFF);
    CHECK(passkey_shown(first)->run != NULL);
    win_set_key(w, false);
    win_free(w);
    w = first;
    win_set_key(w, true);
    settle();
    CHECK(passkey_shown(w)->run != NULL);
    key("Escape");
    eval("r", "NotAllowedError");
}

/**
 * The make of a key is told only when the user agrees.
 * @return (void)
 */
static void attested(void) {
    static const char kind[] = "S(last.response.attestationObject).includes('packed')";
    fresh();
    plug(SOFT_CTAP2, "");
    script("k={attestation:'direct',authenticatorSelection:{authenticatorAttachment:"
           "'cross-platform'}},make(k),0");
    wait_step(PK_MAKER);
    eval("r", "waits");
    key("Enter");
    eval("r", "ok 43");
    eval(kind, "false");
    script("make(k),0");
    wait_step(PK_MAKER);
    control(PKC_DO);
    eval(kind, "true");
    script("make({...k,attestation:'none'}),0");
    wait_step(PK_OFF);
    eval("r", "ok 43");
    eval(kind, "false");
}

/**
 * Requests end with the page, by abort, and while another tab is on show nothing is asked.
 * @return (void)
 */
static void endings(void) {
    const int here = w->active;
    fresh();
    script("make(),0");
    wait_step(PK_MAKE);
    script("get(),0");
    eval("r", "NotAllowedError");
    CHECK(passkey_shown(w)->step == PK_MAKE);
    script("stop.abort(),stop=new AbortController(),0");
    wait_step(PK_OFF);
    script("make(),0");
    wait_step(PK_MAKE);
    win_open(w, S("about:blank"), true, -1);
    settle();
    CHECK(!passkey_shown(w));
    win_select(w, here);
    wait_step(PK_MAKE);
    load(SITE "/two");
    wait_step(PK_OFF);
    script("make(),0");
    wait_step(PK_MAKE);
    script("location='about:blank',0");
    wait_step(PK_OFF);
    load(SITE);
    script("setTimeout(()=>make(),50),0");
    win_select(w, here + 1);
    settle();
    usleep(60000);
    settle();
    win_select(w, here);
    wait_step(PK_MAKE);
    win_tab(w)->passkey->due = 1;
    wait_step(PK_OFF);
    eval("r", "NotAllowedError");
    script("make(),0");
    wait_step(PK_MAKE);
    win_select(w, here + 1);
    settle();
    win_close_tab(w, here);
    settle();
    CHECK(win_tab(w)->page && !passkey_shown(w));
}

/**
 * A request that waits in the sign-in field: nothing is asked until the user goes there.
 * @return (void)
 */
static void in_field(void) {
    fresh();
    have("ann");
    script("get({},{mediation:'conditional'}),0");
    settle();
    CHECK(!passkey_shown(w));
    eval("r", "waits");
    click("u");
    CHECK(login_mode(w) == LOGIN_PICK && w->login->nkeys == 1);
    w->login->since -= 1000;
    key("Escape");
    eval("r", "waits");
    click("get");
    wait_step(PK_PICK);
    key("Escape");
    script("get({},{mediation:'conditional'}),0");
    click("u");
    CHECK(!rect_empty(login_rect(w, LC_PASSKEY)) && !rect_empty(login_rect(w, LC_OTHER_KEY)));
    Buf b = {0};
    login_name(w, LC_PASSKEY, &b);
    CHECK_STR(buf_str(&b), S("Sign in with the passkey of ann"));
    buf_free(&b);
    w->login->since -= 1000;
    login_press(w, LC_OTHER_KEY);
    wait_step(PK_KEY);
    key("Escape");
    eval("r", "waits");
    login_look(w, false);
    settle();
    key("ArrowDown");
    CHECK(w->login->sel == LC_PASSKEY);
    w->login->since -= 1000;
    key("Enter");
    eval("r", "ok 43");
    login_look(w, false);
    CHECK(login_mode(w) == LOGIN_OFF);
}

/**
 * More passkeys than the list below the field has room for: the last row leads to all of them.
 * @return (void)
 */
static void many_in_field(void) {
    fresh();
    for (int i = 0; i < PASSKEY_MAX + 2; i++) {
        char name[20];
        snprintf(name, sizeof name, "user%d", i);
        have(name);
        usleep(2000);
    }
    script("get({},{mediation:'conditional'}),0");
    click("u");
    CHECK(login_mode(w) == LOGIN_PICK && w->login->nkeys == PASSKEY_MAX && w->login->others);
    Buf b = {0};
    login_name(w, LC_PASSKEY, &b);
    CHECK_STR(buf_str(&b), S("Sign in with the passkey of user4"));
    b.n = 0;
    login_name(w, LC_OTHER_KEY, &b);
    CHECK_STR(buf_str(&b), S("Other Passkeys\xE2\x80\xA6"));
    buf_free(&b);
    w->login->since -= 1000;
    login_press(w, LC_OTHER_KEY);
    wait_step(PK_PICK);
    CHECK(passkey_shown(w)->rows.n == PASSKEY_MAX + 2);
    key("Escape");
    eval("r", "waits");
    click("u");
    w->login->since -= 1000;
    login_press(w, LC_OTHER_KEY);
    wait_step(PK_PICK);
    key("ArrowUp");
    key("Enter");
    eval("S(last.response.userHandle)", "user0");
}

/**
 * Scripts that run in the middle of a request: while its options are read, and while its promise
 * is resolved. Names without end, and a signal of another window.
 * @return (void)
 */
static void hostile(void) {
    fresh();
    script("Object.defineProperty(PublicKeyCredential.prototype,'then',{configurable:true,"
           "get(){stop.abort();stop=new AbortController()}}),0");
    have("ann");
    script("delete PublicKeyCredential.prototype.then,O=(x)=>({publicKey:{challenge:B('x'),"
           "rp:{id:'example.com',name:'x'},user:{id:B('x'),name:'x',displayName:'x'},"
           "pubKeyCredParams:[],extensions:x}}),"
           "F=()=>document.body.appendChild(document.createElement('iframe')),0");
    script("f=F(),f.contentWindow.navigator.credentials.create(O({get "
           "credentialProtectionPolicy(){f.remove()}})).catch(e=>r=e.name),0");
    CHECK(!passkey_shown(w));
    script("a=new AbortController(),r='waits',navigator.credentials.create({signal:a.signal,"
           "...O({get minPinLength(){a.abort()}})}).catch(e=>r=e.name),0");
    eval("r", "AbortError");
    CHECK(!passkey_shown(w));
    script("f=F(),a=new AbortController(),r='waits',f.contentWindow.navigator.credentials.create("
           "{signal:a.signal,...O({})}).catch(e=>r=e.name),0");
    wait_step(PK_MAKE);
    script("a.abort(),0");
    eval("r", "AbortError");
    CHECK(!passkey_shown(w));
    script("f.contentWindow.navigator.credentials.create({signal:(a=new AbortController()).signal,"
           "...O({})}),0");
    wait_step(PK_MAKE);
    script("f.remove(),a.abort(),0");
    CHECK(!passkey_shown(w));
    script("make({},'\u00e9'.repeat(32)),0");
    wait_step(PK_MAKE);
    key("Escape");
    click("u");
    script("run(()=>navigator.credentials.create({publicKey:{...O({}).publicKey,"
           "user:{id:B('x'),name:'\\u00e9'.repeat(1e6),displayName:'\\0\\n\\t'.repeat(1e6)}}})),0");
    wait_step(PK_MAKE);
    CHECK(passkey_shown(w)->ask.user_name.n == 200 && passkey_shown(w)->ask.user_shown.n <= 200);
    Buf b = {0};
    passkey_name(w, PKC_NONE, &b);
    CHECK(str_starts(buf_str(&b), S("Create a passkey? For example.com, account \xC3\xA9")));
    buf_free(&b);
    key("Enter");
    eval("r.slice(0,2)", "ok");
    CHECK(passkeys_count() == 2);
}

/**
 * Sites tell which passkeys they know. None is deleted for that.
 * @return (void)
 */
static void signals(void) {
    fresh();
    have("ann");
    have("bob");
    script("id=last.id,P=PublicKeyCredential,E=s=>btoa(s),"
           "P.signalUnknownCredential({rpId:'example.com',credentialId:id}),0");
    CHECK(passkeys_count() == 2);
    click("get");
    wait_step(PK_PICK);
    CHECK(passkey_shown(w)->rows.n == 1);
    key("Escape");
    script("P.signalAllAcceptedCredentials({rpId:'example.com',userId:E('bob'),"
           "allAcceptedCredentialIds:[id]}),0");
    script("P.signalCurrentUserDetails({rpId:'example.com',userId:E('ann').replace(/=/g,''),"
           "name:'anna',displayName:'Anna'}),0");
    CHECK_STR(str_c(passkey_at(0)->name), S("anna"));
    CHECK(!passkey_at(0)->refused && !passkey_at(1)->refused);
}

/**
 * A keychain that says no, and one with rubbish in it: nothing there is written over.
 * @return (void)
 */
static void damaged(void) {
    static const char* const bad[] = {"\t\t\t\n", "passkey\t%%%\t\t\n", "\xff\xfe\n\n\t",
                                      "key\tAAAA\texample.com\n", "a newer kind\tof line\n"};
    fresh();
    have("ann");
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        passkeys_open(app.prof.dir);
        buf_puts(&secret_stand_in.keys, str_c(bad[i]));
        CHECK(passkeys_count() == 1);
    }
    have("bob");
    CHECK(passkeys_count() == 2);
    CHECK(str_find(buf_str(&secret_stand_in.keys), S("a newer kind\tof line\n")) >= 0);
    passkeys_open(app.prof.dir);
    secret_stand_in.state = SECRET_DENIED;
    CHECK(!passkeys_count() && passkeys_state() == SECRET_DENIED);
    script("make({authenticatorSelection:{authenticatorAttachment:'platform'}}),0");
    wait_step(PK_SAY);
    key("Enter");
    eval("r", "NotAllowedError");
    secret_stand_in.state = SECRET_OK;
    passkeys_retry();
    CHECK(passkeys_count() == 2);
}

/**
 * The page with the list: rows, removal, Undo.
 * @return (void)
 */
static void listed(void) {
    fresh();
    have("ann");
    have("bob");
    win_navigate(w, S("about:passkeys"));
    settle();
    eval("document.querySelectorAll('.row').length", "2");
    eval("document.querySelector('.row .u').textContent", "ann");
    script("document.querySelector('.row [data-do=del]').click()");
    CHECK(passkeys_count() == 1 && !strcmp(passkey_at(0)->name, "bob"));
    eval("document.querySelectorAll('.row').length", "1");
    script("document.querySelector('[data-do=undo]').click()");
    CHECK(passkeys_count() == 2);
    eval("document.querySelectorAll('.row').length", "2");
}

/**
 * A private window makes and uses the passkeys of the ordinary ones, and leaves no time of use. The
 * list in the other window follows, and they stay when the window goes in the middle of a question.
 * @return (void)
 */
static void in_private(void) {
    fresh();
    have("ann");
    win_navigate(w, S("about:passkeys"));
    settle();
    Win* const home = w;
    Tab* t          = private_window(S("about:blank"));
    CHECK(t != NULL);
    if (!t)
        return;
    app_enter(app_private());
    w = t->win;
    win_resize(w, 1200, 900, 1);
    win_set_key(w, true);
    settle();
    load(SITE "/");
    have("bob");
    CHECK(passkeys_count() == 2);
    click("get");
    wait_step(PK_PICK);
    key("Enter");
    eval("r", "ok 43");
    CHECK(app_now == app_private() && !passkey_at(0)->used && !passkey_at(1)->used);
    script("PublicKeyCredential.signalCurrentUserDetails({rpId:'example.com',userId:'YW5u',"
           "name:'eve',displayName:'Eve'}),0");
    CHECK_STR(str_c(passkey_at(0)->name), S("ann"));
    click("get");
    wait_step(PK_PICK);
    private_end();
    CHECK(app_now == app_home() && !app_private());
    w = home;
    settle();
    CHECK(passkeys_count() == 2);
    eval("document.querySelectorAll('.row').length", "2");
}

/**
 * Test passkeys with the real engine.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cbpasskeyXXXXXX";
    bool busy;
    if (!mkdtemp(dir))
        return 1;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    win_resize(w, 1200, 900, 1);
    win_set_key(w, true);
    win_open(w, S("about:blank"), true, -1);
    settle();
    here();
    refusals();
    several();
    believed();
    with_key();
    two_windows();
    attested();
    endings();
    in_field();
    many_in_field();
    hostile();
    signals();
    damaged();
    listed();
    in_private();
    fresh();
    app_free();
    secret_free(&secret_stand_in.keys);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
