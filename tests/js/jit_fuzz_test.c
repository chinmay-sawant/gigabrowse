#include "../shrink.h"
#include "jit_answer.h"

static u64 rs;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return (u32)((rs >> 20) % n);
}

typedef struct Gen {
    Buf b;
    u32 depth, loops;
    u32 self;
    bool numbers;
    const char* waits;
} Gen;

enum { NVARS = 6, NFUNCTIONS = 4, NUMBER_ATOMS = 9 };

static const char* const exprs[] = {
    "($ + $)",
    "($ - $)",
    "($ * $)",
    "($ / $)",
    "($ \\ $)",
    "($ | $)",
    "($ & $)",
    "($ ^ $)",
    "(($ + $ + $) | 0)",
    "(($ * 3 - %) & 255)",
    "($ << 3)",
    "($ >> 1)",
    "($ >>> 1)",
    "($ >>> $)",
    "($ < $)",
    "($ <= $)",
    "($ > $)",
    "($ >= $)",
    "($ == $)",
    "($ != $)",
    "($ === $)",
    "($ !== $)",
    "($ === 'x')",
    "($ ? $ : $)",
    "($ && $)",
    "($ || $)",
    "(% ?\?= $)",
    "(- $)",
    "(+ $)",
    "(!$)",
    "(~$)",
    "(typeof $)",
    "(%++)",
    "(--%)",
    "(% += $)",
    "(% = $)",
    "Math.floor($)",
    "Math.sqrt($)",
    "Math.abs($)",
    "Math.max($, $)",
    "Math.min($, $)",
    "Math.imul($, $)",
    "Math.trunc($)",
    "String($)",
    "Number($)",
    "Array.isArray($)",
    "`<${$}|${$}>`",
    "[$, $, $]",
    "[$, , $]",
    "[...A, $]",
    "({x: $, y: $})",
    "({x: $, [$]: $, ...O})",
    "({x: $, m() { return this.x + 1; }})",
    "O.x",
    "O.y",
    "O[$]",
    "O?.x?.y",
    "%?.x",
    "%?.length",
    "A[$ & 7]",
    "A[$]",
    "A.length",
    "F64[$ & 7]",
    "U8[$ & 7]",
    "I32[$]",
    "S.charCodeAt($ & 15)",
    "S[$ & 15]",
    "S.length",
    "S.slice($ & 3, 9)",
    "(% instanceof P)",
    "('x' in O)",
    "new P($, $)",
    "new Q($)",
    "new P($, $).sum($)",
    "new Q($).sum($)",
    "Q.make($).v",
    "((p, q = $) => p + q)($)",
    "(() => %)()",
    "A.map(v => v + 1)",
    "A.reduce((p, v) => p + v, $)",
    "A.indexOf($)",
    "M.get($)",
    "M.has($)",
    "Object.keys(O)",
    "sum($, $, $)",
    "sum(...A)",
    "[...gen(3)].length",
    "(1n + BigInt($ | 0))",
    "new R($).y",
    "new R($).z[0]",
    "S.charCodeAt($)",
    "Math.floor(%)",
    "({get x() { A.length = 1; return $; }}).x",
    "(({valueOf() { O.x = %; delete O.y; return $; }}) \\ $)",
    "A.slice().sort((p, q) => { A.length = 2; return p < q ? $ : -1; }).length",
    "[1, 2, 3].map(v => { A[v] = %; return v + $; })[1]",
    "new Proxy(O, {get(t, k) { A.push(1); return $; }}).x",
    "[...new Set([$, $, $])].length",
    "arguments.length",
    "arguments[$ & 3]",
    "(($) ** ($ & 7))",
    "F32[$ & 7]",
    "I16[$ & 7]",
    "C8[$ & 7]",
    "U32[$ & 7]",
    "B64[$ & 3]",
    "RV[$ & 15]",
    "RV.length",
    "F16[$]",
    "new W($).k7",
    "new W($)",
    "Object.keys(new W($)).length",
    "wi(O, $)",
    "ev($)",
    "typeof this",
    "sum.call($, $, $)",
    "sum.apply(null, [$, $])",
    "P.prototype.sum.call(%, $)",
    "[3, 1, 2].sort((p, q) => p - q)[$ & 3]",
    "S.split(' ').join($)",
    "S.at(- $)",
    "(S < $)",
    "(% === undefined ? $ : %)",
    "(% !== null && $)",
    "(% == null ? $ : 1)",
    "`${%}`.length",
    "(c => { c += $; return () => c++; })($)()",
    "(0, O.toString)",
    "Reflect.construct(P, [$, $], Q).q",
    "JSON.stringify([%, $])",
    "(void $)",
    "(K = $)",
    "K",
    "(delete O[$])",
    "(% in O)",
    "[...S].length",
    "Array.from(U8, v => v + $)[2]",
    "Math.max(...A)",
    "Math.min($)",
    "Math.max()",
    "(% -= $)",
    "(% *= $)",
    "(% <<= 1)",
    "(% >>>= $)",
    "(% &&= $)",
    "O.x++",
    "--O.x",
    "A[$ & 3]++",
    "(A[$ & 7] += $)",
    "(O.x ?\?= $)",
    "der($, $).c",
    "der($, $)",
    "bump(der($, $))",
    "bump(new P($, $))",
    "bump(Object.preventExtensions(der($, $)))",
    "bump(Object.freeze(der($, $)))",
    "bump(O)",
    "bump(few($))",
    "late(few($))",
    "late(der($, $))",
    "late(new P($, $))",
    "put(few($), $)",
    "put(der($, $), $)",
    "RF[$ & 7]",
    "part($ & 7)",
    "(RF[$ & 7] = $)",
    "rd($)",
    "rd(new P($, $))",
    "rd(der($, $))",
    "wr($)",
    "wr(new P($, $))",
    "bump(A)",
    "lim($, $, $)",
    "inc($)",
    "two($)",
    "far($, $)",
    "at(A, $ & 3)",
    "at(U8, $ & 7)",
    "at(F64, $ & 7)",
    "twofold($)",
    "AC.up()",
    "AC.both($)",
    "AC.scale($)",
    "AC.get()",
    "AC.peek().n",
    "CC.up()",
    "CC.mix($)",
    "CC.put($)",
    "cell($).up()",
    "pair($, $).p",
    "pair($, $)",
    "pick[$ & 1]($)",
    "loose.call($)",
    "two(%, $)",
    "lim($)",
    "store(O, 'x', $)",
    "keep($)",
    "S.charAt($)",
    "('<' + $ + $)",
    "($ + ':' + $ + $)",
    "`${$}${$}`",
    "`${S}${$}-${S}${%}`",
    "(S + '\\u4e2d' + $ + S)",
    "(S[$ & 7] >= 'l')",
    "('o' < % ? $ : $)",
    "(% === 'x' ? $ : $)",
    "({...O, x: $})",
    "({...O, y: $, ...new P($, $)})",
    "({...A, z: $})",
    "((({x, ...u}) => u)(O))",
    "S[$ & 3]",
    "chars[$ & 3]($, $)",
    "chars[$ & 3](S, 1)",
    "chars[$ & 3](S + %, $)",
};

