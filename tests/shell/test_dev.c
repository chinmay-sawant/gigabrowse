#include "../../src/shell/inspect.h"
#include "../scratch.h"
#include "../test.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static const char markup[] =
    "<!doctype html><title>t</title><style>body{margin:0}.big{color:rgb(255,0,0);margin:4px}"
    "p{color:blue}</style><h1 id=h class=big style='padding:3px'>Hello</h1><ul><li>one<li>two</ul>"
    "<script>function work(n){\nlet k = n * 2;\nreturn k + 1;\n}</script>";

static Buf heard;
static DevClient* tool;
static const char* paused[6];
static int stops;
static Win* front;

/**
 * Send a message to the browser: {"id":ID,"method":...}.
 * @param c (DevClient*)
 * @param id (int)
 * @param method (const char*)
 * @param params (const char*) JSON with ' for "
 * @return (void)
 */
static void tell(DevClient* c, int id, const char* method, const char* params) {
    Buf b = {0};
    dev_put(&b, "{'id':%d,'method':%z,'params':", id, method);
    dev_put(&b, params);
    buf_putc(&b, '}');
    dev_message(c, buf_str(&b));
    buf_free(&b);
}

/**
 * DevClient.send: note the message; when a script has stopped, send what is planned.
 * @param ud (void*)
 * @param json (Str)
 * @return (void)
 */
static void hear(void* ud, Str json) {
    UNUSED(ud);
    buf_puts(&heard, json);
    buf_putc(&heard, '\n');
    if (str_find(json, S("\"Debugger.paused\"")) < 0)
        return;
    stops++;
    for (int i = 0; i < 6 && paused[i]; i++) {
        const char* const gap = strchr(paused[i], ' ');
        char method[60];
        snprintf(method, sizeof method, "%.*s", (int)(gap - paused[i]), paused[i]);
        tell(tool, 900 + i, method, gap + 1);
    }
}

/**
 * Tell whether something was heard since the last call of ask or forget.
 * @param part (const char*) with ' for "
 * @return (bool)
 */
static bool said(const char* part) {
    Buf b = {0};
    dev_put(&b, part);
    const bool is = str_find(buf_str(&heard), buf_str(&b)) >= 0;
    if (!is)
        fprintf(stderr, "not heard: %s\nbut: %.3000s\n", part, heard.n ? heard.p : "");
    buf_free(&b);
    return is;
}

/**
 * Count how often something was heard.
 * @param part (Str)
 * @return (int)
 */
static int times(Str part) {
    int n    = 0;
    Str left = buf_str(&heard);
    for (ptrdiff_t at; (at = str_find(left, part)) >= 0; n++)
        left = str_sub(left, (size_t)at + part.n, left.n);
    return n;
}

/**
 * Send a message and check that the answers and events have something in them.
 * @param method (const char*)
 * @param params (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void ask(const char* method, const char* params, const char* want) {
    static int id = 1;
    heard.n       = 0;
    tell(tool, id++, method, params);
    buf_putc(&heard, 0);
    heard.n--;
    if (!said(want))
        fprintf(stderr, "  after %s %s\n", method, params);
    CHECK(said(want));
}

/**
 * Load markup as a page of the web into the active tab.
 * @param w (Win*)
 * @param html (const char*)
 * @return (void)
 */
static void load(Win* w, const char* html) {
    Page* p = win_tab(w)->page;
    page_load_html(p, str_c(html), S("https://site.example/dir/page.html"));
    page_run(p, 3000);
    win_frame(w, now_ms());
}

/**
 * Scripts are run, their values described, and errors told.
 * @return (void)
 */
static void runtime(void) {
    ask("Runtime.enable", "{}", "Runtime.executionContextCreated");
    ask("Runtime.evaluate", "{'expression':'1+1'}", "'type':'number','value':2");
    ask("Runtime.evaluate", "{'expression':'({a:[1,2]})','returnByValue':true}",
        "'value':{'a':[1,2]}");
    ask("Runtime.evaluate", "{'expression':'x y'}", "SyntaxError");
    ask("Runtime.evaluate", "{'expression':'nope()'}", "ReferenceError");
    ask("Runtime.evaluate", "{'expression':'console.warn(1,`a`)'}", "'type':'warning'");
    ask("Runtime.evaluate", "{'expression':'Promise.resolve(7)','awaitPromise':true}", "'id':");
    ask("Nonsense.thing", "{}", "-32601");
    ask("Runtime.callFunctionOn", "{'functionDeclaration':'x=>x','objectId':'999999'}", "'error'");
}

/**
 * The document is described, searched and changed.
 * @return (void)
 */
static void dom(void) {
    ask("DOM.getDocument", "{'depth':-1}", "'attributes':['id','h','class','big'");
    ask("Runtime.evaluate", "{'expression':'document.body.append(document.createElement(`em`))'}",
        "'DOM.childNodeInserted'");
    ask("DOM.describeNode", "{'nodeId':123456}", "Could not find node");
    ask("DOM.querySelector", "{'nodeId':123456,'selector':'h1'}", "Could not find node");
}

/**
 * Return the number after the first place of a text in what was heard.
 * @param part (const char*) with ' for "
 * @return (int) 0 when it is not there
 */
static int number_after(const char* part) {
    Buf b = {0};
    dev_put(&b, part);
    ptrdiff_t at = str_find(buf_str(&heard), buf_str(&b));
    const int n  = at < 0 ? 0 : atoi(heard.p + at + b.n);
    buf_free(&b);
    return n;
}

/**
 * The tree for assistive technology: roles, names and states, all of it and by query; a password is
 * not in it. Content that a tool sets keeps the window.
 * @param w (Win*)
 * @return (void)
 */
