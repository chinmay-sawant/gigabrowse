#include "engine.h"
#include "../child.h"
#include "../scratch.h"
#include "../test.h"
#include <stdio.h>

/**
 * Append z to b n times.
 * @param b (Buf*)
 * @param n (int)
 * @param z (const char*)
 * @return (void)
 */
static void rep(Buf* b, int n, const char* z) {
    while (n-- > 0)
        buf_puts(b, str_c(z));
}

/**
 * Write an SVG with absurd sizes, long coordinate lists and a script that removes the root.
 * @param b (Buf*)
 * @return (void)
 */
static void make_bad(Buf* b) {
    buf_puts(b, S("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"-5\" height=\"NaN\" "
                  "viewBox=\"0 0 0 0\"><style>*{display:none}</style><foreignObject width=\"1e30\" "
                  "height=\"1e30\"><div "
                  "xmlns=\"http://www.w3.org/1999/xhtml\">x</div></foreignObject><text x=\""));
    rep(b, 3000, "1 ");
    buf_puts(b, S("\">"));
    rep(b, 3000, "y");
    buf_puts(b, S("</text><script>document.documentElement.remove()</script></svg>"));
}

/**
 * Write a form of extreme controls whose script changes the type of each many times.
 * @param b (Buf*)
 * @return (void)
 */
static void make_forms(Buf* b) {
    buf_puts(b, S("<!doctype html><form id=f><select size=3 multiple>"));
    rep(b, 500, "<option>x");
    buf_puts(b, S("</select><select><optgroup><option selected>q</select><input type=range min=9 "
                  "max=1 step=0><input type=number value=1e999><input type=date "
                  "value=\"99999-99-99\"><input type=color value=zz><textarea rows=99999999 "
                  "cols=99999999>x</textarea><progress value=9 max=0></progress><meter min=9 "
                  "max=1 low=5 high=2></meter></form><script>const "
                  "f=document.getElementById(\"f\");for(const e of f.elements){for(const t of "
                  "[\"text\",\"file\",\"radio\",\"range\",\"date\",\"hidden\",\"image\",\"color\"])"
                  "{try{e.type=t;e.value=\"1\";e.select&&e.select();e.focus();"
                  "e.setSelectionRange&&e.setSelectionRange(1e9,-1)}catch(x){}}}f.remove();f.reset("
                  ")</script>"));
}

/**
 * Write a sheet of deeply nested selectors, long combinator chains and nested @media.
 * @param b (Buf*)
 * @return (void)
 */
static void make_selectors(Buf* b) {
    buf_puts(b, S("<!doctype html><style>"));
    rep(b, 400, ":is(");
    buf_putc(b, 'a');
    rep(b, 400, ")");
    buf_puts(b, S("{color:red} "));
    rep(b, 5000, "a>");
    buf_puts(b,
             S("b{color:red} :has(:has(*)){} *:nth-child(99999999999n+99999999999){color:blue} "));
    rep(b, 300, "@media screen{");
    buf_puts(b, S("p{color:red"));
    rep(b, 301, "}");
    buf_puts(b, S("</style><a><b>x"));
}

/**
 * Write use, pattern, mask and clip-path cycles, and use elements that multiply by 3^25.
 * @param b (Buf*)
 * @return (void)
 */
static void make_svg_use_cycle(Buf* b) {
    buf_puts(b,
             S("<!doctype html><svg><g id=a><use href=\"#b\"/></g><g id=b><use href=\"#a\"/><use "
               "href=\"#b\"/></g><pattern id=p fill=\"url(#p)\" width=1 height=1>"
               "<rect fill=\"url(#p)\" width=1 height=1 /></pattern><rect fill=\"url(#p)\" width=9 "
               "height=9 mask=\"url(#m)\" clip-path=\"url(#c)\" "
               "filter=\"url(#f)\"/><mask id=m mask=\"url(#m)\"><rect mask=\"url(#m)\" width=9 "
               "height=9 /></mask><clipPath id=c clip-path=\"url(#c)\"><rect width=3 "
               "height=3 clip-path=\"url(#c)\"/></clipPath><filter id=f><feImage "
               "href=\"#a\"/></filter>"));
    for (int i = 0; i < 25; i++) {
        buf_printf(b, "<g id=u%d>", i);
        for (int k = 0; k < 3; k++)
            buf_printf(b, "<use href=\"#u%d\"/>", i + 1);
        buf_puts(b, S("</g>"));
    }
    buf_puts(b, S("<g id=u25><rect width=1 height=1 /></g></svg>"));
}

