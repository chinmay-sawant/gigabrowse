#include "kit/kit.h"
#include "../../src/shell/shell.h"

#define TRY                                                                                        \
    "<script>window.t = f => { try { return '' + f() } catch (e) { return e.name } }</script>"
#define SVG "<svg xmlns='http://www.w3.org/2000/svg' width='9' height='9'>"

/**
 * Requests that scripts may not make, and answers that they may not read.
 * @return (void)
 */
static void requests(void) {
    show("<script>window.get = (u, o) => { document.title = ''; fetch(u, o).then(async r => "
         "document.title = r.type + '|' + await r.text(), e => document.title = e.name) }"
         "</script>");
    js("get('~a~/r?body=open', {mode: 'no-cors'})");
    expect("document.title", "opaque|");
    js("get('~a~/echo?1', {mode: 'no-cors', method: 'PUT'})");
    expect("document.title", "TypeError");
    js("get('~a~/r?status=302&h=Access-Control-Allow-Origin:*&h=Location:~b~/r?body=other')");
    expect("document.title", "TypeError");
    js("get('/r?status=302&h=Location:~b~/r?body=other', {redirect: 'manual'})");
    expect("document.title", "opaqueredirect|");
    js("get('/r?status=302&h=Location:about:settings')");
    expect("document.title", "TypeError");
    js("get('/echo?2', {headers: {Cookie: 'a=evil', Host: 'evil', Origin: 'evil', Referer: 'evil', "
       "'Sec-Fetch-Site': 'evil', 'Proxy-Authorization': 'evil', 'X-HTTP-Method-Override': "
       "'TRACE'}})");
    expect("document.title.startsWith('basic|') && !/evil|TRACE/.test(document.title)", "true");
    js("fetch('~a~/r?body=x&h=Access-Control-Allow-Origin:*&h=X-Secret:1&h=Set-Cookie:a=1').then("
       "r => document.title = 'keys ' + [...r.headers.keys()])");
    expect("document.title.startsWith('keys ') && !/secret|cookie/.test(document.title)", "true");
}

/**
 * Pictures of another site are shown and not read, also when a redirect leads to them, and when the
 * page says afterwards that it asked with CORS.
 * @return (void)
 */
static void pictures(void) {
    serve("/p.svg", "image/svg+xml",
          SVG "<rect width='9' height='9' fill='red'/><script>top.ran = 1</script></svg>");
    show(TRY "<img id=i src='~a~/p.svg'><img id=k src='/r?status=302&h=Location:~a~/p.svg'><script>"
             "window.draw = e => t(() => { const c = document.createElement('canvas'), x = "
             "c.getContext('2d'); x.drawImage(e, 0, 0); return x.getImageData(0, 0, 1, 1).data })"
             "</script>");
    expect("i.complete && k.complete && i.naturalWidth", "9");
    expect("draw(i)", "SecurityError");
    expect("draw(k)", "SecurityError");
    CHECK(!has(js("(i.crossOrigin = '', draw(i))"), "255"));
    js("createImageBitmap(k).then(b => window.bm = draw(b), e => window.bm = e.name)");
    expect("bm", "SecurityError");
    expect("typeof ran", "undefined");
}

/**
 * Pictures of the page itself, and those that came with CORS, are read by script as ever.
 * @return (void)
 */
static void own_pictures(void) {
    serve("/p.svg", "image/svg+xml\nAccess-Control-Allow-Origin: *",
          SVG "<rect width='9' height='9' fill='red'/></svg>");
    show(TRY "<img src='/p.svg'><img src='/r?status=302&h=Location:/p.svg'><img crossorigin "
             "src='~a~/p.svg'><img src=\"data:image/svg+xml," SVG
             "<rect width='9' height='9' fill='%23f00'/></svg>\"><img id=b><script>fetch('/p.svg')"
             ".then(r => r.blob()).then(x => b.src = URL.createObjectURL(x)); window.draw = e => "
             "t(() => { const c = document.createElement('canvas'), x = c.getContext('2d'); "
             "x.drawImage(e, 0, 0); return x.getImageData(0, 0, 1, 1).data.length })</script>");
    expect("b.naturalWidth", "9");
    expect("[...document.images].map(draw).join()", "4,4,4,4,4");
}

/**
 * Nor are their style sheets, whatever the document around them is called.
 * @return (void)
 */