static const char* const stmts[] = {
    "% = $;",
    "% = $;",
    "for (let @ = 0; @ < 90; @++) { % = lim(inc(@), 3, @ == 70 ? $ : 50); AC.up(); CC.mix(1); }",
    "for (let @ = 0; @ < 90; @++) { % = AC.both(@ == 60 ? $ : @); % = keep(%) + two(@); }",
    "for (let @ = 0; @ < 90; @++) { const u = cell(@ == 80 ? $ : @); u.up(); % = u.mix(1); }",
    "for (let @ = 0; @ < 90; @++) store(@ == 55 ? O : A, @ & 3, pair(@, $).q);",
    "AC = new Acc($);",
    "AC.get = () => $;",
    "AC = {n: $, __proto__: Acc.prototype};",
    "CC = cell($);",
    "CC.up = v => $;",
    "for (let @ = 0; @ < 30; @++) % = bump(der(@, $));",
    "for (let @ = 0; @ < 30; @++) % = put(few(@), $) + late(der(@, $));",
    "P.prototype.late = $; % = late(der($, 1)) + put(der($, 1), 2);",
    "tiny[$ & 3].prototype.late = $; for (let @ = 0; @ < 4; @++) add(show(late(few(@))));",
    "delete P.prototype.late; % = late(der($, 1));",
    "trap(); % = put(der($, 1), $) + late(der($, 1));",
    "RB.resize($ & 15); % = part($ & 7);",
    "% += $;",
    "%++;",
    "{ let @ = $; % = @; }",
    "if ($) #",
    "if ($) # else #",
    "for (let @ = 0; @ < 9; @++) { % += @; # }",
    "for (let @ = 9; @ > 0; @--) { if (@ == 4) continue; # }",
    "for (const @ of A) { % = @; # }",
    "for (const @ of $ instanceof Array ? A : S) #",
    "for (const @ in O) { % = @; # }",
    "{ let @ = 0; while (@++ < 7) { if ($ === @) break; # } }",
    "try # catch (@) { % = @.message; }",
    "try # finally { %++; }",
    "try { throw $; } catch (@) { % = @; }",
    "switch ($ & 3) { case 0: % = $; case 1: %++; break; case 2: # break; default: % = 1; }",
    "switch ($) { case 1: % = $; break; case 'x': #  }",
    "O.x = $;",
    "O.y = $;",
    "O['k' + ($ & 3)] = $;",
    "delete O.k1;",
    "A[$ & 7] = $;",
    "A[A.length & 15] = $;",
    "if (A.length > 12) A.length = 3; else A.push($);",
    "if (A.length) % = A.pop();",
    "F64[$ & 7] = $;",
    "U8[$ & 7] = $;",
    "I32[$ & 7] = $;",
    "M.set($, $);",
    "{ const [@, u = $] = A; % = @; % = u; }",
    "{ const {x: @, ...u} = O; % = @; % = u.y; }",
    "[%, %] = [%, %];",
    "{ const @ = new Q($); @.v = $; @.x++; % = @.sum($); }",
    "{ const @ = v => { % = v; return % + $; }; % = @($); }",
    "if ($ == null) return $;",
    "S = 'x' + $ + S.slice(0, 20);",
    "G = $;",
    "try { return $; } finally { % = 1; }",
    "@: for (const p of A) { for (const q in O) { if ($) continue @; % = q; } }",
    "F32[$ & 7] = $;",
    "I16[$ & 7] = $;",
    "C8[$ & 7] = $;",
    "U32[$ & 7] = $;",
    "RV[$ & 15] = $;",
    "RB.resize($ & 15);",
    "if ($) RB = new ArrayBuffer(8, {maxByteLength: 16}), RV = new Uint8Array(RB);",
    "if ($ === 1) RB.transfer();",
    "Object.freeze(O);",
    "Object.freeze(A);",
    "A.length = $ & 15;",
    "A[$ & 63] = $;",
    "A = [$, $, $];",
    "A = Array($ & 7);",
    "O = {y: $, x: $};",
    "O = {x: $, get y() { return $; }, set y(v) { this.x = v; }};",
    "O = Object.create({x: $, y: 2});",
    "try { Object.setPrototypeOf(O, $); } catch {}",
    "{ const l = []; for (let @ = 0; @ < 4; @++) l.push(() => (@ += 1)); % = l[2]() + l[$ & 3](); "
    "}",
    "{ let @ = $; const g = () => @++; g(); % = g() + @; }",
    "{ let @ = 0, u = 1; do { u = (u * 31 + @) | 0; if (u \\ 7 == 0) continue; # } while (++@ < "
    "12); % = u; }",
    "{ let u = $; for (let @ = 0; @ < 200; @++) u = (u ^ (u << 1) ^ @) >>> 0; % = u; }",
    "{ let u = 0.5; for (let @ = 1; @ < 60; @++) u += @ / 3 - (@ \\ 5) * u * 0.01; % = u; }",
    "{ let u = ''; for (let @ = 0; @ < 9; @++) u += S.charCodeAt(@) + '-'; % = u.length; }",
    "for (let @ = 0; @ < A.length; @++) { A[@] = $; if (@ > 20) break; }",
    "for (let @ = 0; @ < 8; @++) F64[@] = U8[@] * $ + I32[@];",
    "for (const [@, u] of [[$, $], [1, $]]) { % = @; % = u; }",
    "for (const {x: @ = $} of [O, new P($, 1), {}]) % = @;",
    "for (const @ of gen($ & 7)) { if (@ == 3) break; # }",
    "try { try # finally { if ($) throw $; } } catch (@) { % = @; }",
    "@: { try { if ($) break @; % = $; } finally { %++; } }",
    "switch (typeof %) { case 'number': % = $; break; case 'string': # default: %--; }",
    "for (let @ = 0; @ < 30; @++) { const c = S[@]; if (c > 'e' && c <= 'o') % = @; else if (c === "
    "'w' || c !== c) % += c; }",
    "{ const l = []; for (let @ = 0, u = $; @ < 60; @++) { l.push(() => (u += @) + @); u = @; } % "
    "= "
    "l[3]() + l[$ & 31](); }",
    "{ const l = [$]; for (let @ = 0; @ < 70; @++) { l.push(@ == 50 ? $ : @); if (@ & 1) l.pop(); "
    "} % = l.length; }",
    "for (let @ = 0; @ < 30; @++) (@ == 20 ? $ instanceof Array ? A.slice() : [1] : [2]).push(@, "
    "%);",
    "{ Array.prototype[3] = %; const l = []; for (let @ = 0; @ < 5; @++) l.push(@); delete "
    "Array.prototype[3]; % = l.length; }",
    "{ let u = {}; for (let @ = 0; @ < 9; @++) u = {...u, ['k' + (@ & 3)]: $, x: @}; % = "
    "Object.keys(u).join(); }",
    "{ let u = ''; for (let @ = 0; @ < 20; @++) u = `${u}${@}` + '<' + % + '>' + @; % = u.length; "
    "S = u.slice(-20); }",
    "{ const u = S; let v = 0; for (let @ = 0; @ < u.length; @++) v = (v * 31 + u.charCodeAt(@)) | "
    "0; % = v; }",
    "{ let u = `${$}-` + S + $, v = %; for (let @ = 0; @ < u.length; @++) v = ((v << 5) - v + "
    "u.charCodeAt(@)) | 0; % = v; }",
    "for (let @ = 0; @ < 20; @++) { % = S.charCodeAt(@); if (S[@] === 'o') % += S.charAt(@ + 1); }",
    "for (let @ = 0; @ < 40; @++) % = (% * 31 + (@ == 33 ? S : 'abc').charCodeAt(@ & 7)) & 65535;",
    "{ let u = 7; for (let @ = 0; @ < 50; @++) u = (u * 1023 + F64[@ & 7] + A[@ & 3]) | 0; % = u; "
    "}",
    "{ let u = 7; for (let @ = 0; @ < 50; @++) u = (u * -77 - U8[@ & 7] + (@ == 40 ? $ : 3)) | 0; "
    "% = u; }",
    "{ const u = S; String.prototype.charAt = @ => $; for (let @ = 0; @ < 4; @++) % = u.charAt(@); "
    "String.prototype.charAt = charAt; }",

    "{ let u = 0; for (let @ = 0; @ < A.length + 3; @++) { u = (u * 7 + (A[@] === undefined ? 1 : "
    "2)) | 0; if (@ == 5) A = [1, 2, 3, 4, 5, 6, 7]; } % = u; }",
    "{ const v = RV; let u = 0; for (let @ = -2; @ < 18; @++) { v[@] = @ * 3; u = (u * 5 + (v[@] | "
    "0)) | 0; } % = u; }",
    "{ const v = RV; let u = 0; for (let n = 0; n < 6; n++) { RB.resizable && !RB.detached && "
    "RB.resize([16, 3, 0, 9, 16, 1][n]); for (let @ = 0; @ < 16; @++) u = (u * 3 + (v[@] === "
    "undefined ? 7 : v[@])) | 0; } % = u; }",
    "{ const v = [F64, U8, I32, RV][$ & 3]; let u = 0; if (v) for (let @ = 0; @ < 24; @ += 1 + (% "
    "& 1)) u += v[Math.imul(@, 0x20000001)] === undefined ? 1 : 0; % = u; }",
    "{ const l = []; for (let @ = 0; @ < 80; @++) l.push(@ * .5); let u = 0; for (let n = 0; n < "
    "3; n++) { for (let @ = 0; @ < l.length; @++) u += l[@]; l.length = [40, 0, 9][n]; l[n * 50] = "
    "$; } % = typeof u; }",
    "{ let u = S, v = 0; for (let @ = 0; @ < 40; @++) { v = (v * 31 + (u.charCodeAt(@) || 5)) | 0; "
    "if (@ == 20) u = $ + 'abc'; } % = v; }",
    "{ const o = {l: [1, 2, 3, 4], n: 0}; for (let @ = 0; @ < 30; @++) { o.n += o.l[@ & 3]; if (@ "
    "== 12) o.l = [$]; } % = String(o.n).length; }",
    "for (let @ = 2147483640, n = 0; n < 12; n++, @++) % = U8[@] === undefined ? @ : 0;",
    "for (let @ = 0; @ < 90; @++) { const u = pair(@ == 60 ? $ : @, %); % = u.p; % += u.q; }",
    "for (let @ = 0; @ < 90; @++) { const u = cell(@); u.up(); u.put(@ == 70 ? $ : 3); % = u.up() "
    "+ "
    "u.mix(@); if (@ == 80) K = u.get; }",
    "for (let @ = 0; @ < 90; @++) { const u = {x: %, y: {z: @}}; u.x = @ == 50 ? $ : u.y.z; u.y.z "
    "= "
    "u.x; % = u.y.z; if (@ == 85) O = u; }",
    "for (let @ = 0; @ < 90; @++) { const u = {x: @, y: %}, v = w => u.x + w; % = v(@ == 65 ? $ : "
    "2); O.x = u.y; % = v(1); }",
    "for (let @ = 0; @ < 90; @++) { % = both(pair(@, @ == 75 ? $ : %)); % = swap(pair(%, @)).q; }",
    "for (let @ = 0; @ < 90; @++) { const u = {x: %}; % = @ == 40 ? $ : u.toString === %; % = u.y; "
    "}",
    "{ const u = {x: %}, v = {u, y: $}; % = v.u.x; % = v.y; v.u.x = %; % = v.u.x; }",
    "try { for (let @ = 0; @ < 90; @++) { const u = cell(@), v = pair(%, @ == 77 ? $ : @); % = "
    "u.mix(v.q); if (@ == 88) throw v; } } catch (@) { % = @; }",
    "for (let @ = 0; @ < 90; @++) { let u; % = [%, (u = {x: @, y: %}).x, u.x + (@ == 70 ? $ : 1), "
    "[u.y], u.x * %]; if (@ == 71) A = %; % = %.length; }",
    "{ const g = (i, v) => { let u; return [(u = pair(i, v)).p, u.p + v, u.q - i, u.p]; }; for "
    "(let "
    "@ = 0; @ < 90; @++) % = g(@, 2); % = g(3, $).join(); % = g($, %).length; }",
    "{ const g = (i, v) => { let u; return {x: (u = cell(i)).up(), y: [u.up(), u.get() * v], z: "
    "u.get()}; }; for (let @ = 0; @ < 90; @++) % = g(@, 2).z; % = JSON.stringify(g(3, $)); }",
    "{ const o = {a: $, b: 1}; const q = {o, a: 2}; o.a = q.a; q.a = $; % = o.a + q.o.b; }",
    "{ const o = {a: 1, b: $}; const t = o.a; o.a = o.b; o.b = t; % = o.a; % = `${o.b}${%}`; }",
    "{ const o = {a: $}; o.self = o; const w = o.self.self; w.a = 5; % = o.a; if ($) % = w; }",
    "for (let @ = 0; @ < 40; @++) { let n = @; const c = {up: () => ++n, get: () => n}; c.up(); % "
    "= "
    "c.get(); if (@ == 30) M.set('c', c); }",
    "for (let @ = 0; @ < 40; @++) { const p = pair(@, $), q = pair(p.q, p.p); % = q.p; if (@ == "
    "25) "
    "O = p; }",
    "{ const f = v => { const o = {v, w: v}; o.v += 1; return @ == 9 ? o : o.v + o.w; }; let @ = "
    "0; "
    "for (; @ < 20; @++) % = f(@); }",
    "for (let @ = 0; @ < 30; @++) { const g = () => late1; if (@ == 20) try { g(); } catch (x) { % "
    "= "
    "x.name; } let late1 = @; % = g(); }",
    "for (let @ = 0; @ < 30; @++) { const o = {a: @, b: {c: @ == 22 ? $ : 1}}; O.x = o.b.c; % = "
    "o.a "
    "+ o.b.c; }",
    "for (let @ = 0; @ < 30; @++) { const o = {a: 1}; % = o.zz; % = 'a' in o; % = o.toString === "
    "Object.prototype.toString; }",
    "for (let @ = 0; @ < 30; @++) { const o = {n: %, m() { return this.n; }}; % = o.m(); % = (@ == "
    "17 "
    "? {n: $, m: o.m} : o).m(); }",
    "for (let @ = 0; @ < 30; @++) { const o = {a: @, get b() { return this.a; }}; o.a = $; % = "
    "o.b; "
    "}",
    "throw $;",
    "{ class T { static x = %; static { % = this.x; } get y() { return $; } } % = new T().y; }",
    "{ function g(n) { return n > 0 ? g(n - 1) + 1 : $; } % = g(9); }",

    "{ let p0 = % * 1.5, p1 = p0 + 1, p2 = % - 0.5, p3 = p2 * p0, q0 = % | 0, q1 = q0 + 1, q2 = q1 "
    "^ 5, q3 = q2 & 77, q4 = q3 - 1, q5 = q4 * 2, q6 = q5 + q0, q7 = q6 | 1, q8 = q7 + 3, q9 = q8 "
    "- q1, @ = q0 < q1; const u = p0 >= p2, v = q3 === q4, w = !q5, x = % == 1; % = p0 + p1 + p2 "
    "+ p3; % = q0 + q1 + q2 + q3 + q4 + q5 + q6 + q7 + q8 + q9; % = `${@}${u}${v}${w}${x}`; }",
};

