#include "kit/kit.h"
#include "../../src/shell/shell.h"

#define ASK "text/html\nContent-Security-Policy: require-trusted-types-for 'script'"
#define TRY                                                                                        \
    "<script>window.t = f => { try { return '' + f() } catch (e) { return e.name } }</script>"

/**
 * Plain strings are refused wherever they become markup or code, and nothing of them stays.
 * @return (void)
 */
static void refused(void) {
    static const char* const no[] = {
        "d.innerHTML = '<b>1</b>'",
        "d.outerHTML = '<b>1</b>'",
        "d.insertAdjacentHTML('beforeend', '<b>1</b>')",
        "d.setHTMLUnsafe('<b>1</b>')",
        "document.write('<b>1</b>')",
        "document.writeln('<b>', '1</b>')",
        "new DOMParser().parseFromString('<b>1</b>', 'text/html')",
        "Document.parseHTMLUnsafe('<b>1</b>')",
        "document.createRange().createContextualFragment('<b>1</b>')",
        "f.srcdoc = '<b>1</b>'",
        "f.setAttribute('srcdoc', '<b>1</b>')",
        "s.src = '/x.js'",
        "s.setAttribute('SRC', '/x.js')",
        "s.setAttributeNS(null, 'src', '/x.js')",
        "s.text = 'ran = 1'",
        "s.textContent = 'ran = 1'",
        "s.innerText = 'ran = 1'",
        "d.setAttribute('onclick', 'ran = 1')",
        "(a = document.createAttribute('onclick'), a.value = 'ran = 1', d.setAttributeNode(a))",
        "(a = document.createAttribute('src'), a.value = '/x.js', s.attributes.setNamedItem(a))",
        "g.href.baseVal = '/x.js'",
        "g.setAttribute('href', '/x.js')",
        "g.setAttributeNS('http://www.w3.org/1999/xlink', 'xlink:href', '/x.js')",
        "setTimeout('ran = 1')",
        "setInterval('ran = 1')",
        "new Worker('/x.js')",
        "new SharedWorker('/x.js')"};
    serve("/tt", ASK,
          TRY "<div id=d></div><iframe id=f></iframe><button id=k onclick='window.ok = 1'>k"
              "</button><script>var a; window.s = document.createElement('script'); window.g = "
              "document.createElementNS('http://www.w3.org/2000/svg', 'script')</script>");
    go("~h~/tt");
    for (size_t i = 0; i < ARRAY_LEN(no); i++)
        expect(text("t(() => %s)", no[i]), "TypeError");
    expect("t(() => eval('1')) + t(() => new Function('1')) + t(() => (0, eval)('1'))",
           "EvalErrorEvalErrorEvalError");
    expect("t(() => k.setAttribute('onclick', k.getAttribute('onclick')))", "TypeError");
    expect("d.childNodes.length + '|' + d.getAttribute('onclick') + '|' + s.src + s.text + "
           "f.srcdoc + '|' + document.querySelectorAll('b').length",
           "0|null||0");
    js("k.click()");
    expect("window.ok + typeof ran", "1undefined");
}

/**
 * What a policy of the page has made is taken, by the kind of place it is for.
 * @return (void)
 */
static void taken(void) {
    serve("/x.js", "text/javascript", "window.ext = 1");
    serve("/tt", ASK,
          TRY
          "<div id=d></div><script>window.p = trustedTypes.createPolicy('mine', {createHTML: (s,"
          " x) => s.replace(/!/g, x), createScript: s => s, createScriptURL: s => s}); "
          "window.html = p.createHTML('<b>!</b>', 7); d.innerHTML = html; d.after(html + '')"
          "</script>");
    go("~h~/tt");
    expect("d.innerHTML + trustedTypes.isHTML(html) + trustedTypes.isHTML('' + html) + "
           "JSON.stringify({html})",
           "<b>7</b>truefalse{\"html\":\"<b>7</b>\"}");
    expect("t(() => d.innerHTML = p.createScript('1'))", "TypeError");
    expect("t(() => d.innerHTML = {toString: () => '1', __proto__: TrustedHTML.prototype})",
           "TypeError");
    expect("t(() => new TrustedHTML('x'))", "TypeError");
    expect("eval(p.createScript('1 + 1')) + new Function(p.createScript('return 3'))()", "5");
    js("{ const s = document.createElement('script'); s.src = p.createScriptURL('/x.js'); "
       "document.body.append(s) }");
    expect("window.ext", "1");
    js("{ const s = document.createElement('script'); s.text = p.createScript('window.inl = 1'); "
       "document.body.append(s) } setTimeout(p.createScript('window.tim = 1'))");
    expect("window.inl + window.tim", "2");
    expect("t(() => trustedTypes.createPolicy('mine', {}).createHTML('x'))", "TypeError");
}