static void sheets(void) {
    serve("/s.css", "text/css", "p{color:rgb(1,2,3)}");
    show(TRY "<link id=l rel=stylesheet href='~a~/s.css'><link rel=stylesheet href='/s.css'><link "
             "rel=stylesheet href='/r?status=302&h=Location:~a~/s.css'><style>@import "
             "url('~a~/s.css');</style><iframe id=f srcdoc=\"<link rel=stylesheet href='~a~/s.css'>"
             "\"></iframe><iframe id=g></iframe><script>window.r = (d, i) => t(() => "
             "d.styleSheets[i].cssRules[0].selectorText); g.contentDocument.head.innerHTML = "
             "\"<link rel=stylesheet href='~a~/s.css'>\"</script>");
    loaded();
    expect("r(document, 0)", "SecurityError");
    expect("r(document, 1)", "p");
    expect("r(document, 2)", "SecurityError");
    expect("t(() => document.styleSheets[3].cssRules[0].styleSheet.cssRules)", "SecurityError");
    expect("r(f.contentDocument, 0)", "SecurityError");
    expect("r(g.contentDocument, 0)", "SecurityError");
    expect("(l.crossOrigin = '', r(document, 0))", "SecurityError");
}

/**
 * What a page learns of a window of another site, and scripts that it sends there.
 * @return (void)
 */
static void windows(void) {
    static const char* const no[] = {"w.location.href",
                                     "w.document",
                                     "w.secret",
                                     "w.secret = 2",
                                     "w.name",
                                     "w.localStorage",
                                     "w.eval('1')",
                                     "w.frameElement",
                                     "w.location.reload()",
                                     "delete w.secret",
                                     "w.history",
                                     "Reflect.get(w, 'Function')",
                                     "Object.getOwnPropertyDescriptor(w, 'secret')",
                                     "Object.defineProperty(w, 'x', {value: 1})"};
    show(TRY "<iframe id=f name=in src='~b~/r?body=<script>window.secret=1</script><iframe>'>"
             "</iframe>");
    loaded();
    js("window.w = f.contentWindow");
    expect("w.length", "1");
    for (size_t i = 0; i < ARRAY_LEN(no); i++)
        expect(text("t(() => %s)", no[i]), "SecurityError");
    expect("f.contentDocument === null && w.close.constructor('return this')() === window", "true");
    js("w.location = 'javascript:parent.ran=1'; open('javascript:parent.ran=2', 'in')");
    js("const a = document.createElement('a'); a.href = 'javascript:parent.ran=3'; a.target = "
       "'in'; "
       "document.body.append(a); a.click()");
    rest(200);
    expect("typeof ran", "undefined");
}

/**
 * Script of a frame that has gone to another site reaches nothing there.
 * @return (void)
 */
static void old_realms(void) {
    static const char* const tries[] = {"loc.href",
                                        "doc.cookie",
                                        "doc.title",
                                        "ls.length",
                                        "ev('document.cookie')",
                                        "ev('location.href')",
                                        "ev('localStorage.v')"};
    serve("/v", "text/html\nSet-Cookie: v=secret",
          "<title>secret</title><script>localStorage.v = 'secret'</script>");
    show(TRY "<iframe id=f></iframe><script>const w = f.contentWindow; window.ev = w.eval; "
             "window.loc = w.location; window.doc = w.document; window.ls = w.localStorage; "
             "f.src = '~b~/v'</script>");
    loaded();
    expect("f.contentDocument === null", "true");
    for (size_t i = 0; i < ARRAY_LEN(tries); i++)
        CHECK(!has(js(text("t(() => %s)", tries[i])), "secret"));
}

/**
 * Documents without an address take over the policy of who made them.
 * @return (void)
 */
static void inherited(void) {
    serve("/csp", "text/html\nContent-Security-Policy: script-src 'nonce-a'",
          "<iframe id=a></iframe><iframe srcdoc='<script>top.ran = 1</script>'></iframe><iframe "
          "id=c></iframe><iframe src='javascript:top.ran=3'></iframe><script nonce=a>window.good = "
          "1; a.contentDocument.write('<script>top.ran = 2</scr' + 'ipt>'); "
          "a.contentDocument.close(); c.src = URL.createObjectURL(new Blob(['<script>top.ran = 4"
          "</scr' + 'ipt>'], {type: 'text/html'}))</script>");
    go("~h~/csp");
    rest(200);
    expect("good + typeof ran", "1undefined");
}