static void accessibility(Win* w) {
    load(w, "<!doctype html><title>Shop</title><h2>Tea</h2><button disabled>Buy</button>"
            "<input type=checkbox checked aria-label=Mint><input type=password value=wombat>"
            "<p aria-hidden=true>secret</p>");
    ask("Accessibility.getFullAXTree", "{}", "'role':{'type':'role','value':'RootWebArea'}");
    CHECK(said("'name':{'type':'computedString','value':'Shop'}"));
    CHECK(said("{'name':'level','value':{'type':'number','value':2}}"));
    CHECK(said("{'name':'disabled','value':{'type':'booleanOrUndefined','value':true}}"));
    CHECK(said("{'name':'checked','value':{'type':'token','value':'true'}}"));
    CHECK(!times(S("wombat")) && !times(S("secret")));
    ask("Runtime.evaluate", "{'expression':'document.body'}", "'objectId':'");
    char p[160];
    snprintf(p, sizeof p, "{'objectId':'%d','role':'button','accessibleName':'Buy'}",
             number_after("'objectId':'"));
    ask("Accessibility.queryAXTree", p, "'value':'button'");
    CHECK(times(S("\"nodeId\"")) == 1);
    ask("Page.getFrameTree", "{}", "'id':");
    ask("Runtime.evaluate", "{'expression':'kept = 5'}", "'value':5");
    ask("Page.setDocumentContent", "{'html':'<title>new</title><script>made = kept + 1</script>'}",
        "'id':");
    ask("Runtime.evaluate", "{'expression':'document.title + made'}", "'value':'new6'");
    load(w, markup);
}

/**
 * Styles and boxes of an element, and a change of its attributes.
 * @return (void)
 */
static void styles(void) {
    char p[200];
    ask("DOM.getDocument", "{'depth':0}", "'nodeId':");
    snprintf(p, sizeof p, "{'nodeId':%d,'selector':'#h'}", number_after("'nodeId':"));
    ask("DOM.querySelector", p, "'result':{'nodeId':");
    const int h = number_after("'result':{'nodeId':");
    snprintf(p, sizeof p, "{'nodeId':%d}", h);
    ask("CSS.getMatchedStylesForNode", p, "'text':'.big'");
    CHECK(said("'cssText':'padding:3px'"));
    ask("CSS.getComputedStyleForNode", p, "'name':'color','value':'rgb(255, 0, 0)'");
    ask("DOM.getBoxModel", p, "'border':[4,4,");
    snprintf(p, sizeof p, "{'nodeId':%d,'name':'title','value':'a \\\"b'}", h);
    ask("DOM.setAttributeValue", p, "'DOM.attributeModified'");
    ask("Runtime.evaluate", "{'expression':'h.title.length'}", "'value':4");
}

/**
 * Rules of style sheets are read, changed, switched off and added.
 * @return (void)
 */
static void rules(void) {
    char p[400];
    ask("DOM.getDocument", "{'depth':0}", "'nodeId':");
    snprintf(p, sizeof p, "{'nodeId':%d,'selector':'#h'}", number_after("'nodeId':"));
    ask("DOM.querySelector", p, "'result':{'nodeId':");
    const int h = number_after("'result':{'nodeId':");
    ask("CSS.enable", "{}", "'CSS.styleSheetAdded'");
    const int sheet = number_after("'styleSheetId':'");
    snprintf(p, sizeof p, "{'styleSheetId':'%d'}", sheet);
    ask("CSS.getStyleSheetText", p, "body{margin:0}.big{color:rgb(255,0,0);margin:4px}p{");
    snprintf(p, sizeof p, "{'nodeId':%d}", h);
    ask("CSS.getMatchedStylesForNode", p,
        "'range':{'startLine':0,'startColumn':19,'endLine':0,'endColumn':48}");
    snprintf(p, sizeof p,
             "{'edits':[{'styleSheetId':'%d','range':{'startLine':0,'startColumn':19},'text':"
             "'\\n  color: rgb(9, 8, 7);\\n  /* margin: 4px; */\\n'}]}",
             sheet);
    ask("CSS.setStyleTexts", p,
        "'name':'margin','value':'4px','important':false,'implicit':false,"
        "'disabled':true");
    CHECK(said("'CSS.styleSheetChanged'"));
    ask("Runtime.evaluate",
        "{'expression':'getComputedStyle(h).color+getComputedStyle(h).marginLeft'}",
        "'value':'rgb(9, 8, 7)0px'");
    snprintf(p, sizeof p, "{'nodeId':%d}", h);
    ask("CSS.getMatchedStylesForNode", p, "'text':'/* margin: 4px; */'");
    snprintf(p, sizeof p, "{'edits':[{'styleSheetId':'i%d','text':'padding: 5px'}]}", h);
    ask("CSS.setStyleTexts", p, "'cssText':'padding: 5px'");
    snprintf(p, sizeof p,
             "{'styleSheetId':'%d','range':{'startLine':0,'startColumn':14},"
             "'selector':'h1.big'}",
             sheet);
    ask("CSS.setRuleSelector", p, "'text':'h1.big'");
    ask("CSS.setRuleSelector", p, "'range':");
    snprintf(p, sizeof p, "{'styleSheetId':'%d','range':{'startLine':0,'startColumn':17}}", sheet);
    ask("CSS.setRuleSelector", p, "'error'");
    ask("CSS.createStyleSheet", "{}", "'styleSheetId':'");
    const int own = number_after("'styleSheetId':'");
    CHECK(own && own != sheet);
    snprintf(p, sizeof p, "{'styleSheetId':'%d','ruleText':'#h { width: 77px }'}", own);
    ask("CSS.addRule", p, "'origin':'inspector'");
    ask("Runtime.evaluate", "{'expression':'getComputedStyle(h).width'}", "'value':'77px'");
    snprintf(p, sizeof p, "{'styleSheetId':'%d','ruleText':'} nothing'}", own);
    ask("CSS.addRule", p, "'error'");
    ask("Runtime.evaluate", "{'expression':'document.querySelector(`style`).remove()'}",
        "'result'");
    snprintf(p, sizeof p, "{'nodeId':%d}", h);
    ask("CSS.getMatchedStylesForNode", p, "'CSS.styleSheetRemoved'");
}

/**
 * Nodes are found by texts and selectors, and a tool hears of what they are in.
 * @return (void)
 */