static const char* const atoms[] = {
    "0",     "1",  "2",    "-1",       "7",          "255",         "1.5",        "-0.5",
    "0.1",   "-0", "NaN",  "Infinity", "2147483647", "-2147483648", "4294967296", "1e21",
    "'x'",   "''", "'12'", "'abc'",    "'\\u1234'",  "null",        "undefined",  "true",
    "false", "A",  "O",    "S",        "10n",
};

static const char* const number_exprs[] = {
    "($ + $)",
    "($ + $)",
    "($ - $)",
    "($ * $)",
    "($ / $)",
    "($ \\ $)",
    "($ | $)",
    "($ & 255)",
    "($ ^ $)",
    "($ << 3)",
    "($ >> 1)",
    "($ >>> 1)",
    "($ >>> $)",
    "(($ + $ + $) | 0)",
    "(($ * 3 - $) & 1023)",
    "(- $)",
    "(~$)",
    "(+$)",
    "(%++)",
    "(--%)",
    "(% += $)",
    "($ < $ ? $ : $)",
    "($ === $ ? $ : $)",
    "($ >= $ && $)",
    "(!$ | 0)",
    "Math.floor($)",
    "Math.ceil($)",
    "Math.trunc($)",
    "Math.sqrt($)",
    "Math.abs($)",
    "Math.max($, $)",
    "Math.min($, $)",
    "Math.imul($, $)",
    "F64[$ & 7]",
    "U8[$ & 7]",
    "I32[$ & 7]",
    "F32[$ & 7]",
    "I16[$ & 7]",
    "U32[$ & 7]",
    "RV[$ & 7]",
    "($ \\ 7)",
    "($ \\ 8)",
    "($ * 0.5)",
    "($ * 5)",
    "($ - 1)",
    "((% * 31 + $) | 0)",
    "((% * 31 + S.charCodeAt($ & 7)) | 0)",
    "(((% << 5) - % + S.charCodeAt($ & 15)) | 0)",
    "((% * -9 - F64[$ & 7] + $) & 65535)",
    "((% * 77 + O.x + A[$ & 3]) ^ $)",
    "(($ * $) >>> 0)",
    "((% + $) & 65535)",
    "(% >>> 0)",
    "($ != 0)",
    "((% / 3) | 0)",
    "~~$",
    "A[$ & 3]",
    "A.length",
    "O.x",
    "S.charCodeAt($ & 7)",
    "new P($, $).a",
    "((p, q = $) => p + q)($)",
    "lim($, $, $)",
    "inc($)",
    "two($)",
    "far($, $)",
    "at(A, $ & 3)",
    "at(U8, $ & 7)",
    "at(F64, $ & 7)",
    "twofold($)",
    "AC.up()",
    "AC.both($)",
    "AC.scale($)",
    "AC.get()",
    "AC.peek().n",
    "CC.up()",
    "CC.mix($)",
    "CC.put($)",
    "cell($).up()",
    "pair($, $).p",
};