/**
 * Script text that gets into the page as nodes does not run either, nor what a link carries.
 * @return (void)
 */
static void around(void) {
    serve("/tt", ASK,
          "<a id=a href=\"javascript:window.ran='link'\">a</a><script>const s = "
          "document.createElement('script'); s.append(\"window.ran = 'text'\"); "
          "document.body.append(s); const c = document.createElement('script'); "
          "document.body.append(c); c.append(\"window.ran = 'late'\"); const q = "
          "document.createElementNS('http://www.w3.org/2000/svg', 'script'); q.append(\"window.ran"
          " = 'svg'\"); document.body.append(q); a.click(); location.href = \"javascript:"
          "window.ran='href'\"; document.write</script>");
    go("~h~/tt");
    rest(300);
    expect("typeof ran + document.scripts.length", "undefined3");
    js("const b = document.createElement('b'); b.setAttribute('id', 'z'); a.setAttribute('onclick',"
       " trustedTypes.createPolicy('p', {createScript: s => s}).createScript('0')); window.f = "
       "document.createElement('iframe'); document.body.append(f); window.t = f => { try { return "
       "'' + f() } catch (e) { return e.name } }");
    static const char* const no[] = {"a.attributes.onclick.value = 'ran = 1'",
                                     "a.attributes.onclick.nodeValue = 'ran = 1'",
                                     "a.attributes.onclick.textContent = 'ran = 1'",
                                     "f.contentDocument.body.innerHTML = '<b>1</b>'",
                                     "f.contentWindow.document.write('<b>1</b>')",
                                     "new f.contentWindow.Worker('/x.js')"};
    for (size_t i = 0; i < ARRAY_LEN(no); i++)
        expect(text("t(() => %s)", no[i]), "TypeError");
    expect("t(() => f.contentWindow.eval('1')) + a.getAttribute('onclick')", "EvalError0");
}

/**
 * The default policy of a page is asked about each plain string, told what for, and can refuse.
 * @return (void)
 */
static void by_default(void) {
    serve("/tt", ASK,
          TRY "<div id=d></div><script>window.log = []; trustedTypes.createPolicy('default', "
              "{createHTML: (s, type, sink) => { log.push(type + ':' + sink); return s == 'no' ? "
              "null : s.toUpperCase() }, createScript: (s, type, sink) => { log.push(sink); return "
              "s }})</script>");
    go("~h~/tt");
    js("d.innerHTML = '<i>x</i>'");
    expect("d.innerHTML", "<i>X</i>");
    expect("t(() => d.innerHTML = 'no') + eval('1 + 1') + new Function('a', 'return a')(3)",
           "TypeError23");
    js("const s = document.createElement('script'); s.append('window.ran = 1'); "
       "document.body.append(s)");
    expect("window.ran", "1");
    expect("log.join()", "TrustedHTML:Element innerHTML,TrustedHTML:Element innerHTML,eval,"
                         "Function,HTMLScriptElement text");
    expect("t(() => trustedTypes.createPolicy('default', {}))", "TypeError");
}

/**
 * A policy that only reports lets all pass and tells the page, by event and to observers.
 * @return (void)
 */
static void reported(void) {
    serve("/tt",
          "text/html\nContent-Security-Policy-Report-Only: require-trusted-types-for 'script'; "
          "trusted-types a; report-uri /told; report-to all\nReporting-Endpoints: all=\"/told\"",
          "<div id=d></div><script>window.log = []; document.addEventListener("
          "'securitypolicyviolation', e => log.push([e.effectiveDirective, e.blockedURI, e.sample, "
          "e.disposition].join())); new ReportingObserver(r => window.obs = r.map(x => x.type + "
          "x.body.sample).join(), {buffered: true}).observe(); d.innerHTML = '<b>' + "
          "'x'.repeat(90); trustedTypes.createPolicy('b', {})</script>");
    go("~h~/tt");
    expect("log.join('\\n')",
           "require-trusted-types-for,trusted-types-sink,Element innerHTML|<b>"
           "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,report\ntrusted-types,trusted-types-policy,b,"
           "report");
    expect("obs", "csp-violationElement innerHTML|<b>xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,"
                  "csp-violationb");
    expect("d.textContent.length", "90");
    rest(300);
    CHECK(!hits("/told"));
}

/**
 * A worker is held to the policy of its server, and to that of the page when that made its script.
 * @return (void)
 */