static void search(void) {
    char p[200];
    ask("DOM.getDocument", "{'depth':1}", "'nodeId':");
    ask("DOM.performSearch", "{'query':'two'}", "'resultCount':1");
    snprintf(p, sizeof p, "{'searchId':'%d','fromIndex':0,'toIndex':1}",
             number_after("'searchId':'"));
    ask("DOM.getSearchResults", p, "'DOM.setChildNodes'");
    CHECK(said("'nodeName':'UL'") && said("'nodeValue':'two'") && said("'nodeIds':["));
    ask("DOM.getSearchResults", p, "'nodeIds':[");
    CHECK(str_find(buf_str(&heard), S("setChildNodes")) < 0);
    ask("DOM.discardSearchResults", p, "'result'");
    ask("DOM.getSearchResults", p, "'error'");
    ask("DOM.performSearch", "{'query':'ul > li'}", "'resultCount':2");
    ask("DOM.performSearch", "{'query':'<li>'}", "'resultCount':2");
    ask("DOM.performSearch", "{'query':''}", "'resultCount':0");
    ask("Runtime.evaluate",
        "{'expression':'h.onclick=()=>1;h.addEventListener(`keyup`,function up(){},true);h'}",
        "'objectId':");
    snprintf(p, sizeof p, "{'objectId':'%d'}", number_after("'objectId':'"));
    ask("DOMDebugger.getEventListeners", p, "'type':'keyup','useCapture':true");
    CHECK(said("'type':'click','useCapture':false") && said("function up(){}"));
    ask("Page.getResourceContent", "{'url':'https://site.example/dir/page.html'}", "<li>two");
    ask("Page.getResourceContent", "{'url':'https://other.example/'}", "'error'");
}

/**
 * A script stops at a breakpoint, says what it knows, is stepped and goes on.
 * @param w (Win*)
 * @return (void)
 */
static void debugger(Win* w) {
    ask("Debugger.enable", "{}", "'debuggerId'");
    heard.n = 0;
    load(w, markup);
    CHECK(said("'Debugger.scriptParsed'"));
    ask("Debugger.setBreakpointByUrl",
        "{'url':'https://site.example/dir/page.html','lineNumber':2}", "'lineNumber':2");
    stops     = 0;
    paused[0] = "Debugger.evaluateOnCallFrame {'callFrameId':'0','expression':'k+n'}";
    paused[1] = "Debugger.resume {}";
    ask("Runtime.evaluate", "{'expression':'work(5)'}", "'type':'number','value':11");
    CHECK(stops == 1 && said("'value':15") && said("'functionName':'work'"));
    CHECK(said("'Debugger.resumed'"));
    stops     = 0;
    paused[0] = "Debugger.setVariableValue {'callFrameId':'0','scopeNumber':0,"
                "'variableName':'k','newValue':{'value':100}}";
    ask("Runtime.evaluate", "{'expression':'work(5)'}", "'type':'number','value':101");
    load(w, "<meta http-equiv=Content-Security-Policy content=\"script-src 'unsafe-inline';"
            "require-trusted-types-for 'script'\"><script>var asked=0;trustedTypes.createPolicy("
            "'default',{createScript(){asked++;return null}});function held(n){debugger;return n}"
            "</script>");
    paused[0] = "Debugger.evaluateOnCallFrame {'callFrameId':'0','expression':'n+90'}";
    paused[1] = "Debugger.resume {}";
    ask("Runtime.evaluate", "{'expression':'`r`+held(5)+asked'}", "'value':'r50'");
    CHECK(said("'value':95"));
    load(w, markup);
    paused[0] = "Debugger.stepOver {}";
    paused[1] = NULL;
    stops     = 0;
    ask("Runtime.evaluate", "{'expression':'work(1);work(1)'}", "'value':3");
    CHECK(stops >= 3);
    ask("Debugger.disable", "{}", "'result':{}");
    stops = 0;
    ask("Runtime.evaluate", "{'expression':'work(5)'}", "'value':11");
    CHECK(!stops);
    dev_debug_pump();
    paused[0] = NULL;
}

/**
 * Draw all layers of the window once.
 * @param w (Win*)
 * @return (void)
 */
static void draw(Win* w) {
    Surface* s = surface_new((int)w->w, (int)w->h);
    Canvas* c  = canvas_new(s);
    chrome_paint(w, L_INSPECT, c);
    chrome_paint(w, L_LIT, c);
    canvas_free(c);
    surface_free(s);
}

/**
 * What our inspector holds of a private window is not for a tool on another tab, whatever number it
 * asks for: neither its objects nor the node that is chosen there.
 * @param t (Tab*) in a private window, with our inspector on it
 * @return (void)
 */
static void look_across(Tab* t) {
    KEEP_APP;
    page_load_html(t->page, S("<body><b id=secret>x</b>"), S("https://other.example/"));
    page_run(t->page, 1000);
    win_frame(t->win, now_ms());
    Inspect* v    = inspect_of(t->win);
    const Json* r = inspect_ask(v, "DOM.getDocument", "{'depth':0}");
    r             = inspect_ask(v, "DOM.setInspectedNode", "{'nodeId':%d}",
                                (int)json_num(json_get(r, "root"), "nodeId", 0));
    CHECK(r);
    r = inspect_ask(v, "Runtime.evaluate", "{'expression':'({secret:42})'}");
    char p[300], id[20];
    snprintf(id, sizeof id, STR_FMT, STR_ARG(json_text(json_get(r, "result"), "objectId")));
    CHECK(atoi(id) > 0);
    app_enter(app_home());
    DevClient* one = dev_client(hear, NULL, DEV_TARGET, win_tab(front)->id, false);
    snprintf(p, sizeof p,
             "{'functionDeclaration':'function(o){return o.secret}','executionContextId':%d,"
             "'arguments':[{'objectId':'%s'}]}",
             dev_ctx(win_tab(front)->page, NULL)->id, id);
    heard.n = 0;
    tell(one, 1, "Runtime.callFunctionOn", p);
    CHECK(said("'error'") && !times(S("42")));
    snprintf(p, sizeof p, "{'objectId':'%s'}", id);
    heard.n = 0;
    tell(one, 2, "Runtime.getProperties", p);
    CHECK(said("'error'") && !times(S("42")));
    tell(one, 3, "Runtime.releaseObject", p);
    tell(one, 4, "Runtime.releaseObjectGroup", "{'objectGroup':''}");
    heard.n = 0;
    tell(one, 5, "Runtime.evaluate", "{'expression':'$0','includeCommandLineAPI':true}");
    CHECK(said("'subtype':'null'"));
    dev_client_free(one);
    app_enter(t->win->owner);
    r = inspect_ask(v, "Runtime.getProperties", "{'objectId':%z}", id);
    CHECK(r && json_get(r, "result"));
}