static const char* const number_stmts[] = {
    "% = $;",
    "% = $;",
    "% += $;",
    "% -= $;",
    "{ let @ = $; % = @ + $; }",
    "if ($ < $) #",
    "if ($ === $) # else #",
    "for (let @ = 0; @ < 30; @++) { % += @; # }",
    "for (let @ = 30; @ > 0; @ -= 3) { % = $; # }",
    "{ let @ = 0; while (@++ < 20) { if ($ > $) break; # } }",
    "F64[$ & 7] = $;",
    "U8[$ & 7] = $;",
    "I32[$ & 7] = $;",
    "F32[$ & 7] = $;",
    "U32[$ & 7] = $;",
    "C8[$ & 7] = $;",
    "RV[$ & 7] = $;",
    "F64[$ & 7] += $;",
    "U8[$ & 7] ^= $;",
    "{ let u = %; for (let @ = 0; @ < 150; @++) { u = (u + @ * $) & 65535; % += u * 0.25; } }",
    "for (let @ = 0, u = 1.5; @ < 40; @++, u *= 1.01) { if (u > $) % += u; else %--; }",
    "for (let @ = 0; @ < 9; @++) for (let q = 0; q < 9; q++) % += @ * q \\ 5;",
    "A[$ & 3] = $;",
    "O.x = $;",
    "if (% > 1e6 || % < -1e6 || % !== %) % = 1;",
    "try { % = $; if ($ == 3) throw $; } catch (@) { % = @; }",
    "[%, %] = [%, %];",
    "for (let @ = 0; @ < 90; @++) { % = lim(inc(@), 3, $) + AC.up(); CC.mix(@); }",
    "for (let @ = 0; @ < 90; @++) % += two(at(F64, @ & 7)) + twofold(@) + far(@, 5);",
    "for (let @ = 0; @ < 90; @++) { const u = cell(@); u.up(); % += u.mix(1); AC.set(@); }",
    "for (let @ = 0; @ < 90; @++) { const u = pair(@, %), v = pair(u.q, u.p); % = u.p - v.p; % = "
    "both(v) * 0.5; }",
    "for (let @ = 0; @ < 90; @++) { const u = cell(@), v = {x: $}; v.x += u.up(); % = u.put(v.x); "
    "% "
    "= u.get() + v.x; }",
    "for (let @ = 0; @ < 90; @++) { store(U8, @ & 7, @); % = pair(@, %).p + AC.scale(@); }",
};