static void workers(void) {
    static const char code[] =
        "const t = f => { try { return '' + f() } catch (e) { return e.name } }; postMessage(["
        "t(() => eval('1')), t(() => setTimeout('1') > 0), t(() => importScripts('/x.js')), t(() "
        "=> eval(trustedTypes.createPolicy('p', {createScript: s => s}).createScript('2')))].join("
        "))";
    serve("/x.js", "text/javascript", "1");
    serve("/w.js", "text/javascript\nContent-Security-Policy: require-trusted-types-for 'script'",
          code);
    serve("/free.js", "text/javascript", code);
    serve("/tt", ASK,
          "<script>window.got = {}; const p = trustedTypes.createPolicy('p', "
          "{createScriptURL: s => s}); for (const u of ['/w.js', '/free.js']) new "
          "Worker(p.createScriptURL(u)).onmessage = e => got[u] = e.data; "
          "fetch('/free.js').then(r => r.text()).then(s => new Worker("
          "p.createScriptURL(URL.createObjectURL(new Blob([s])))).onmessage = e => "
          "got.blob = e.data)</script>");
    go("~h~/tt");
    expect("got['/w.js']", "EvalError,TypeError,TypeError,2");
    expect("got['/free.js']", "1,true,undefined,2");
    expect("got.blob", "EvalError,TypeError,TypeError,2");
    serve("/no", "text/html\nContent-Security-Policy: script-src 'unsafe-inline' blob:",
          "<script>new Worker(URL.createObjectURL(new Blob([\"try { postMessage(eval('1')) } catch "
          "(e) { postMessage(e.name) }\"]))).onmessage = e => window.got = e.data</script>");
    go("~h~/no");
    expect("window.got", "EvalError");
}

/**
 * A module worker is held to its own server too and not to the page, a service worker likewise.
 * @return (void)
 */
static void other_workers(void) {
    static const char code[] =
        "const r = (() => { try { return '' + eval('1') } catch (e) { return "
        "e.name } })(); self.onmessage = e => e.source ? e.source."
        "postMessage(r) : 0; if (self.postMessage) postMessage(r)";
    serve("/w.js", "text/javascript\nContent-Security-Policy: require-trusted-types-for 'script'",
          code);
    serve("/free.js", "text/javascript", code);
    serve("/tt", "text/html\nContent-Security-Policy: script-src 'self' 'unsafe-inline'",
          "<script>window.got = {}; for (const u of ['/w.js', '/free.js']) new Worker(u, {type: "
          "'module'}).onmessage = e => got[u] = e.data</script>");
    go("~h~/tt");
    expect("got['/w.js'] + got['/free.js']", "EvalError1");
    show("<script>navigator.serviceWorker.onmessage = e => window.got = e.data; "
         "navigator.serviceWorker.register('/w.js', {scope: '/none/'}).then(r => (r.installing || "
         "r.active).postMessage(1))</script>");
    expect("window.got", "EvalError");
    js("navigator.serviceWorker.getRegistrations().then(r => r.forEach(x => x.unregister()))");
}

/**
 * A default policy can do anything to the page while it is asked: call itself, take away what is
 * being written to, or leave.
 * @return (void)
 */
static void hostile_policy(void) {
    serve("/tt", ASK,
          TRY "<div id=d><p id=q></p></div><script>window.make = f => trustedTypes.createPolicy("
              "'default', {createHTML: f, createScript: f, createScriptURL: f})</script>");
    go("~h~/tt");
    js("make(s => { d.innerHTML = s; return s })");
    expect("t(() => d.innerHTML = 'x')", "RangeError");
    go("~h~/tt");
    js("window.d2 = d; make(s => { d2.remove(); d2.textContent = ''; return s })");
    expect("t(() => q.outerHTML = '<b></b>')", "<b></b>");
    expect("t(() => { const s = document.createElement('script'); s.append('window.ran = 1'); "
           "d2.append(s); document.body.append(d2) }) + typeof ran + d2.childNodes.length",
           "undefinedundefined0");
    go("~h~/tt");
    js("make(s => { document.open(); document.close(); return s })");
    js("{ const s = document.createElement('script'); s.append('window.ran = 1'); "
       "document.body.append(s) }");
    expect("typeof ran + document.scripts.length", "undefined0");
    go("~h~/tt");
    js("window.f = document.createElement('iframe'); document.body.append(f); f.contentWindow."
       "trustedTypes.createPolicy('default', {createHTML: s => { f.remove(); return s }}); "
       "f.contentDocument.write('<b>1</b>')");
    expect("document.querySelectorAll('iframe').length", "0");
    go("~h~/tt");
    js("window.a = document.createAttribute('onclick'); a.value = 'ran = 1'.padEnd(5000); make(() "
       "=> { a.value = 'ran = 2'; for (let i = 0; i < 99; i++) ('' + i).padEnd(5000); return null "
       "})");
    expect("t(() => d.setAttributeNode(a)) + a.value + d.attributes.length", "TypeErrorran = 21");
    js("window.f = document.createElement('iframe'); document.body.append(f); const x = "
       "f.contentDocument.body; f.contentWindow.trustedTypes.createPolicy('default', {createHTML: "
       "() => { f.remove(); return null }}); window.got = t(() => x.innerHTML = '<b>1</b>')");
    expect("got", "TypeError");
    js("f = document.createElement('iframe'); document.body.append(f); "
       "const go = f.contentDocument.createElement('script'); f.contentWindow.trustedTypes."
       "createPolicy('default', {createScript: s => s}); go.append('const p = parent; "
       "frameElement.remove(); p.location = \"javascript:ran = 3\"'); "
       "f.contentDocument.body.append(go)");
    expect("typeof ran + document.querySelectorAll('iframe').length", "undefined0");
    go("~h~/tt");
    js("make(() => { location = '/free'; throw 1 })");
    serve("/free", "text/html", "left");
    js("t(() => d.innerHTML = 'x')");
    expect("document.body && document.body.textContent", "left");
}