/**
 * A policy that allows no connection holds for every way to make one, in workers too.
 * @return (void)
 */
static void connections(void) {
    serve("/pol",
          "text/html\nContent-Security-Policy: connect-src 'none'; form-action 'none'; base-uri "
          "'none'; font-src 'none'; frame-src 'none'; object-src 'none'; media-src 'none'",
          "<base href='~a~/'><link rel=preload as=fetch href='/echo'><iframe src='/echo'></iframe>"
          "<object data='/echo'></object><embed src='/echo'><video src='/echo'></video><style>"
          "@font-face{font-family:q;src:url(/echo)}p{font-family:q}</style><p>text</p><form id=f "
          "action='/echo'></form><a id=a ping='/echo' href='#x'>a</a><script>window.got = []; "
          "fetch('/echo').then(() => got.push('fetch'), () => got.push('no')); "
          "navigator.sendBeacon('/echo', 'x'); new EventSource('/echo'); const s = new "
          "WebSocket('~ws~/ws/echo'); s.onopen = () => got.push('socket'); const w = new Worker("
          "URL.createObjectURL(new Blob([\"fetch('~h~/echo').then(() => postMessage('worker'), () "
          "=> postMessage('no'))\"]))); w.onmessage = e => got.push(e.data); f.submit(); a.click()"
          "</script>");
    go("~h~/pol");
    expect("got.join()", "no,no");
    rest(200);
    expect("got.length + new URL(document.baseURI).host", text("2localhost:~port~"));
    CHECK(!hits("/echo"));
}

/**
 * A sandboxed frame has no cookies, dialogs, windows or downloads, and does not send its page away.
 * @return (void)
 */
static void sandboxed(void) {
    serve("/in", "text/html",
          "<a id=a download=x href='/r?body=file'>x</a><form id=f action='/r' target=_top></form>"
          "<script>const t = f => { try { return '' + f() } catch (e) { return e.name } }; const r "
          "= [t(() => document.cookie), t(() => indexedDB.open('x')), t(() => parent.document), "
          "t(() => confirm('x')), t(() => open('/r'))]; t(() => top.location = '/r'); f.submit(); "
          "a.click(); parent.postMessage(origin + r, '*')</script>");
    show("<script>onmessage = e => window.got = e.origin + e.data</script><iframe sandbox="
         "allow-scripts src='/in'></iframe>");
    expect("got", "nullnullSecurityError,SecurityError,SecurityError,false,null");
    rest(200);
    CHECK(!hits("/r") && count_of(ask("state"), "\n  tab ") == 1);
}

/**
 * Errors of scripts of others say nothing, and a tab forgets its name on the way to another site.
 * @return (void)
 */
static void traces(void) {
    serve("/e.js", "text/javascript", "notThere.x");
    show("<script>onerror = (m, f, l) => { window.err = m + f + l }</script><script "
         "src='~a~/e.js'></script><script>window.name = 'who'; new Worker(URL.createObjectURL(new "
         "Blob([\"try { importScripts('~a~/e.js') } catch (e) { postMessage(e.name) }\"])))"
         ".onmessage = e => window.imp = e.data</script>");
    expect("err", "Script error.0");
    expect("imp", "NetworkError");
    go("~h~/r?body=x");
    expect("name", "who");
    go("~b~/r?body=x");
    expect("name", "");
}

/**
 * A page that was saved to the disk shows what lies beside it, and reads no other file.
 * @return (void)
 */
static void files(void) {
    CHECK(file_write(text("~dir~/own.css"), S("p{color:rgb(1,2,3)}")));
    CHECK(file_write(text("~dir~/own.js"), S("window.own = 1")));
    CHECK(file_write(text("~dir~/own.svg"), S(SVG "</svg>")));
    CHECK(file_write(text("~dir~/own.html"), S("<!doctype html><title>x</title><p>beside")));
    CHECK(file_write(
        text("~dir~/page.html"),
        str_c(TRY
              "<link id=l rel=stylesheet href='own.css'><script src='own.js'></script><iframe "
              "id=f src='file:///etc/hosts'></iframe><img id=i src='own.svg'><object "
              "id=o data='own.html' onload='window.held = 1' onerror='window.held = 0'>"
              "</object><p id=p>x</p><script>window.g = []; "
              "fetch('own.css').catch(e => g.push(e.name)); fetch('own.css', {mode: 'no-cors'})"
              ".then(r => g.push(r.type + r.status)); import('./own.css', {with: {type: 'text'}})"
              ".catch(e => g.push('module'))</script>")));
    go("file://~dir~/page.html");
    expect("own + getComputedStyle(p).color", "1rgb(1, 2, 3)");
    expect("i.naturalWidth", "9");
    expect("held", "1");
    expect("t(() => l.sheet.cssRules)", "SecurityError");
    expect("g.sort().join()", "TypeError,module,opaque0");
    expect("f.contentDocument === null", "true");
}