/**
 * The tree of the inspector stays whole when it is told something that does not fit what it has.
 * @param w (Win*)
 * @return (void)
 */
static void odd_tree(Win* w) {
    static const char* const some[] = {
        "{'method':'DOM.childNodeInserted','params':{'parentNodeId':%d,'previousNodeId':0,'node':"
        "{'nodeId':%d,'nodeType':1,'localName':'x','childNodeCount':0}}}",
        "{'method':'DOM.setChildNodes','params':{'parentId':%d,'nodes':[{'nodeId':%d,'nodeType':1,"
        "'localName':'x','childNodeCount':0},{'nodeId':999999,'nodeType':1,'localName':'y',"
        "'childNodeCount':0}]}}"};
    for (int i = 0; i < 2; i++) {
        load(w, markup);
        win_command(w, CMD_INSPECT);
        win_frame(w, now_ms());
        Inspect* v         = inspect_of(w);
        const INode* below = v && v->chosen ? v->chosen->first : NULL;
        CHECK(below);
        if (!below)
            return;
        Buf b = {0};
        dev_put(&b, some[i], below->id, below->up->id);
        v->client->send(v->client->ud, buf_str(&b));
        CHECK(!v->chosen);
        draw(w);
        b.n = 0;
        dev_put(&b, some[0], v->root->id, 999998);
        const int had = v->root->nkids;
        v->client->send(v->client->ud, buf_str(&b));
        CHECK(v->root->first->id == 999998 && v->root->nkids == had + 1);
        b.n = 0;
        dev_put(&b,
                "{'method':'DOM.childNodeInserted','params':{'parentNodeId':%d,'previousNodeId':"
                "999997,'node':{'nodeId':999996,'nodeType':1,'localName':'x','childNodeCount':0}}}",
                v->root->id);
        v->client->send(v->client->ud, buf_str(&b));
        CHECK(v->root->first->id == 999998 && v->root->nkids == had + 2);
        draw(w);
        buf_free(&b);
        inspect_close(w);
    }
}

/**
 * Scripts that a tool wants in every document do not come into pages of the browser itself.
 * @param w (Win*)
 * @return (void)
 */
static void own_pages(Win* w) {
    win_open(w, S("about:blank"), true, -1);
    win_frame(w, now_ms());
    load(w, markup);
    DevClient* one = dev_client(hear, NULL, DEV_TARGET, win_tab(w)->id, false);
    tell(one, 1, "Page.addScriptToEvaluateOnNewDocument", "{'source':'globalThis.got=1'}");
    tell(one, 2, "Runtime.addBinding", "{'name':'bound'}");
    load(w, markup);
    heard.n = 0;
    tell(one, 3, "Runtime.evaluate", "{'expression':'got+typeof bound'}");
    CHECK(said("1function"));
    heard.n = 0;
    win_navigate(w, S("about:settings"));
    page_run(win_tab(w)->page, 1000);
    win_frame(w, now_ms());
    Buf b = {0};
    page_eval(win_tab(w)->page, S("typeof got+typeof bound"), &b);
    CHECK(str_find(buf_str(&b), S("number")) < 0 && str_find(buf_str(&b), S("function")) < 0);
    CHECK(!times(S("about:settings")));
    heard.n = 0;
    tell(one, 4, "DOM.getDocument", "{}");
    CHECK(said("'error'"));
    buf_free(&b);
    dev_client_free(one);
    win_close_tab(w, w->active);
    DevClient* all                 = dev_client(hear, NULL, DEV_BROWSER, 0, false);
    const size_t n                 = w->tabs.n;
    static const char* const bad[] = {"about:settings", " ABOUT:settings", "javascript:1", ":"};
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        dev_put(&b, "{'id':5,'method':'Target.createTarget','params':{'url':%z}}", bad[i]);
        heard.n = 0;
        dev_message(all, buf_str(&b));
        CHECK(said("'error'") && w->tabs.n == n);
        buf_free(&b);
    }
    dev_client_free(all);
}

/**
 * Tools see no page of the browser itself, no private window, and nothing of a tab that has gone.
 * @param w (Win*)
 * @return (void)
 */
static void limits(Win* w) {
    DevClient* all = dev_client(hear, NULL, DEV_BROWSER, 0, false);
    heard.n        = 0;
    tell(all, 1, "Target.getTargets", "{}");
    CHECK(said("site.example"));
    win_open(w, S("about:settings"), true, -1);
    win_frame(w, now_ms());
    CHECK(!dev_can(win_tab(w)));
    win_command(w, CMD_INSPECT);
    CHECK(!inspect_of(w));
    heard.n = 0;
    tell(all, 2, "Target.getTargets", "{}");
    buf_putc(&heard, 0);
    CHECK(heard.n && !strstr(heard.p, "about:settings"));
    win_close_tab(w, w->active);
    heard.n = 0;
    tell(all, 3, "Page.navigate", "{'url':'https://a.example/'}");
    CHECK(said("'error'"));
    Tab* t = private_window(S("about:blank"));
    CHECK(t);
    if (t) {
        KEEP_APP;
        app_enter(t->win->owner);
        win_frame(t->win, now_ms());
        CHECK(!dev_may_see(t));
        heard.n = 0;
        tell(all, 4, "Target.getTargets", "{}");
        Buf id = {0};
        dev_target_id(DEV_TARGET, t->id, &id);
        CHECK(str_find(buf_str(&heard), buf_str(&id)) < 0);
        buf_free(&id);
        app_enter(t->win->owner);
        win_command(t->win, CMD_INSPECT);
        CHECK(inspect_of(t->win) && dev_may_see(t));
        look_across(t);
        inspect_close(t->win);
        CHECK(!dev_may_see(t));
    }
    private_end();
    dev_client_free(all);
}