static void put_expr(Gen* g);
static void put_block(Gen* g);

/**
 * Write a template, replacing its marks.
 * @param g (Gen*)
 * @param t (const char*)
 * @return (void)
 */
static void put_template(Gen* g, const char* t) {
    u32 loop = g->loops;
    for (; *t; t++) {
        if (*t == '$' && t[1] != '{')
            put_expr(g);
        else if (*t == '#')
            put_block(g);
        else if (*t == '%')
            buf_putc(&g->b, (char)('a' + rnd(NVARS)));
        else if (*t == '\\')
            buf_putc(&g->b, '%');
        else if (*t == '@')
            buf_printf(&g->b, "i%u", loop);
        else
            buf_putc(&g->b, *t);
    }
}

/**
 * Write an expression: an atom, a variable, or an operation on others.
 * @param g (Gen*)
 * @return (void)
 */
static void put_expr(Gen* g) {
    if (g->depth > 3 || rnd(5) < 2) {
        if (rnd(3))
            buf_putc(&g->b, (char)('a' + rnd(NVARS)));
        else
            buf_puts(&g->b, str_c(atoms[rnd(g->numbers ? NUMBER_ATOMS : ARRAY_LEN(atoms))]));
        return;
    }
    g->depth++;
    if (g->self + 1 < NFUNCTIONS && !rnd(12)) {
        u32 callee = g->self + 1 + rnd(NFUNCTIONS - g->self - 1);
        buf_printf(&g->b, "f%u(", callee);
        put_expr(g);
        buf_puts(&g->b, S(", "));
        put_expr(g);
        buf_putc(&g->b, ')');
    } else if (g->self < NFUNCTIONS && !rnd(24))
        put_template(g, rnd(2) ? "run(Y($, $), $)" : "(Z($, $).then(told, told), 1)");
    else
        put_template(g, g->numbers && rnd(40) ? number_exprs[rnd(ARRAY_LEN(number_exprs))]
                                              : exprs[rnd(ARRAY_LEN(exprs))]);
    g->depth--;
}