/**
 * A frame of another site shows no dialog: it would speak in the name of the page around it.
 * @return (void)
 */
static void dialogs(void) {
    serve("/al", "text/html",
          "<script>top.postMessage([prompt('Your password?'), confirm('x')] + '', '*')</script>");
    show("<script>onmessage = e => window.got = e.data</script><iframe src='~b~/al'></iframe>");
    expect("got", ",false");
}

/**
 * A page behind the one that is read does not come to the front with a dialog.
 * @return (void)
 */
static void from_behind(void) {
    show("<script>setInterval(() => { if (document.hidden) window.r = confirm('look') }, 100)"
         "</script>");
    ask("open ~h~/r?body=front");
    rest(1500);
    expect("document.body.innerText", "front");
    command(CMD_TAB_1);
    expect("window.r", "false");
}

/**
 * What a page does not get without the user, and that no other program is started for it.
 * @return (void)
 */
static void without_user(void) {
    show("<input id=i type=file><button id=b>b</button><script>window.r = []; const t = f => { try "
         "{ Promise.resolve(f()).then(x => r.push('' + x), e => r.push(e.name)) } catch (e) { "
         "r.push(e.name) } }; t(() => navigator.clipboard.readText()); t(() => "
         "navigator.clipboard.writeText('x')); t(() => document.execCommand('paste')); t(() => "
         "document.execCommand('copy')); t(() => i.showPicker()); t(() => b.requestFullscreen()); "
         "t(() => i.value = '/etc/passwd'); t(() => open('/r'))</script>");
    expect("r.sort().join()", "InvalidStateError,NotAllowedError,NotAllowedError,NotAllowedError,"
                              "TypeError,false,false,null");
    js("const f = document.createElement('iframe'); f.src = 'facetime:1'; document.body.append(f)");
    rest(100);
    CHECK(!has(ask("state"), "ask "));
}

/**
 * Another program opens after a click alone, the question names the frame that asks, and what
 * leads to a terminal or the settings of the system is never asked about.
 * @return (void)
 */
static void programs(void) {
    serve("/ad", "text/html",
          "<body style='margin:0'><button id=k onclick=\"top.location='zoommtg://ad'\" "
          "style='width:200px;height:90px'>ad</button><script>top.location = 'zoommtg://auto'"
          "</script>");
    show("<iframe id=f width=200 height=90 src='~b~/ad'></iframe><button id=w "
         "onclick=\"window.w = window.open('zoommtg://w')\">w</button><button id=t onclick=\"for "
         "(const s "
         "of ['ssh', 'telnet', 'x-man-page', 'X-Apple.SystemPreferences', 'smb', 'shortcuts']) "
         "location = s + '://x'\">t</button><a id=s href='SSH://x'>s</a><button id=n "
         "onclick=\"location='zoommtg://1'; location='zoommtg://2'\">n</button><script>"
         "location = 'zoommtg://auto'; open('zoommtg://auto')</script>");
    rest(400);
    CHECK(!has(ask("state"), "ask "));
    click("#f");
    answer("outside", "b.localhost wants to open zoommtg://ad", "Cancel");
    click("#w");
    answer("outside", "wants to open zoommtg://w", "Cancel");
    expect("w === null", "true");
    click("#t");
    click("#s");
    rest(300);
    CHECK(!has(ask("state"), "ask "));
    click("#n");
    answer("outside", "wants to open zoommtg://1", "Cancel");
    rest(300);
    CHECK(!has(ask("state"), "ask "));
    expect("document.links.length", "1");
}

/**
 * Hosts of one site stay apart unless both ask for the old way: document.domain alone does nothing,
 * and that one of them asks for it does not open the other.
 * @return (void)
 */