/**
 * Click a point of the window.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param clicks (int)
 * @return (void)
 */
static void press(Win* w, f32 x, f32 y, int clicks) {
    win_mouse_move(w, x, y, (Mods){0}, x, y);
    win_mouse_down(w, x, y, 0, clicks, (Mods){0}, x, y);
    win_mouse_up(w, x, y, 0, clicks, (Mods){0}, x, y);
    win_frame(w, now_ms());
}

/**
 * Click a control of the inspector, which has to be there.
 * @param w (Win*)
 * @param i (int) IControl
 * @return (void)
 */
static void control(Win* w, int i) {
    win_frame(w, now_ms());
    const Rect r = chrome_rect(w, (HitId){H_INSPECT, i});
    CHECK(!rect_empty(r));
    press(w, r.x + r.w / 2, r.y + r.h / 2, 1);
}

/**
 * Find the row of a list that has a text in it.
 * @param l (const IList*)
 * @param part (const char*)
 * @return (int) -1: none
 */
static int row_with(const IList* l, const char* part) {
    for (size_t i = 0; i < l->rows.n; i++) {
        Buf b = {0};
        for (int k = 0; k < l->rows.p[i].nruns; k++)
            buf_puts(&b, l->rows.p[i].run[k].s);
        const bool is = str_find(buf_str(&b), str_c(part)) >= 0;
        buf_free(&b);
        if (is)
            return (int)i;
    }
    fprintf(stderr, "no row with: %s\n", part);
    return -1;
}

/**
 * Click the row of a list that has a text in it.
 * @param w (Win*)
 * @param l (const IList*)
 * @param part (const char*)
 * @param clicks (int)
 * @return (void)
 */
static void press_row(Win* w, const IList* l, const char* part, int clicks) {
    const int i = row_with(l, part);
    CHECK(i >= 0);
    if (i >= 0)
        press(w, l->r.x + l->r.w / 2, l->r.y + 4 + ((f32)i + .5f) * LIST_ROW - l->scroll, clicks);
}

/**
 * The inspector: the tree, styles and their changes, choosing in the page, the console.
 * @param w (Win*)
 * @return (void)
 */
static void inspector(Win* w) {
    load(w, markup);
    const f32 before = w->g.page.h;
    win_command(w, CMD_INSPECT);
    win_frame(w, now_ms());
    Inspect* v = inspect_of(w);
    CHECK(v && w->focus == FOCUS_INSPECT);
    if (!v)
        return;
    CHECK(w->g.page.h < before - 100);
    press_row(w, &v->left, "<h1 id=\"h\"", 1);
    CHECK(row_with(&v->right, ".big") >= 0 && row_with(&v->right, "padding: 3px") >= 0);
    draw(w);
    press_row(w, &v->right, "padding: 3px", 1);
    CHECK(inspect_field(w) == &v->edit);
    win_edit(w, "selectAll");
    win_insert_text(w, S("color: rgb(1, 2, 3)"));
    win_edit(w, "insertNewline");
    win_frame(w, now_ms());
    Buf b = {0};
    page_eval(win_tab(w)->page, S("getComputedStyle(h).color"), &b);
    CHECK_STR(buf_str(&b), S("rgb(1, 2, 3)"));
    CHECK(row_with(&v->right, "color: rgb(1, 2, 3)") >= 0);
    press_row(w, &v->right, "margin: 4px", 1);
    win_edit(w, "selectAll");
    win_insert_text(w, S("margin: 9px; height: 60px"));
    win_edit(w, "insertNewline");
    win_frame(w, now_ms());
    const int off = row_with(&v->right, "height: 60px");
    CHECK(off >= 0 && v->right.rows.p[off].box == 1);
    press(w, v->right.r.x + 14, v->right.r.y + 4 + ((f32)off + .5f) * LIST_ROW, 1);
    const int now_off = row_with(&v->right, "height: 60px");
    CHECK(now_off >= 0 && v->right.rows.p[now_off].box == 0 &&
          v->right.rows.p[now_off].run->struck);
    press_row(w, &v->right, "New rule", 1);
    CHECK_STR(buf_str(&v->edit.text), S("#h { "));
    win_insert_text(w, S("width: 66px"));
    draw(w);
    win_edit(w, "insertNewline");
    win_frame(w, now_ms());
    CHECK(row_with(&v->right, "width: 66px") >= 0);
    b.n = 0;
    page_eval(win_tab(w)->page,
              S("let s=getComputedStyle(h);s.marginLeft+(s.height!='60px')+s.width"), &b);
    CHECK_STR(buf_str(&b), S("9pxtrue66px"));
    b.n = 0;
    page_eval(win_tab(w)->page, S("h.id='other';document.querySelector('ul').remove()"), &b);
    win_frame(w, now_ms());
    CHECK(row_with(&v->left, "id=\"other\"") >= 0);
    b.n = 0;
    page_eval(win_tab(w)->page, S("document.body.append(' ',document.createElement('dfn'))"), &b);
    win_frame(w, now_ms());
    const int added = row_with(&v->left, "<dfn");
    CHECK(added >= 0 && added > row_with(&v->left, "<script"));
    win_command(w, CMD_FIND);
    CHECK(!w->find_open && inspect_field(w) == &v->filter);
    win_insert_text(w, S("H1"));
    win_edit(w, "insertNewline");
    win_frame(w, now_ms());
    CHECK(v->finds == 1 && v->chosen && !strcmp(v->chosen->name, "h1"));
    win_edit(w, "selectAll");
    win_insert_text(w, S("Hello"));
    win_edit(w, "insertNewline");
    win_edit(w, "insertNewline");
    win_frame(w, now_ms());
    CHECK(row_with(&v->left, ">Hello") >= 0 && !strcmp(v->chosen->name, "h1"));
    draw(w);
    control(w, IN_PICK);
    CHECK(dev_overlay_covers(w));
    press(w, w->g.page.x + 20, w->g.page.y + 20, 1);
    win_frame(w, now_ms());
    CHECK(!dev_overlay_covers(w) && v->chosen && !strcmp(v->chosen->name, "h1"));
    CHECK(!inspect_field(w));
    win_edit(w, "deleteBackward");
    b.n = 0;
    page_eval(win_tab(w)->page, S("document.querySelectorAll('h1').length"), &b);
    CHECK_STR(buf_str(&b), S("0"));
    buf_free(&b);

    control(w, IN_PANE + INSPECT_CONSOLE);
    CHECK(inspect_field(w) == &v->line);
    win_insert_text(w, S("({deep:{x:41}})"));
    win_edit(w, "insertNewline");
    win_frame(w, now_ms());
    press_row(w, &v->left, "deep", 1);
    press_row(w, &v->left, "deep: ", 1);
    CHECK(row_with(&v->left, "x: 41") >= 0);
    win_insert_text(w, S("nope("));
    win_edit(w, "insertNewline");
    win_frame(w, now_ms());
    CHECK(row_with(&v->left, "SyntaxError") >= 0);
    win_edit(w, "moveUp");
    CHECK_STR(buf_str(&v->line.text), S("nope("));
    draw(w);
    control(w, IN_CLEAR);
    CHECK(!v->logs.n);
    control(w, IN_PANE + INSPECT_NETWORK);
    draw(w);
    control(w, IN_PANE + INSPECT_SOURCES);
    CHECK(v->debugs);
    load(w, markup);
    win_frame(w, now_ms());
    press_row(w, &v->left, "page.html", 1);
    CHECK(v->script && itext_count(&v->script->plain) > 2);
    press(w, v->code.x + 10, v->code.y + 4 + CODE_ROW * 2.5f, 1);
    CHECK(v->breaks.n == 1);
    page_eval(win_tab(w)->page, S("setTimeout(work,0,4)"), &b);
    page_run(win_tab(w)->page, 200);
    buf_free(&b);
    draw(w);
    control(w, IN_CLOSE);
    CHECK(!inspect_of(w) && w->focus == FOCUS_PAGE);
    chrome_layout(w);
    CHECK(fabsf(w->g.page.h - before) < 1);
    win_command(w, CMD_CONSOLE);
    CHECK(inspect_of(w) && inspect_of(w)->pane == INSPECT_CONSOLE);
    win_close_tab(w, w->active);
    win_frame(w, now_ms());
    CHECK(!inspect_of(w));
}

