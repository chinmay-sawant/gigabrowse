#include "web_test.h"

/**
 * Test definitions of custom elements from script.
 * @return (int)
 */
int main(void) {
    wt_run(
        "define: errors",
        "<body><script>const C = () => class extends HTMLElement {}, D = (...a) => { try { "
        "customElements.define(...a); return 'ok'; } catch (e) { return e.name; } }, A = C();\n"
        "eq([D('a-a', 1), D('nodash', C()), D('a-a', A), D('a-a', C()), D('a-b', A), D('a-c', "
        "C(), {extends: 'x-y'}), D('a-c', C(), {extends: 'nope'}), D('a-c', C(), {extends: "
        "'p'})].join(), 'TypeError,SyntaxError,ok,NotSupportedError,NotSupportedError,"
        "NotSupportedError,NotSupportedError,ok', 'checks');\n"
        "const bad = (f, p) => { const c = C(); Object.assign(c, f); Object.assign(c.prototype, "
        "p); return D('b-' + Math.random(), c); }; eq([bad({}, {connectedCallback: 1}), "
        "bad({observedAttributes: 1}, {attributeChangedCallback() {}}), "
        "bad({observedAttributes: 1}), bad({disabledFeatures: 1}), bad({}, "
        "{formResetCallback: 1}), bad({formAssociated: 1}, {formResetCallback: 1})].join(), "
        "'TypeError,TypeError,ok,TypeError,ok,TypeError', 'members');\n"
        "let inner; const n = C(); Object.defineProperty(n, 'observedAttributes', {get() { inner "
        "= D('c-c', C()); throw new RangeError; }}); n.prototype.attributeChangedCallback = () "
        "=> {}; eq(D('c-d', n), 'RangeError', 'a getter that throws'); eq(inner, "
        "'NotSupportedError', 'while defining'); eq(D('c-c', C()), 'ok', 'afterwards'); "
        "done();</script>");
    wt_run("define: order of reading",
           "<body><script>const log = [], P = (o, n) => new Proxy(o, {get(t, k, r) { if (typeof k "
           "== 'string') log.push(n + k); return k == 'prototype' ? P(t[k], '.') : Reflect.get(t, "
           "k, r); }}); function X() {} X.prototype = {attributeChangedCallback() {}}; X."
           "formAssociated = true; customElements.define('x-x', P(X, '')); eq(log.join(' '), "
           "'prototype .connectedCallback .disconnectedCallback .adoptedCallback "
           ".connectedMoveCallback .attributeChangedCallback observedAttributes disabledFeatures "
           "formAssociated .formAssociatedCallback .formDisabledCallback .formResetCallback "
           ".formStateRestoreCallback', 'order'); done();</script>");
    wt_run("define: upgrades",
           "<body><u-a k=1 id=one><u-a id=two></u-a></u-a><p is=u-p id=three></p><p id=four></p>"
           "<script>const log = []; customElements.whenDefined('u-a').then(c => { eq(c, A, "
           "'whenDefined'); done(); }); class A extends HTMLElement { constructor() { super(); "
           "log.push('new ' + this.id); } connectedCallback() { log.push('in ' + this.id); } "
           "attributeChangedCallback(n, o, v) { log.push(n + o + v); } static observedAttributes = "
           "['k']; }\n"
           "class Q extends HTMLParagraphElement { connectedCallback() { log.push('p ' + this.id); "
           "} } customElements.define('u-p', Q, {extends: 'p'}); customElements.define('u-a', A); "
           "eq(log.join(), 'p three,new one,knull1,in one,new two,in two', 'tree order'); ok(three "
           "instanceof Q, 'is'); ok(!(four instanceof Q), 'no is');</script>");
    wt_run("reactions inside of reactions",
           "<body><script>const log = []; class R extends HTMLElement { static observedAttributes "
           "= ['a', 'b']; attributeChangedCallback(n, o, v) { log.push('<' + n + v); if (n == 'a' "
           "&& v < 3) { this.busy = 1; this.setAttribute('b', v); this.setAttribute('a', +v + 1); "
           "this.busy = 0; } else if (!this.busy) log.push('late'); log.push(n + v + '>'); } } "
           "customElements.define('r-r', R); const r = document.createElement('r-r'); "
           "r.setAttribute('a', 1); eq(log.join(' '), '<a1 <b1 b1> <a2 <b2 b2> <a3 a3> a2> a1>', "
           "'at once'); done();</script>");
    wt_run("reactions: an attribute that reflects its property",
           "<body><p-p e></p-p><script>let n = 0; class P extends HTMLElement { static "
           "observedAttributes = ['e']; attributeChangedCallback() { if (this.own || ++n > 9) "
           "return; this.own = true; this.setAttribute('e', ''); this.own = false; } } "
           "customElements.define('p-p', P); eq(n, 1, 'once'); done();</script>");
    wt_run("reactions: a call inside a callback runs its own before it returns",
           "<body><script>const log = []; class R extends HTMLElement { static observedAttributes "
           "= ['v', 'w']; attributeChangedCallback(n, o, v) { log.push(n + v); if (this.quiet) "
           "return; if (n == 'v' && v < 3) { this.quiet = true; this.setAttribute('v', +v + 1); "
           "this.quiet = false; log.push('back'); } } connectedCallback() { log.push('in'); "
           "this.remove(); log.push('removed'); } disconnectedCallback() { log.push('out'); } }\n"
           "customElements.define('r-r', R); const e = document.createElement('r-r'); "
           "e.setAttribute('v', 1); eq(log.splice(0).join(), 'v1,v2,back', 'attribute'); "
           "document.body.append(e); eq(log.splice(0).join(), 'in,out,removed', 'removal'); "
           "class S extends HTMLElement { static observedAttributes = ['k']; "
           "attributeChangedCallback(n, o, v) { log.push(this.id + v); if (this.id == 'a') { "
           "b.setAttribute('k', 9); log.push('set'); } } } customElements.define('s-s', S);\n"
           "const box = document.body.appendChild(document.createElement('div')); box.innerHTML = "
           "'<s-s id=a></s-s><s-s id=b></s-s>'; const [a, b] = box.children; "
           "a.toggleAttribute('k'); eq(log.splice(0).join(), 'a,b9,set', 'another element'); "
           "done();</script>");
    TEST_DONE();
}