/**
 * Write long runs of combining marks, emoji, bidi controls and joiners, narrowly wrapped.
 * @param b (Buf*)
 * @return (void)
 */
static void make_text_storm(Buf* b) {
    buf_puts(b, S("<!doctype html><meta "
                  "charset=utf-8><style>p{width:30px;hyphens:auto;text-overflow:ellipsis;writing-"
                  "mode:vertical-rl;-webkit-line-clamp:2;"
                  "display:-webkit-box;overflow:hidden}</style><p>"));

    static const struct {
        int n;
        const char* s;
    } runs[] = {{3000, "a\u0301"},
                {200, "\u202e"},
                {500, "\u05d0\u05d1"},
                {300, "\U0001f468\u200d\U0001f469\u200d\U0001f467\u200d\U0001f466"},
                {500, "\u200d"},
                {500, "\ufeff\u00ad"},
                {200, "\u0928\u092e\u0938\u094d\u0924\u0947"}};

    for (size_t i = 0; i < ARRAY_LEN(runs); i++)
        rep(b, runs[i].n, runs[i].s);
    buf_puts(b, S("<p contenteditable>"));
    rep(b, 20000, "x");
}

/**
 * Write custom properties that refer to themselves, and ones that grow by four each level.
 * @param b (Buf*)
 * @return (void)
 */
static void make_var_cycles(Buf* b) {
    buf_puts(b, S("<!doctype html><style>:root{--a:var(--b);--b:var(--a);--c:var(--c);--l0:x x;"));
    for (int i = 1; i < 40; i++)
        buf_printf(b, "--l%d:var(--l%d) var(--l%d) var(--l%d) var(--l%d);", i, i - 1, i - 1, i - 1,
                   i - 1);
    buf_puts(b, S("}p{width:var(--a);color:var(--l39);content:var(--l30)}p::before{content:var(--"
                  "l25)}</style><p>x"));
}

typedef struct Case {
    const char* name;
    Str text;
    void (*make)(Buf*);
} Case;