/**
 * Choose a statement.
 * @param g (const Gen*)
 * @return (const char*)
 */
static const char* any_stmt(const Gen* g) {
    static const char* const yields[] = {
        "% = yield $;",
        "yield* gen(3);",
        "try { yield $; } finally { %++; }",
        "for (const @ of A) { % = @; yield %; }",
        "for (let @ = 0; @ < 3; @++) { % = yield @; # }",
    };
    static const char* const awaits[] = {
        "% = await $;",
        "try { await Promise.reject($); } catch (@) { % = @; }",
        "for await (const @ of [$, Promise.resolve($)]) { % = @; }",
        "for (let @ = 0; @ < 3; @++) { % = await @; # }",
        "% = (await Promise.all([$, $])).length;",
    };
    if (g->waits && !rnd(3))
        return *g->waits == 'y' ? yields[rnd(ARRAY_LEN(yields))] : awaits[rnd(ARRAY_LEN(awaits))];
    return g->numbers && rnd(40) ? number_stmts[rnd(ARRAY_LEN(number_stmts))]
                                 : stmts[rnd(ARRAY_LEN(stmts))];
}

/**
 * Write a block of statements.
 * @param g (Gen*)
 * @return (void)
 */
static void put_block(Gen* g) {
    buf_puts(&g->b, S("{ "));
    g->loops++;
    for (u32 n = g->loops > 3 ? 1 : 1 + rnd(3); n; n--) {
        const char* t = any_stmt(g);
        put_template(g, g->loops > 3 && strchr(t, '#') ? "% = $;" : t);
        buf_putc(&g->b, ' ');
    }
    buf_puts(&g->b, S("tick(); "));
    g->loops--;
    buf_puts(&g->b, S("}"));
}