static void domains(void) {
    static const char body[] =
        TRY "<script>window.secret = 7; t(() => document.domain = 'localhost'); const say = () => "
            "parent.postMessage(t(() => parent.secret), '*'); if (parent != self) { say(); "
            "setTimeout(say, 200) } onmessage = e => window.got = e.data</script>";
    serve("/new", "text/html", body);
    serve("/old", "text/html\nOrigin-Agent-Cluster: ?0", body);
    static const char* const both[][2] = {{"new", "new"}, {"new", "old"}, {"old", "new"}};
    for (size_t i = 0; i < ARRAY_LEN(both); i++) {
        go(text("~a~/%s", both[i][0]));
        js(text("const f = document.createElement('iframe'); f.src = '~b~/%s'; "
                "document.body.append(f)",
                both[i][1]));
        expect("window.got", "SecurityError");
        rest(300);
        expect("window.got + t(() => frames[0].secret)", "SecurityErrorSecurityError");
    }
}

/**
 * A policy holds for where a redirect leads to as well, for scripts and pictures of the parser, of
 * script and of style sheets; the report names what was asked for (CSP 3, 2.4.2), and nothing of
 * where that led.
 * @return (void)
 */
static void redirects(void) {
    serve("/evil.js", "text/javascript", "window.ran = 1");
    serve("/p.svg", "image/svg+xml", SVG "</svg>");
    serve("/csp",
          "text/html\nContent-Security-Policy: img-src 'self' ~a~/r; script-src 'unsafe-inline' "
          "~a~/r; style-src 'unsafe-inline' ~a~/r",
          "<script>window.got = []; new ReportingObserver(r => got.push(...r.map(x => "
          "x.body.blockedURL))).observe()</script><img id=i src='~a~/r?status=302&h=Location:"
          "~b~/p.svg?token=secret'><script src='~a~/r?status=302&h=Location:~b~/evil.js'></script>"
          "<link rel=stylesheet href='~a~/r?status=302&h=Location:~b~/p.svg?3'><script>window.k = "
          "new Image(); k.src = '~a~/r?status=302&h=Location:~b~/p.svg?2'</script>");
    go("~h~/csp");
    expect("got.map(x => x.split('?')[0]).join()", text("~a~/r,~a~/r,~a~/r,~a~/r"));
    expect("typeof ran + i.naturalWidth + k.naturalWidth", "undefined00");
}

/**
 * A frame does not take back what its page has taken from it, by any of its own words.
 * @return (void)
 */
static void features(void) {
    serve("/x", "text/plain", "x");
    serve("/in", "text/html\nPermissions-Policy: sync-xhr=*, picture-in-picture=*",
          TRY "<iframe allow='sync-xhr *' src='/deep'></iframe><script>onmessage = e => parent."
              "postMessage(e.data, '*')</script>");
    serve("/deep", "text/html",
          TRY "<script>parent.postMessage(t(() => { const x = new XMLHttpRequest; x.open('GET', "
              "'/x', false); x.send(); return x.responseText }) + document."
              "pictureInPictureEnabled, '*')</script>");
    show(
        "<script>onmessage = e => window.got = e.data</script><iframe src='~b~/in' allow=\"sync-xhr"
        " 'none'; picture-in-picture 'none'\"></iframe>");
    expect("window.got", "NetworkErrorfalse");
    show("<script>onmessage = e => window.got = e.data</script><iframe src='~b~/in'></iframe>");
    expect("window.got", "xtrue");
}

static const Case cases[] = {
    RUN("requests", requests),
    RUN("pictures of others", pictures),
    RUN("pictures of its own", own_pictures),
    RUN("style sheets of others", sheets),
    RUN("windows of others", windows),
    RUN("frames that have gone", old_realms),
    RUN("inherited policy", inherited),
    RUN("policy on connections", connections),
    RUN("sandboxed frame", sandboxed),
    RUN("errors and names", traces),
    RUN("pages on the disk", files),
    RUN("dialogs of frames", dialogs),
    RUN("dialogs from behind", from_behind),
    RUN("without the user", without_user),
    RUN("other programs", programs),
    RUN("hosts of one site", domains),
    RUN("policy and redirects", redirects),
    RUN("features of frames", features),
    PAGE("visited links",
         "<style>a{color:rgb(1,1,1)}a:visited{color:rgb(2,2,2)}</style><a id=v href=''>x</a>",
         "getComputedStyle(v).color + v.matches(':visited')", "rgb(1, 1, 1)false"),
};

SUITE_MAIN("boundary", cases)