#define DOC(name, lit) {name, {lit, sizeof(lit) - 1}, NULL}
static const Case cases[] = {
    {"bad.svg", .make = make_bad},
    DOC("animation-gc.html",
        "<!doctype html><style>@keyframes k{to{opacity:0}}div{animation:k .02s "
        "3}</style><script>for(let i=0;i<300;i++){const d=document.createElement("
        "\"div\");document.body?.append(d)}function mk(i){const "
        "d=document.createElement(\"div\");document.body.append(d);const a=d.animate([{opacity:0}],"
        "{duration:i%9});a.finished.catch(()=>{});if(i%2)a.cancel();if(i%5)d.remove();return new "
        "WeakRef(d)}onload=()=>{let n=0;(function f(){for(let i=0;"
        "i<30;i++)mk(i);let g=[];for(let "
        "i=0;i<20000;i++)g.push({a:[i]});document.getAnimations().length;if(n++<20)setTimeout(f)})("
        ")}</script><body><div>x"),
    DOC("broken-float.html",
        "<!doctype html><div style=\"width:0;columns:1;column-fill:auto;height:10px\"><div "
        "style=float:left></div><span><span style=padding-right:1px><div style=\"float:left;"
        "width:20px;height:11px\"></div></span>line</span></div>"),
    DOC("custom-elements.html",
        "<!doctype html><script>class A extends "
        "HTMLElement{constructor(){super();this.attachShadow({mode:\"open\"}).innerHTML=\"<slot></"
        "slot><style>:host{"
        "display:flex}</"
        "style>\"}connectedCallback(){this.remove();if(A.n++<100)document.documentElement.append("
        "this)}disconnectedCallback(){"
        "this.innerHTML=\"<x-a></"
        "x-a>\"}attributeChangedCallback(){this.removeAttribute(\"q\")}static "
        "observedAttributes=[\"q\"]}A.n=0;"
        "customElements.define(\"x-a\",A);document.write(\"<x-a q=1><x-a>\")</script>"),
    DOC("deep-divs.html",
        "<!doctype html><script>document.write(\"<div>\".repeat(20000)+\"deep\")</script>"),
    DOC("deep-dom-script.html",
        "<!doctype html><body><script>let n=document.body;for(let i=0;i<30000;i++){const "
        "c=document.createElement(i%3?\"div\":\"span\");n.appendChild(c);n=c}"
        "n.textContent=\"x\";document.body.offsetHeight;document.body.innerHTML;document.body."
        "cloneNode(true);document.body.textContent;"
        "document.body.remove()</script>"),
    DOC("deep-inline.html",
        "<!doctype html><script>document.write(\"<b><i><span>\".repeat(4000)+\"deep\")</script>"),
    DOC("document-write.html",
        "<!doctype html><script>let n=0;function "
        "w(){if(n++<200)document.write(\"<script>w()</"
        "\"+\"script><p>\"+n)}w();document.close();setTimeout(()=>{"
        "document.open();document.write(\"<script>document.open();document.write(1);document.close("
        ")</\"+\"script>\");document.close()})</script>"),
    {"forms.html", .make = make_forms},
    DOC("frame-recursion.html",
        "<!doctype html><script>function f(d,n){if(n>30)return;const "
        "i=d.createElement(\"iframe\");d.body.append(i);f(i.contentDocument,n+1)}onload=()=>"
        "f(document,0)</script>"),
    DOC("frame-rebuild.html",
        "<!doctype html><body><script>let n=0;new MutationObserver(()=>{if(n++>20000)return;for("
        "const f of document.querySelectorAll('iframe'))f.remove();for(let i=0;i<3;i++)document."
        "body.append(document.createElement('iframe'));window[0]&&window[0].document}).observe("
        "document.body,{childList:true});document.body.append('x')</script>"),
    DOC("frame-suicide.html",
        "<!doctype html><iframe id=a "
        "srcdoc=\"<script>parent.document.getElementById('a').remove(); document.body.innerHTML=1; "
        "location.reload()</script>\">"
        "</iframe><iframe srcdoc=\"<script>top.document.open(); top.document.write('gone'); "
        "top.document.close()</script>\"></iframe>"),
    DOC("huge-numbers.html",
        "<!doctype html><style>div{width:1e38px;height:1e38px;margin:-1e38px;border:99999999px "
        "solid;font-size:1e9px;line-height:1e30;letter-spacing:1e20px;"
        "transform:scale(1e30) rotate(1e30deg) perspective(0);filter:blur(1e9px);box-shadow:0 0 "
        "1e9px 1e9px red;border-radius:1e30px;z-index:2147483648;"
        "column-width:.0001px;background:repeating-linear-gradient(red 0,blue "
        "1e-30px)}</style><div>x<div style=\"grid-template-columns:repeat(1000000,1px);"
        "display:grid\"><div "
        "style=\"grid-column:99999999;grid-row:-99999999\">y</div></div><table><td "
        "colspan=99999999 rowspan=99999999>z</table><svg "
        "width=1e30 height=1e30 viewBox=\"0 0 1e-30 1e-30\"><path d=\"M0 0L1e38 1e38A1e38 1e-38 0 "
        "0 0 1 1\" stroke-width=1e30 stroke-dasharray=\".00001\" "
        "stroke=red /></svg></div>"),
    DOC("loops.html",
        "<!doctype "
        "html><style>div{container-type:size;overflow:auto;position:sticky;top:0}@container "
        "(min-width:100px){p{width:50px;height:9999px}}@container "
        "(max-width:100px){p{width:200%}}</style><div "
        "style=\"display:inline-flex;max-width:max-content\"><div "
        "style=\"width:50%;min-width:min-content\"><p "
        "style=\"width:150%;aspect-ratio:1\">x</p></div></div><script>let n=0;(function "
        "f(){document.querySelector(\"p\").style.marginLeft=(n^=1)+\"px\";"
        "requestAnimationFrame(f)})();setInterval(()=>location.hash=n++,1)</script>"),
    DOC("modules.html", "<!doctype html><script "
                        "type=importmap>{\"imports\":{\"a\":\"./a/\",\"\":\"x\",\"b/\":\"nope\"}}</"
                        "script><script type=module>import \"a\"; import "
                        "\"./modules.html\"; await 1</script><script "
                        "type=module>import(\"data:text/javascript,import('data:text/"
                        "javascript,throw 1');export default "
                        "1\").then(m=>{location.href=\"javascript:document.body.remove()\"}); "
                        "await new Promise(()=>{})</script>"),
    DOC("moved-out-image.html",
        "<!doctype html><style>div{background:url(bad.svg)}</style><iframe id=f></iframe><div "
        "id=d><img id=i srcset=\"bad.svg 1x, x.png 2x\" sizes=50vw>"
        "<picture><source media=\"(max-width:500px)\" srcset=x.png><img "
        "src=bad.svg></picture><video id=v src=x.mp4></video><audio src=y.mp3></audio></div>"
        "<script>const "
        "o=document.implementation.createHTMLDocument(\"\"),i=document.getElementById(\"i\"),d="
        "document.getElementById(\"d\"),v="
        "document.getElementById(\"v\");i.src=\"z.png\";i.srcset=\"bad.svg "
        "3x\";o.body.append(i);i.src=\"bad.svg\";const w=f.contentDocument;w.body.append(v);"
        "v.src=\"q.mp4\";v.load();f.remove();v.play().catch(()=>{});v.src=\"r.mp4\";setTimeout(()=>"
        "{o.body.append(d);v.load();document.body.append(d);"
        "o.body.append(i)})</script>"),
    DOC("mutate-in-events.html",
        "<!doctype html><style>div{transition:all .01s;animation:a .02s infinite}@keyframes "
        "a{to{width:200px}}</style><body><div id=d tabindex=0>x<input "
        "autofocus onfocus=\"this.remove()\" onblur=\"document.body.innerHTML=''\"></div>\n"
        "<script>for(const t of "
        "[\"scroll\",\"resize\",\"mousemove\",\"mousedown\",\"click\",\"wheel\",\"keydown\","
        "\"focusin\",\"transitionrun\",\"transitionen"
        "d\",\"animationiteration\",\"animationstart\"])addEventListener(t,e=>{const "
        "p=e.target.parentNode;if(p&&p.removeChild)p.removeChild(e.target);const "
        "n=document.createElement(\"div\");n.tabIndex=0;n.textContent=\"y\";(document.body||"
        "document.documentElement||document).append(n)},true);\n"
        "let k=0;const o=new "
        "MutationObserver(()=>{if(k++<50)document.body&&document.body.append(\"m\")});o.observe("
        "document,{"
        "childList:true,subtree:true,attributes:true});\n"
        "new ResizeObserver(e=>{for(const x of "
        "e)if(k++<100)x.target.style.width=k+\"px\"}).observe(document.getElementById(\"d\"))</"
        "script>"),
    DOC("nan-geometry.html",
        "<!doctype "
        "html><script>onload=()=>{scrollTo(NaN,Infinity);scrollBy(-1/"
        "0,1e308);document.elementFromPoint(NaN,1e308);document.elementFromPoint(-1e9,3);"
        "const "
        "c=document.createElement(\"canvas\");document.body.append(c);c.width=1e9;c.height=1e9;c."
        "offsetWidth;for(const e of "
        "document.querySelectorAll(\"*\")){e.scrollTop=1e300;e.scrollIntoView();e.style.width="
        "\"calc(1px/0)\";e.style.height=\"calc(NaN*1px)\";e.offsetTop}}"
        "</script><div style=\"overflow:scroll;height:20px\"><div style=\"height:1e9px\">x"),
    DOC("nested-tables-flex-grid.html",
        "<!doctype html><script>document.write('<table><tr><td><div style=\"display:flex\"><div "
        "style=\"display:grid\">'.repeat(60)+\"x\")</script>"),
    DOC("objects.html",
        "<!doctype html><object data=\"objects.html\"><object data=\"bad.svg\"><embed "
        "src=\"truncated.xml\"></object></object><script>onload=()=>{for(const e "
        "of "
        "document.querySelectorAll(\"object,embed\")){e.data=e.src=\"deep-inline.html\";e.type=\"x/"
        "y\";const p=e.parentNode;p.removeChild(e);p.append(e)}}"
        "</script>"),
    DOC("remove-self.html", "<!doctype html><body onload=\"document.documentElement.remove(); "
                            "document.appendChild(document.createElement('html'))\"><script>"
                            "document.currentScript.remove(); document.body.append(\"x\"); "
                            "document.head.remove()</script><p>text"),
    DOC("select-in-option.html", "<!doctype html><select id=s></select><script>const "
                                 "s=document.getElementById('s'),o=document.createElement('option')"
                                 ";o.append(s);document.body.append(o);"
                                 "for(const f of "
                                 "[()=>s[0]=o,()=>s[3]=o,()=>s.options[1]=o,()=>s.add(o),()=>s."
                                 "append(o)])try{f()}catch(e){}s.innerHTML</script>"),
    DOC("root-lines.html",
        "<!doctype html><style>*{display:contents;animation:k 1s infinite;font:20ch "
        "serif}@keyframes k{50%{letter-spacing:3px}}</style>some text <b>in the "
        "viewport's own lines</b><table popover id=t><td>cell</table><input><script>let "
        "n=0;(function f(){const b=document.body||document.documentElement;"
        "switch(n%6){case 0:t.showPopover();break;case "
        "1:b.append(document.createElement(\"input\"),\"tail\");break;case "
        "2:b.style.display=\"block\";break;"
        "case 3:document.documentElement.style.display=\"inline\";break;case "
        "4:t.hidePopover();b.firstChild.remove();break;case 5:b.style.display=\"\";"
        "document.documentElement.style.display=\"\"}if(n%4)b.getBoundingClientRect();if(n++<60)"
        "setTimeout(f)})()</script>"),
    DOC("selection.html",
        "<!doctype html><body contenteditable><p>a<b>b</b><p>c<script>onload=()=>{const "
        "s=getSelection();for(const c of "
        "[\"bold\",\"insertHTML\",\"delete\",\"insertParagraph\",\"insertText\",\"italic\","
        "\"undo\",\"redo\",\"selectAll\",\"forwardDelete\",\"createLink\",\"r"
        "emoveFormat\"]){s.selectAllChildren(document.body);document.execCommand(c,false,\"<i>x</"
        "i><script>1<\\/script>\")}s.collapse(document.body,0);"
        "document.body.remove();document.execCommand(\"insertText\",false,\"y\");s.modify("
        "\"extend\",\"forward\",\"line\")}</script>"),
    {"selectors.html", .make = make_selectors},
    DOC("style-storm.html", "<!doctype html><script>for(let i=0;i<300;i++){const "
                            "s=document.createElement(\"style\");s.textContent=`.a${i}{color:red}@"
                            "media(min-width:${i}px){.b{"
                            "width:${i}px}}@import "
                            "\"x${i}.css\";`;document.head.append(s);if(i%3)s.remove()}onload=()=>{"
                            "for(const s of [...document.styleSheets]){try{"
                            "while(s.cssRules.length)s.deleteRule(0)}catch(e){}}document."
                            "adoptedStyleSheets=[]}</script><p class=b>x"),
    DOC("svg-hidden.html",
        "<!doctype html><svg style=\"display:none\"><path id=p d=\"M0 0h9v9z\"/></svg><script>"
        "p.getBBox();p.getScreenCTM();p.parentNode.getBoundingClientRect()</script>"),
    {"svg-use-cycle.html", .make = make_svg_use_cycle},
    {"text-storm.html", .make = make_text_storm},
    DOC("truncated.xml",
        "<?xml version=\"1.0\"?><!DOCTYPE a [<!ENTITY a \"&b;&b;&b;&b;&b;&b;&b;&b;\"><!ENTITY b "
        "\"&c;&c;&c;&c;&c;&c;&c;&c;\"><!ENTITY c \"&d;&d;&d;&d;&d;&d;\">"
        "<!ENTITY d \"ddddddddddddddddddddddddd\">]><a>&a;&a;&a;<b"),
    {"var-cycles.html", .make = make_var_cycles},
};