static const char world[] = PRELUDE
    "let ticks = 0, G = 1, K = 0, A, O, S, M, F64, U8, I32, F32, I16, U32, C8, B64, F16, RB, RV, "
    "RF, AC, CC;\n"
    "const inc = v => v + 1, two = v => inc(inc(v)), far = (v, w) => two(w) * inc(v), at = (o, k) "
    "=> "
    "o[k], twofold = (v, w = 2) => v * w, lim = (v, lo, hi) => v < lo ? lo : v > hi ? hi : v, pair "
    "= "
    "(p, q) => ({p, q}), pick = [inc, two], both = o => o.p + o.q, swap = o => ({p: o.q, q: "
    "o.p});\n"
    "const charAt = String.prototype.charAt;\n"
    "const chars = [(s, i) => { let t = ''; for (let k = 0; k < 24; k++) t = s[k + i]; return t; "
    "}, (s, i) => { let t = i; for (let k = 0; k < s.length && k < 99; k++) t = t * 33 ^ "
    "s.charCodeAt(k); return t; }, (s, i) => { let n = 0, c; while ((c = s.charCodeAt(n + i)) === "
    "c && n < 99) n++; return n; }, (s, i) => { let n = 0; for (let k = -1; k < 30; k++) if "
    "(s.charAt(k) == ' ' || s.charAt(k + i) > 'k') n += k; return n; }];\n"
    "function store(o, k, v) { o[k] = v; return k; }\n"
    "function keep(v) { G = v; return v; }\n"
    "function loose() { return typeof this; }\n"
    "class Acc { constructor(n) { this.n = n; } get() { return this.n; } set(v) { this.n = v; } "
    "up() "
    "{ return ++this.n; } both(v) { const o = this.n; this.n = v; return o; } scale(k) { return "
    "this.n * k; } peek() { return this; } }\n"
    "const cell = n => { let c = n; return {up: () => ++c, get: () => c, put(v) { c = v; return c; "
    "}, mix(v) { c += v; return c * 2; }}; };\n"
    "function tick() { if (++ticks > 4000) throw new RangeError('enough'); }\n"
    "function short(v) { return typeof v == 'string' && v.length > 60 ? v.slice(0, 9) : "
    "Array.isArray(v) && v.length > 40 ? [1, 2] : typeof v == 'bigint' ? 3 : v; }\n"
    "function show(v, d = 0) { return typeof v == 'function' ? 'fn' : typeof v != 'object' || v "
    "=== null || d > 3 ? String(typeof v == 'object' ? v && 'deep' : Object.is(v, -0) ? '-0' : v) "
    ": v instanceof Map ? 'map' + v.size : '{' + Object.keys(v).map(k => k + ':' + show(v[k], d + "
    "1)).join() + '}'; }\n"
    "function told(v) { add(show(v)); }\n"
    "function run(g, v) { let t = ''; for (let i = 0; i < 6; i++) { const r = i == 4 && v ? "
    "g.return(v) : g.next(i); if (r.done) return t + show(r.value); t += show(r.value); } return "
    "t; }\n"
    "function wi(o, v) { with (o) { x = v; return x + typeof y; } }\n"
    "function ev(v) { var q = 1; eval('q += v'); return q; }\n"
    "class W { constructor(v) { this.k0 = v; this.k1 = 1; this.k2 = v; this.k3 = 3; this.k4 = "
    "this.k2; "
    "this.k5 = 5; this.k6 = 6; this.k7 = v; this.k8 = 8; this.k9 = 9; if (v) this.ka = v; } }\n"
    "function sum(...r) { let t = 0; for (const x of r) t += x; return t; }\n"
    "function* gen(n) { for (let i = 0; i < n; i++) yield i; }\n"
    "class P { x = 1; #p = 2; constructor(a, b) { this.a = a; if (b) this.b = b; } get v() { "
    "return this.#p; } set v(n) { this.#p = n; } sum(k) { return this.x + this.#p + k; } static "
    "make(a) { return new this(a); } }\n"
    "class Q extends P { y = this.x; constructor(a) { super(a, 0); this.q = a; } sum(k) { return "
    "super.sum(k) + this.y; } }\n"
    "const kinds = [0, 1, 2, 3].map(k => class extends P { constructor(v) { super(v, 1); this['d' "
    "+ "
    "k] = v; this.c = k; } });\n"
    "function der(k, v) { const o = new kinds[k & 3](v); o.c += 1; o.b = v; return k & 4 ? "
    "Object.preventExtensions(o) : o; }\n"
    "function bump(o) { o.a = (o.a | 0) + 1; o.n = o.a; return o.n + Object.keys(o).length; }\n"
    "function rd(o) { return o == null ? 0 : o.a; }\n"
    "function wr(o) { if (o != null) o.a = o.a; return 1; }\n"
    "const tiny = [0, 1, 2, 3].map(k => class { constructor() { this.a = k; } });\n"
    "function few(k) { const o = new tiny[k & 3]; return k & 4 ? Object.preventExtensions(o) : o; "
    "}\n"
    "function late(o) { return o.late; }\n"
    "function put(o, v) { o.late = v; return Object.keys(o).length; }\n"
    "function trap() { Object.defineProperty(P.prototype, 'late', {set(v) { K = v; }, get() { "
    "return 7; }, configurable: true}); }\n"
    "function part(k) { return RF[k]; }\n"
    "reset(); for (let i = 0; i < 150; i++) { add(bump(der(i, i)) + bump(few(i)) + part(i & 3)); "
    "rd(der(i, 1)); "
    "wr(few(i)); late(few(i)); late(der(i)); put(few(i), i); put(der(i), i); }\n"
    "class R { y = G + 1; z = [this.y]; constructor(a) { this.a = a; } }\n"
    "function reset() { delete P.prototype.late; AC = new Acc(1); CC = cell(1); G = 1; A = [1, "
    "2.5, 3]; O = {x: 1, y: 'k0'}; S = "
    "'hello w\\u00f6rld'; M = "
    "new "
    "Map([[1, 'x'], ['x', 2]]); F64 = new Float64Array(8); U8 = new Uint8Array(8); I32 = new "
    "Int32Array(8); F32 = new Float32Array(8); I16 = new Int16Array(8); U32 = new Uint32Array(8); "
    "C8 = "
    "new Uint8ClampedArray(8); B64 = new BigInt64Array(4); F16 = new Float16Array(4); RB = new "
    "ArrayBuffer(8, {maxByteLength: 16}); RV = new Uint8Array(RB); RF = new Uint8Array(RB, 2, 5); "
    "}\n";

static const char driver[] =
    "const odd = [1.5, 'x', null, undefined, true, -0, 2147483647, NaN, [1], {x: 3}, '7', 1e300, "
    "{valueOf() { return 4; }}, -2147483648];\n"
    "for (let r = 0; r < 140; r++) { if (r % 10 == 0) reset(); ticks = 0;\n"
    "  const w = r < 80 ? r : odd[r % odd.length], z = r % 7 < 5 ? r * 3 : odd[(r * 5) % "
    "odd.length];\n"
    "  try { add(show(f0(w, z))); } catch (e) { if (e instanceof RangeError && "
    "e.message.startsWith('Maximum call')) throw e; add(e instanceof Error ? e.stack : show(e)); "
    "}\n"
    "  A.length > 40 && (A.length = 5); add(show([A, O, S.length, M, [...F64], [...U8], "
    "[...I32], [...F32], [...I16], [...U32], [...C8], K, AC, CC.get])); }\nh";