static DevClient* second;
static void (*meanwhile)(void);

/**
 * DevClient.send: note the message, and do `meanwhile` when a script has stopped.
 * @param ud (void*)
 * @param json (Str)
 * @return (void)
 */
static void hear_second(void* ud, Str json) {
    UNUSED(ud);
    buf_puts(&heard, json);
    buf_putc(&heard, '\n');
    void (*const fn)(void) = meanwhile;
    if (!fn || str_find(json, S("\"Debugger.paused\"")) < 0)
        return;
    meanwhile = NULL;
    stops++;
    fn();
}

/**
 * The tool that asked goes away while its script stands still.
 * @return (void)
 */
static void tool_goes(void) {
    CHECK(dev_debug_stopped());
    dev_client_free(second);
    second = NULL;
    CHECK(!dev_theirs(win_tab(front)->id, DEV_DEBUG));
}

/**
 * The session that asked ends while its script stands still.
 * @return (void)
 */
static void session_goes(void) {
    Buf p               = {0};
    const DevSession* s = vec_last(&second->sessions);
    dev_put(&p, "{'id':70,'method':'Target.detachFromTarget','params':{'sessionId':%z}}", s->id);
    dev_message(second, buf_str(&p));
    buf_free(&p);
}

/**
 * The user closes the inspector while a line of its console stands still.
 * @return (void)
 */
static void inspector_goes(void) {
    CHECK(inspect_of(front));
    inspect_close(front);
    CHECK(!inspect_of(front));
}

/**
 * The user closes the tab whose script stands still.
 * @return (void)
 */
static void tab_goes(void) { win_close_tab(front, front->active); }

/**
 * Open a tab with the markup, and a tool on it that debugs.
 * @return (void)
 */
static void begin_second(void) {
    win_open(front, S("about:blank"), true, -1);
    win_frame(front, now_ms());
    load(front, markup);
    second = dev_client(hear_second, NULL, DEV_TARGET, win_tab(front)->id, false);
    tell(second, 1, "Page.enable", "{}");
    tell(second, 2, "Debugger.enable", "{}");
}

/**
 * Tools, sessions, tabs and our inspector may go while a script stands still for them.
 * @return (void)
 */