#define JOBS 3
static VEC(char*) files;

/**
 * Tell whether a file name has the extension of a document.
 * @param n (const char*)
 * @return (bool)
 */
static bool page_file(const char* n) {
    Str s = str_c(n);
    return str_ends(s, S(".html")) || str_ends(s, S(".htm")) || str_ends(s, S(".xhtml")) ||
           str_ends(s, S(".svg")) || str_ends(s, S(".xml"));
}

/**
 * Collect the documents below a directory: all of them, or only WPT crash tests.
 * @param dir (const char*)
 * @param all (bool)
 * @param depth (int)
 * @return (void)
 */
static void walk(const char* dir, bool all, int depth) {
    OsDir* d  = depth > 12 ? NULL : os_dir_open(dir);
    bool mine = all || strstr(dir, "crashtests");
    for (const char* e; (e = os_dir_next(d));) {
        if (e[0] == '.' || !strcmp(e, "support") || !strcmp(e, "resources"))
            continue;
        char p[1024];
        OsStat st;
        snprintf(p, sizeof p, "%s/%s", dir, e);
        if (!os_stat(p, &st))
            continue;
        if (st.dir)
            walk(p, all, depth + 1);
        else if (page_file(p) && (mine || strstr(e, "-crash.")))
            vec_push(&files, str_dupz(str_c(p)));
    }
    os_dir_close(d);
}