/**
 * The header says which policies a page can make, and how often.
 * @return (void)
 */
static void names(void) {
    serve("/a", "text/html\nContent-Security-Policy: trusted-types a b", TRY);
    serve("/b", "text/html\nContent-Security-Policy: trusted-types a 'allow-duplicates'", TRY);
    serve("/c", "text/html\nContent-Security-Policy: trusted-types 'none'", TRY);
    go("~h~/a");
    js("window.n = x => t(() => trustedTypes.createPolicy(x, {}).name)");
    expect("n('a') + n('a') + n('b') + n('c')", "aTypeErrorbTypeError");
    go("~h~/b");
    js("window.n = x => t(() => trustedTypes.createPolicy(x, {}).name)");
    expect("n('a') + n('a') + n('b')", "aaTypeError");
    go("~h~/c");
    js("window.n = x => t(() => trustedTypes.createPolicy(x, {}).name)");
    expect("n('a') + n(\"'none'\")", "TypeErrorTypeError");
}

/**
 * document.domain does nothing unless the server asks for the old way.
 * @return (void)
 */
static void domains(void) {
    serve("/new", "text/html", "<script>document.domain = document.domain</script>");
    serve("/old", "text/html\nOrigin-Agent-Cluster: ?0",
          "<iframe id=b srcdoc='x'></iframe><script>document.domain = document.domain</script>");
    go("~h~/new");
    expect("originAgentCluster + document.domain", "truelocalhost");
    go("~h~/old");
    expect("originAgentCluster + document.domain", "falselocalhost");
    expect("b.contentWindow.originAgentCluster", "false");
    expect("b.contentDocument.body.textContent", "x");
}

/**
 * A page can keep its frames from asking for their cookies.
 * @return (void)
 */
static void storage_access(void) {
    serve("/in", "text/html",
          "<script>navigator.permissions.query({name: 'storage-access'}).then(p => "
          "document.requestStorageAccess().then(() => 'yes', e => e.name).then(r => "
          "parent.postMessage(p.state + r, '*')))</script>");
    serve("/top", "text/html\nPermissions-Policy: storage-access=()",
          "<script>onmessage = e => window.got = e.data</script><iframe src='~b~/in'></iframe>");
    show("<script>onmessage = e => window.got = e.data</script><iframe src='~b~/in'></iframe>");
    expect("window.got", "promptNotAllowedError");
    go("~h~/top");
    expect("window.got", "deniedNotAllowedError");
    show("<script>onmessage = e => window.got = e.data</script><iframe allow=\"storage-access "
         "'none'\" src='~b~/in'></iframe>");
    expect("window.got", "deniedNotAllowedError");
}

/**
 * Databases and caches share what an origin may keep, and the estimate names both.
 * @return (void)
 */
static void quota(void) {
    show("<script>const size = async () => (await navigator.storage.estimate()).usage; (async () =>"
         " { const a = await size(); const c = await caches.open('c'); await c.put('/k', new "
         "Response('x'.repeat(100000))); const b = await size(); const r = indexedDB.open('d'); "
         "r.onupgradeneeded = () => r.result.createObjectStore('s').put('y'.repeat(200000), 1); "
         "r.onsuccess = async () => window.got = [a, b - a >= 100000, await size() - b >= 200000]"
         ".join() })()</script>");
    expect("window.got", "0,true,true");
}

static const Case cases[] = {
    RUN("strings refused", refused),
    RUN("objects taken", taken),
    RUN("ways around", around),
    RUN("default policy", by_default),
    RUN("reports", reported),
    RUN("names of policies", names),
    RUN("workers", workers),
    RUN("module and service workers", other_workers),
    RUN("hostile default policy", hostile_policy),
    RUN("document.domain", domains),
    RUN("storage access", storage_access),
    RUN("one quota for all", quota),
};

SUITE_MAIN("trusted", cases)