/**
 * Write a function: some statements, and what it returns.
 * @param g (Gen*)
 * @param head (const char*) all before the parameters
 * @return (void)
 */
static void put_function(Gen* g, const char* head) {
    buf_puts(&g->b, str_c(head));
    buf_printf(&g->b, "(a, b) {%s let c = 0, d = 1.5, %s;\n", rnd(4) ? "" : " 'use strict';",
               g->numbers ? "e = 7, f = -2" : "e = 'x', f = null");
    for (u32 n = 2 + rnd(5); n; n--) {
        put_template(g, any_stmt(g));
        buf_puts(&g->b, S("\n"));
    }
    buf_puts(&g->b, S("tick(); return "));
    put_expr(g);
    buf_puts(&g->b, S("; }\n"));
}

/**
 * Write a whole program.
 * @param b (Buf*)
 * @return (void)
 */
static void generate(Buf* b) {
    static const char* const heads[NFUNCTIONS] = {"function f0", "function f1", "function f2",
                                                  "function f3"};

    Gen g = {.numbers = rnd(2)};
    buf_puts(&g.b, str_c(world));
    for (; g.self < NFUNCTIONS; g.self++)
        put_function(&g, heads[g.self]);
    g.waits = "yield";
    put_function(&g, "function* Y");
    g.waits = "await";
    put_function(&g, "async function Z");
    buf_puts(&g.b, str_c(driver));
    *b = g.b;
}

static const Run ways[] = {
    {.threshold = 1},
    {.threshold = 60},
    {.threshold = 1, .poll = true, .collect = 31},
    {.threshold = 60, .collect = 1},
};

/**
 * Stop a program at some place, by its interrupt function or for want of memory: nothing may break,
 * and the runtime has to be good for other scripts.
 * @param src (Str)
 * @param out (Arena*)
 * @return (void)
 */
static void disturb(Str src, Arena* out) {
    Run r = {.threshold = 1, .poll = true, .stop_after = 1 + rnd(3000), .again = true};
    if (rnd(2))
        r = (Run){.threshold = 1, .memory = (size_t)(2 + rnd(6)) << 20, .again = true};
    r.limit = 2000;
    CHECK_STR(answer(src, r, out), S("2"));
}

/**
 * Tell whether an answer counts: a program that used up its memory or the C stack did so at a place
 * that differs.
 * @param s (Str)
 * @return (bool)
 */
static bool counts(Str s) {
    return s.p && !str_starts(s, S("RangeError: JavaScript heap out of memory")) &&
           !str_starts(s, S("RangeError: Maximum call stack size exceeded"));
}

/**
 * Compare all ways to run one program.
 * @param in (Str)
 * @return (bool) false when one gave another answer than the interpreter
 */
static bool alike(Str in) {
    Arena a   = {0};
    bool same = true;
    Str want  = answer(in, (Run){.limit = 1000}, &a);
    for (size_t k = 0; k < ARRAY_LEN(ways) && counts(want); k++) {
        Str got = answer(in, ways[k], &a);
        same &= str_eq(got, want) || !counts(got);
    }
    arena_free(&a);
    return same;
}

/**
 * Compare the ways for FUZZ_MS.
 * @return (int)
 */
static int rounds(void) {
    const char *ms = getenv("FUZZ_MS"), *seed = getenv("FUZZ_SEED");
    f64 end   = now_ms() + (ms ? atof(ms) : 4000);
    u64 first = seed ? strtoull(seed, NULL, 10) : 1, n = first, compared = 0, refused = 0;
    for (; now_ms() < end && !t_fail_; n++) {
        Arena a = {0};
        Buf b   = {0};
        rs      = 0x9E3779B97F4A7C15ull * (n + 1);
        generate(&b);
        shrink_note(buf_str(&b));
        setenv("JS_GC_STRESS", "0", 1);
        f64 start = now_ms();
        Str want  = answer(buf_str(&b), (Run){.limit = 1000}, &a);
        bool slow = now_ms() - start > 100;
        refused += str_starts(want, S("SyntaxError"));
        setenv("JS_GC_STRESS", n % 8 || slow ? "0" : "997", 1);
        for (size_t k = 0; k < ARRAY_LEN(ways) && counts(want); k++) {
            if (k > 1 && (n + k) % 4)
                continue;
            Run way = ways[k];
            Str got = answer(buf_str(&b), way, &a);
            compared++;
            bool same = str_eq(got, want) || !counts(got);
            CHECK(same);
            if (!same)
                fprintf(stderr, "FUZZ_SEED=%llu, way %zu: " STR_FMT " instead of " STR_FMT "\n",
                        (unsigned long long)n, k, STR_ARG(got), STR_ARG(want));
        }
        if (n % 8 == 3)
            disturb(buf_str(&b), &a);
        buf_free(&b);
        arena_free(&a);
    }
    CHECK(refused == 0);
    if (ms)
        printf("%llu programs, %llu comparisons\n", (unsigned long long)(n - first),
               (unsigned long long)compared);
    TEST_DONE();
}

/**
 * Run the rounds, or look into a failure.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) { return shrink_guard(rounds, alike, argv[0]); }