/**
 * Cases are loaded from files, as a page and the documents it embeds would be.
 * @param dir (const char*)
 * @return (bool)
 */
static bool write_cases(const char* dir) {
    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        Buf b = {0};
        char p[1024];
        if (cases[i].make)
            cases[i].make(&b);
        else
            buf_puts(&b, cases[i].text);
        snprintf(p, sizeof p, "%s/%s", dir, cases[i].name);
        bool ok = file_write(p, buf_str(&b));
        buf_free(&b);
        if (!ok) {
            fprintf(stderr, "cannot write %s\n", p);
            return false;
        }
    }
    return true;
}

/**
 * Queue one case of the table by name, or all when name is NULL; false when unknown.
 * @param dir (const char*)
 * @param name (const char*)
 * @return (bool)
 */
static bool add_case(const char* dir, const char* name) {
    bool any = false;
    for (size_t i = 0; i < ARRAY_LEN(cases); i++)
        if (!name || !strcmp(cases[i].name, name)) {
            char p[1024];
            snprintf(p, sizeof p, "%s/%s", dir, cases[i].name);
            vec_push(&files, str_dupz(str_c(p)));
            any = true;
        }
    return any;
}

/**
 * Order C strings for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_name(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/**
 * Load one document and use it as a user would; runs in a child process.
 * @param path (const char*)
 * @return (void)
 */