static void leaving(void) {
    begin_second();
    const int tab = win_tab(front)->id;
    meanwhile     = tool_goes;
    stops         = 0;
    tell(second, 3, "Runtime.evaluate",
         "{'expression':'debugger;Promise.resolve(1)','awaitPromise':true}");
    CHECK(stops == 1 && !second && !dev.clients.n && !dev.on && !dev.dead.n);
    dev_pump(now_ms());

    second = dev_client(hear_second, NULL, DEV_BROWSER, 0, false);
    Buf id = {0}, p = {0};
    dev_target_id(DEV_TARGET, tab, &id);
    dev_put(&p, "{'id':4,'method':'Target.attachToTarget','params':{'targetId':%s,'flatten':true}}",
            buf_str(&id));
    dev_message(second, buf_str(&p));
    CHECK(second->sessions.n == 2);
    char sid[33];
    snprintf(sid, sizeof sid, "%s", vec_last(&second->sessions)->id);
    p.n = 0;
    dev_put(&p, "{'id':5,'method':'Debugger.enable','sessionId':%z}", sid);
    dev_message(second, buf_str(&p));
    p.n = 0;
    dev_put(&p,
            "{'id':6,'method':'Runtime.evaluate','sessionId':%z,'params':{'expression':"
            "'debugger;Promise.resolve(1)','awaitPromise':true}}",
            sid);
    meanwhile = session_goes;
    dev_message(second, buf_str(&p));
    CHECK(!meanwhile && second->sessions.n == 1 && !dev.dead.n);
    dev_client_free(second);
    buf_free(&id);
    buf_free(&p);
    dev_pump(now_ms());

    win_command(front, CMD_CONSOLE);
    second = dev_client(hear_second, NULL, DEV_TARGET, tab, false);
    tell(second, 7, "Debugger.enable", "{}");
    inspect_ask(inspect_of(front), "Debugger.enable", "{}");
    meanwhile = inspector_goes;
    inspect_run(inspect_of(front), S("debugger;42"));
    CHECK(!meanwhile && !inspect_of(front));
    dev_pump(now_ms());
    dev_client_free(second);

    begin_second();
    meanwhile = tab_goes;
    tell(second, 8, "Runtime.evaluate", "{'expression':'debugger;1'}");
    CHECK(!meanwhile);
    dev_client_free(second);
    win_frame(front, now_ms());
    app_pump(0);
    second = NULL;
}

/**
 * Two tools debug: each hears once of every script, and only of those in its own tab.
 * @return (void)
 */
static void two_tools(void) {
    begin_second();
    DevClient* one = second;
    heard.n        = 0;
    second         = dev_client(hear_second, NULL, DEV_TARGET, win_tab(front)->id, false);
    tell(second, 1, "Debugger.enable", "{}");
    CHECK(times(S("\"Debugger.scriptParsed\"")) == 1);
    tell(second, 1, "Debugger.enable", "{}");
    CHECK(times(S("\"Debugger.scriptParsed\"")) == 1);
    DevClient* two = second;
    tell(two, 2, "Debugger.setBreakpointByUrl",
         "{'url':'https://site.example/dir/page.html','lineNumber':2}");
    win_open(front, S("about:blank"), true, -1);
    win_frame(front, now_ms());
    load(front, "<script>1;</script>");
    second  = dev_client(hear_second, NULL, DEV_TARGET, win_tab(front)->id, false);
    heard.n = 0;
    tell(second, 1, "Debugger.enable", "{}");
    CHECK(times(S("\"Debugger.scriptParsed\"")) == 1);
    CHECK(!times(S("breakpointResolved")));
    JSRuntime* rt = browser_runtime(app.b);
    u32 ids[50];
    const int n = js_debug_scripts(rt, ids, 50);
    int seen    = 0;
    for (int i = 0; i < n; i++) {
        char p[80];
        snprintf(p, sizeof p, "{'scriptId':'%u'}", ids[i]);
        heard.n = 0;
        tell(second, 2, "Debugger.getScriptSource", p);
        CHECK(!times(S("function work")));
        seen += times(S("scriptSource"));
        snprintf(p, sizeof p, "{'location':{'scriptId':'%u','lineNumber':0}}", ids[i]);
        tell(second, 3, "Debugger.setBreakpoint", p);
        seen += times(S("actualLocation"));
    }
    CHECK(n > 1 && seen == 2);
    heard.n = 0;
    tell(second, 4, "Debugger.setBreakpointByUrl",
         "{'url':'https://site.example/dir/page.html','lineNumber':2}");
    CHECK(said("'locations':[]"));
    dev_client_free(second);
    dev_client_free(two);
    dev_client_free(one);
    win_close_tab(front, front->active);
    second = NULL;
    dev_pump(now_ms());
}

/**
 * What a page puts in the way of tools: code that runs when it is described, very many styles, and
 * no end of lines in the console.
 * @return (void)
 */
static void hostile(void) {
    second = dev_client(hear_second, NULL, DEV_TARGET, win_tab(front)->id, false);
    tell(second, 1, "Runtime.enable", "{}");
    tell(second, 1, "Debugger.enable", "{}");
    stops     = 0;
    meanwhile = session_goes;
    tell(second, 2, "Runtime.evaluate",
         "{'expression':'let e=new Error(`x`);Object.defineProperty(e,`stack`,{get(){debugger;"
         "console.log(e);return `mine`}});console.log(e);1'}");
    CHECK(!stops && said("'value':1") && !times(S("mine")));
    tell(second, 2, "Runtime.evaluate",
         "{'expression':'var ran=0;Error.prepareStackTrace=()=>{ran++};Date.prototype.toString="
         "RegExp.prototype.toString=()=>{ran++;return `no`};[new Error(`boo`),new Date(NaN),/a+/gi,"
         "new Uint8Array(3)]','generatePreview':true}");
    CHECK(said("Invalid Date") && said("/a+/gi") && said("Uint8Array(3)") && said("Error: boo"));
    heard.n = 0;
    tell(second, 2, "Runtime.evaluate",
         "{'expression':'Error.prepareStackTrace=undefined;`ran`+ran'}");
    CHECK(said("ran0"));
    meanwhile = NULL;
    tell(second, 3, "Runtime.evaluate",
         "{'expression':'let m=new Map([[1,2]]);Object.defineProperty(m,`size`,{value:{}});m'}");
    CHECK(said("'subtype':'map'"));
    f64 began = now_ms();
    tell(
        second, 4, "Runtime.evaluate",
        "{'expression':'let s=``;for(let i=0;i<20000;i++)s+=`--a${i}:1;`;document.body.setAttribute"
        "(`style`,s)'}");
    heard.n = 0;
    tell(second, 5, "DOM.getDocument", "{'depth':0}");
    char p[200];
    snprintf(p, sizeof p, "{'nodeId':%d,'selector':'body'}", number_after("'nodeId':"));
    heard.n = 0;
    tell(second, 6, "DOM.querySelector", p);
    snprintf(p, sizeof p, "{'nodeId':%d}", number_after("'result':{'nodeId':"));
    tell(second, 7, "CSS.getMatchedStylesForNode", p);
    CHECK(said("--a19999"));
    heard.n = 0;
    tell(second, 8, "Page.captureScreenshot",
         "{'clip':{'x':0,'y':0,'width':1e30,'height':1e30,'scale':1}}");
    CHECK(said("'error'"));
    tell(second, 9, "Runtime.evaluate",
         "{'expression':'for(let i=0;i<70000;i++)console.log({},{},{},{})'}");
    CHECK(dev.objects.n <= 200000);
    CHECK(now_ms() - began < 60000);
    heard.n = 0;
    dev_client_free(second);
    second = NULL;
    dev_pump(now_ms());
}