static void visit(const char* path) {
    Buf url = {0}, out = {0}, real = {0};
    if (!os_full_path(path, &real))
        _exit(3);
    buf_puts(&url, real.p[0] == '/' ? S("file://") : S("file:///"));
    url_percent_encode(str_c(real.p), "path", &url);
    buf_free(&real);
    Browser* b = browser_new(NULL);
    Page* p    = page_new(b, &(PageHost){0}, 800, 600, 1);
    Surface* s = surface_new(800, 600);
    page_navigate(p, buf_str(&url));
    for (int i = 0; i < 6; i++) {
        page_step(p, 5);
        if (page_needs_paint(p))
            page_paint(p, s);
    }
    page_run(p, 1500);
    page_paint(p, s);
    for (int i = 0; i < 6; i++) {
        MouseInfo m = {.x = (f32)(i * 137 % 800), .y = (f32)(i * 211 % 600), .detail = 1};
        page_mouse_move(p, &m);
        page_mouse_button(p, &m, true);
        page_mouse_button(p, &m, false);
        page_wheel(p, &(MouseInfo){.x = m.x, .y = m.y, .wheel_y = 90});
        page_key(p, &(KeyInfo){.key = S("Tab"), .code = S("Tab"), .keycode = 9}, true);
        page_edit_command(p, "insertTab");
        page_step(p, 5);
    }
    page_edit_command(p, "selectAll");
    page_insert_text(p, S("x"), false);
    page_resize(p, 320, 480, 2);
    page_run(p, 200);
    page_paint(p, s);
    page_set_zoom(p, 3);
    page_set_dark(p, true);
    page_run(p, 200);
    page_paint(p, s);
    page_eval(p,
              S("for (const e of [...document.querySelectorAll('*')].slice(0, 400)) { "
                "e.getBoundingClientRect(); getComputedStyle(e).cssText; e.style.display = 'grid'; "
                "e.offsetWidth; e.style.position = 'fixed'; e.offsetTop; if (e !== "
                "document.documentElement) e.remove() } 1"),
              &out);
    page_run(p, 300);
    page_paint(p, s);
    page_go(p, -1);
    page_run(p, 100);
    page_free(p);
    surface_free(s);
    browser_free(b);
    buf_free(&url);
    buf_free(&out);
}

typedef struct Job {
    OsChild child;
    size_t i;
    f64 t;
    char log[700];
} Job;

/**
 * Collect the documents: the built-in cases, and what the arguments or CRASH_WPT name.
 * @param dir (const char*) with the built-in cases
 * @param argc (int)
 * @param argv (char**)
 * @return (void)
 */
static void collect(const char* dir, int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        OsStat st;
        if (add_case(dir, argv[i]))
            continue;
        if (os_stat(argv[i], &st) && st.dir)
            walk(argv[i], true, 0);
        else
            vec_push(&files, str_dupz(str_c(argv[i])));
    }
    if (argc < 2) {
        add_case(dir, NULL);
        if (getenv("CRASH_WPT"))
            walk("third_party/wpt", false, 0);
    }
    if (files.n)
        qsort(files.p, files.n, sizeof *files.p, by_name);
}

/**
 * Start a child that visits a document for at most limit seconds of its own time, its
 * stderr going to a log.
 * @param self (const char*) this program
 * @param j (Job*) with the name of its log
 * @param i (size_t) in files
 * @param limit (int)
 * @return (void)
 */
static void job_start(const char* self, Job* j, size_t i, int limit) {
    char ms[16];
    snprintf(ms, sizeof ms, "%d", limit * 1000);
    const char* args[] = {self, "-visit", files.p[i], j->log, ms, NULL};
    j->i               = i;
    j->t               = now_ms();
    if (!os_spawn(args, false, &j->child))
        panic("cannot start %s", self);
}

/**
 * Print up to seven lines of a log that say what went wrong and where.
 * @param path (const char*)
 * @return (void)
 */
static void print_log(const char* path) {
    Buf l = {0};
    if (file_read(path, &l)) {
        int n = 0;
        for (size_t i = 0; i < l.n && n < 7;) {
            const char* e = memchr(l.p + i, '\n', l.n - i);
            Str line      = str_n(l.p + i, e ? (size_t)(e - l.p) - i : l.n - i);
            i += line.n + 1;
            if (str_find(line, S("ERROR: ")) >= 0 || str_find(line, S("runtime error")) >= 0 ||
                str_find(line, S("panic")) >= 0 ||
                (str_find(line, S(" in ")) > 0 && str_find(line, S("src/")) > 0)) {
                printf("    " STR_FMT "\n", STR_ARG(str_sub(line, 0, 200)));
                n++;
            }
        }
    }
    buf_free(&l);
}

/**
 * Report a child that has ended, when it did not end well.
 * @param j (const Job*)
 * @param code (int) see os_child_done
 * @return (bool) whether the document brought it down
 */
static bool job_failed(const Job* j, int code) {
    if (code) {
        printf("%s %s\n", code == CHILD_HUNG ? "HANG " : "CRASH", files.p[j->i]);
        print_log(j->log);
    }
    os_remove(j->log);
    return code != 0;
}

/**
 * Visit each document in a process of its own and report those that crash or hang.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    os_args(&argc, &argv);
    if (argc == 3 && !strcmp(argv[1], "-w"))
        return write_cases(argv[2]) ? 0 : 1;
    if (argc == 5 && !strcmp(argv[1], "-visit")) {
        if (!freopen(argv[3], "w", stderr))
            return 4;
        child_limit(atof(argv[4]), 24 * atof(argv[4]));
        visit(argv[2]);
        _exit(0);
    }
    ScratchPath dir;
    if (!scratch_new(dir, "crash_cases") || !write_cases(dir))
        return 1;
    collect(dir, argc, argv);
    int part = 0, parts = 1, limit = 25;
    if (getenv("SHARD"))
        sscanf(getenv("SHARD"), "%d/%d", &part, &parts);
    parts = MAX(parts, 1);

    Job job[JOBS];
    OsChild* running[JOBS] = {0};
    int bad = 0, seen = 0;
    f64 slowest = 0;
    char* slow  = NULL;
    size_t next = 0;
    for (int code, k;;) {
        for (k = 0; k < JOBS; k++) {
            while (next < files.n && (int)(next % (size_t)parts) != part)
                next++;
            if (running[k] || next == files.n)
                continue;
            snprintf(job[k].log, sizeof job[k].log, "%s/log %d", dir, k);
            job_start(argv[0], &job[k], next++, limit);
            running[k] = &job[k].child;
            seen++;
        }
        if ((k = child_any(running, JOBS, &code)) < 0)
            break;
        running[k] = NULL;
        bad += job_failed(&job[k], code);
        if (now_ms() - job[k].t > slowest) {
            slowest = now_ms() - job[k].t;
            slow    = files.p[job[k].i];
        }
    }
    printf("%d documents, %d brought it down; slowest %.0f ms %s\n", seen, bad, slowest,
           slow ? slow : "");
    CHECK(!bad);
    CHECK(scratch_free(dir));
    for (size_t i = 0; i < files.n; i++)
        free(files.p[i]);
    vec_free(&files);
    TEST_DONE();
}