/**
 * Rows of the inspector are never about what the page has taken away since they were made, and in
 * a window that is too low it is not there at all.
 * @return (void)
 */
static void stale_rows(void) {
    load(front, markup);
    win_command(front, CMD_INSPECT);
    win_frame(front, now_ms());
    const Inspect* v = inspect_of(front);
    CHECK(v && v->left.rows.n > 4);
    Buf b = {0};
    page_eval(win_tab(front)->page, S("document.body.replaceChildren()"), &b);
    win_edit(front, "moveDown");
    win_edit(front, "moveDown");
    draw(front);
    win_command(front, CMD_CONSOLE);
    page_eval(win_tab(front)->page, S("for(let i=0;i<1000;i++)console.log(i,{a:i})"), &b);
    win_frame(front, now_ms());
    page_eval(win_tab(front)->page, S("for(let i=0;i<1000;i++)console.log('x'+i)"), &b);
    draw(front);
    win_resize(front, 1200, 210, 2);
    chrome_layout(front);
    CHECK(rect_empty(inspect_rect(front, 0)) && inspect_hit(front, 600, 200) < 0);
    draw(front);
    win_resize(front, 1200, 800, 2);
    buf_free(&b);
    inspect_close(front);
    dev_pump(now_ms());
}

/**
 * Send damaged messages, and good ones with odd values, for a few seconds.
 * @return (void)
 */
static void fuzz(void) {
    static const char* const some[] = {
        "{\"id\":1,\"method\":\"DOM.getDocument\",\"params\":{\"depth\":-1,\"pierce\":true}}",
        "{\"id\":2,\"method\":\"DOM.setAttributesAsText\",\"params\":{\"nodeId\":12,\"text\":\"a=1 "
        "b\"}}",
        "{\"id\":3,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"[1,{a:2}]\"}}",
        "{\"id\":4,\"method\":\"DOM.querySelectorAll\",\"params\":{\"nodeId\":9,\"selector\":\"*\"}"
        "}",
        "{\"id\":5,\"method\":\"Page.captureScreenshot\",\"params\":{\"clip\":{\"x\":1,\"y\":1,"
        "\"width\":9,\"height\":9,\"scale\":1}}}",
        "{\"id\":6,\"method\":\"Fetch.enable\",\"params\":{\"patterns\":[{\"urlPattern\":\"*a?\"}]}"
        "}",
        "{\"id\":7,\"method\":\"Emulation.setDeviceMetricsOverride\",\"params\":{\"width\":300,"
        "\"height\":200,\"deviceScaleFactor\":1,\"mobile\":false}}",
        "{\"id\":8,\"method\":\"DOM.getBoxModel\",\"params\":{\"nodeId\":14}}",
        "{\"id\":9,\"method\":\"CSS.getMatchedStylesForNode\",\"params\":{\"nodeId\":14}}",
        "{\"id\":10,\"method\":\"Input.dispatchMouseEvent\",\"params\":{\"type\":\"mousePressed\","
        "\"x\":5,\"y\":5,\"button\":\"left\",\"clickCount\":1}}",
        "{\"id\":11,\"method\":\"DOM.removeNode\",\"params\":{\"nodeId\":20}}",
        "{\"id\":12,\"method\":\"Overlay.highlightNode\",\"params\":{\"nodeId\":14}}",
        "{\"id\":13,\"method\":\"CSS.setStyleTexts\",\"params\":{\"edits\":[{\"styleSheetId\":"
        "\"5\",\"range\":{\"startLine\":1,\"startColumn\":7},\"text\":\"/*a:b*/ c:'d;\"}]}}",
        "{\"id\":14,\"method\":\"CSS.addRule\",\"params\":{\"styleSheetId\":\"5\",\"ruleText\":"
        "\"a{b:c;d{e:f}}\"}}",
        "{\"id\":15,\"method\":\"CSS.createStyleSheet\",\"params\":{\"force\":true}}",
        "{\"id\":16,\"method\":\"CSS.setStyleSheetText\",\"params\":{\"styleSheetId\":\"6\","
        "\"text\""
        ":\"@media print{a{b:c}} d{color:red}\"}}"};

    const f64 end = now_ms() + 6000;
    srand(11);
    while (now_ms() < end) {
        char m[400];
        const int n = snprintf(m, sizeof m, "%s", some[rand() % (int)ARRAY_LEN(some)]);
        for (int k = rand() % 4; k > 0; k--) {
            const int at = 10 + rand() % (n - 10);
            m[at]        = rand() % 3 ? (char)('0' + rand() % 10) : (char)(32 + rand() % 96);
        }
        dev_message(tool, str_c(m));
        heard.n = 0;
    }
}

/**
 * Test the developer tools.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    bool busy;
    if (!scratch_new(dir, "dev"))
        return 1;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    win_set_key(w, true);
    win_open(w, S("about:blank"), true, -1);
    win_frame(w, now_ms());
    load(w, markup);
    tool = dev_client(hear, NULL, DEV_TARGET, win_tab(w)->id, false);
    runtime();
    dom();
    styles();
    accessibility(w);
    search();
    rules();
    debugger(w);
    fuzz();
    dev_client_free(tool);
    CHECK(!dev.on && !dev.clients.n);
    front = w;
    leaving();
    two_tools();
    hostile();
    stale_rows();
    limits(w);
    odd_tree(w);
    own_pages(w);
    win_open(w, S("about:blank"), true, -1);
    win_frame(w, now_ms());
    inspector(w);
    CHECK(!dev.on);
    app_free();
    buf_free(&heard);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
