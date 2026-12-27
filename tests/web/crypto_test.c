#include "web_test.h"

#define HELPERS                                                                                    \
    "<body><script>const S = crypto.subtle, B = s => new TextEncoder().encode(s), H = b => "       \
    "[...new Uint8Array(b)].map(x => x.toString(16).padStart(2, '0')).join(''), U = h => new "     \
    "Uint8Array((h.match(/../g) || []).map(x => parseInt(x, 16))), F = p => p.then(() => 'ok', e " \
    "=> e.name);\n"                                                                                \
    "(async () => { "

#define END " done(); })().catch(e => { eq(String(e), '', 'no exception'); done(); });</script>"

/**
 * Run script on an https page, as crypto.subtle needs a secure context, until it calls done().
 * @param name (const char*)
 * @param html (const char*)
 * @return (void)
 */
static void run_secure(const char* name, const char* html) {
    wt_done    = false;
    Page* p    = fake_page(js_runtime_new(), "/nonexistent", NULL, NULL);
    p->setup   = wt_setup;
    p->console = wt_console;
    fake_load_html(p, str_c(html), S("https://example.test/"));
    fake_run(p, 8000, &wt_done);
    if (!wt_done) {
        t_fail_++;
        fprintf(stderr, "FAIL %s: done() was never called\n", name);
    }
    wt_free(p);
}

/**
 * Test key import and export, generation, signatures, encryption and derivation from script.
 * @return (int)
 */
int main(void) {
    run_secure(
        "secret keys", HELPERS
        "const hm = {name: 'HMAC', hash: 'SHA-256'}; let k = await S.importKey('raw', "
        "B('key'), hm, true, ['sign', 'verify']); eq(k.algorithm.length, 24, 'length'); "
        "eq(H(await S.sign('HMAC', k, B('The quick brown fox jumps over the lazy dog'))), "
        "'f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8', 'HMAC');\n"
        "let j = await S.exportKey('jwk', k); eq([j.kty, j.k, j.alg].join(), 'oct,a2V5,HS256', "
        "'JWK'); k = await S.importKey('jwk', j, hm, true, ['sign']); eq(H(await "
        "S.exportKey('raw', k)), '6b6579', 'and back');\n"
        "k = await S.importKey('raw', U('ffff'), {...hm, length: 12}, true, ['sign']); eq(H(await "
        "S.exportKey('raw', k)), 'fff0', 'bits beyond the length');\n"
        "const e = async (...a) => F(S.importKey(...a)); eq([await e('raw', U(''), hm, true, "
        "['sign']), await e('raw', U('ff'), {...hm, length: 9}, true, ['sign']), await e('raw', "
        "U('ff'), hm, true, []), await e('raw', U('ff'), hm, true, ['encrypt']), await e('spki', "
        "U('ff'), hm, true, ['sign']), await e('raw', U('ff'), 'AES-GCM', true, ['encrypt']), "
        "await e('jwk', {kty: 'oct', k: '*'}, hm, true, ['sign']), await e('jwk', {kty: 'oct', "
        "k: 'a2V5', alg: 'HS512'}, hm, true, ['sign'])].join(), 'DataError,DataError,"
        "SyntaxError,SyntaxError,NotSupportedError,DataError,DataError,DataError', 'errors');\n"
        "k = await S.importKey('raw', U('00'.repeat(16)), 'AES-CBC', false, ['encrypt']); "
        "eq(H(await S.encrypt({name: 'AES-CBC', iv: U('00'.repeat(16))}, k, "
        "U('00'.repeat(16)))).slice(0, 32), '66e94bd4ef8a2c3b884cfa59ca342b2e', 'AES');" END);
    run_secure(
        "derivation", HELPERS
        "let k = await S.importKey('raw', U('0b'.repeat(22)), 'HKDF', false, ['deriveBits']); "
        "eq(H(await S.deriveBits({name: 'HKDF', hash: 'SHA-256', salt: "
        "U('000102030405060708090a0b0c'), info: U('f0f1f2f3f4f5f6f7f8f9')}, k, 336)), "
        "'3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865', "
        "'RFC 5869, test case 1');\n"
        "const kd = {name: 'HKDF', hash: 'SHA-256', salt: U(''), info: U('')}; eq([await "
        "F(S.deriveBits(kd, k, 7)), await F(S.deriveBits(kd, k, null)), await "
        "F(S.deriveBits(kd, k, 255 * 256 + 8)), await F(S.importKey('raw', U('ff'), 'HKDF', "
        "true, ['deriveBits'])), await F(S.importKey('raw', U('ff'), 'HKDF', false, []))]"
        ".join(), 'OperationError,OperationError,OperationError,SyntaxError,SyntaxError', "
        "'errors');\n"
        "k = await S.importKey('raw', B('password'), 'PBKDF2', false, ['deriveBits']); const pb "
        "= {name: 'PBKDF2', hash: 'SHA-1', salt: B('salt'), iterations: 2}; eq(H(await "
        "S.deriveBits(pb, k, 160)), 'ea6c014dc72d6f8ccd1ed92ace1d41f0d8de8957', 'RFC 6070'); "
        "eq(await F(S.deriveBits({...pb, "
        "iterations: 0}, k, 8)), 'OperationError', 'no iterations');\n"
        "for (const alg of [{name: 'ECDH', namedCurve: 'P-256'}, {name: 'X25519'}]) { const a = "
        "await S.generateKey(alg, true, ['deriveBits']), b = await S.generateKey(alg, true, "
        "['deriveBits']), d = (x, y, n) => S.deriveBits({name: alg.name, public: "
        "y.publicKey}, x.privateKey, n); const s = H(await d(a, b, null)); eq(s.length, 64, "
        "'bytes'); eq(H(await d(b, a, 256)), s, alg.name); eq(H(await d(b, a, 4)), s[0] + '0', "
        "'four bits'); eq(await F(d(a, b, 264)), 'OperationError', 'too long'); eq(await "
        "F(S.deriveBits({name: alg.name, public: b.privateKey}, a.privateKey, 8)), "
        "'InvalidAccessError', 'not public'); }" END);
    run_secure(
        "asymmetric keys", HELPERS
        "for (const [g, s] of [[{name: 'ECDSA', namedCurve: 'P-256'}, {name: 'ECDSA', hash: "
        "'SHA-256'}], [{name: 'ECDSA', namedCurve: 'P-521'}, {name: 'ECDSA', hash: 'SHA-512'}], "
        "[{name: 'Ed25519'}, 'Ed25519'], [{name: 'RSASSA-PKCS1-v1_5', hash: 'SHA-256', "
        "modulusLength: 1024, publicExponent: U('010001')}, 'RSASSA-PKCS1-v1_5']]) { const p = "
        "await S.generateKey(g, true, ['sign', 'verify']), m = B('message'), n = g.name; "
        "eq([p.publicKey.usages, p.privateKey.usages].join(), 'verify,sign', n + ' usages');\n"
        "for (const f of ['jwk', 'pkcs8']) { const k = await S.importKey(f, await S.exportKey(f, "
        "p.privateKey), g, true, ['sign']); eq(await S.verify(s, p.publicKey, await S.sign(s, k, "
        "m), m), true, n + ' ' + f); }\n"
        "const sig = await S.sign(s, p.privateKey, m); for (const f of ['jwk', 'spki', 'raw']) { "
        "if (f == 'raw' && n[0] == 'R') { eq(await F(S.importKey(f, m, g, true, ['verify'])), "
        "'NotSupportedError', n + ' raw'); continue; } const d = await S.exportKey(f, "
        "p.publicKey), k = await S.importKey(f, d, g, true, ['verify']); eq(await S.verify(s, k, "
        "sig, m), true, n + ' ' + f); eq(JSON.stringify(await S.exportKey('jwk', k)), "
        "JSON.stringify(await S.exportKey('jwk', p.publicKey)), 'same key'); }\n"
        "const j = await S.exportKey('jwk', p.privateKey), e = (c, u = ['sign']) => "
        "F(S.importKey('jwk', {...j, ...c}, g, true, u)); eq([await e({kty: 'x'}), await e({}, "
        "[]), await e({}, ['verify']), await e({d: 'AA'}), await e({ext: false}), await "
        "F(S.importKey('spki', m, g, true, ['verify'])), await F(S.importKey('pkcs8', await "
        "S.exportKey('spki', p.publicKey), g, true, ['sign']))].join(), 'DataError,SyntaxError,"
        "SyntaxError,DataError,DataError,DataError,DataError', n + ' errors');\n"
        "if (j.crv) eq(await e({crv: 'P-384'}), 'DataError', 'curve'); else eq(await e({oth: "
        "[]}), 'NotSupportedError', 'primes'); }" END);
    run_secure(
        "generateKey", HELPERS
        "const g = (a, u) => F(S.generateKey(a, true, u)), rsa = {name: 'RSA-PSS', hash: "
        "'SHA-256', modulusLength: 1024, publicExponent: U('010001')}; eq([await g({name: "
        "'AES-GCM', length: 256}, ['encrypt']), await g({name: 'AES-GCM', length: 100}, "
        "['encrypt']), await g({name: 'AES-GCM', length: 128}, []), await g({name: 'AES-GCM', "
        "length: 128}, ['sign']), await g({name: 'HMAC', hash: 'SHA-1', length: 0}, ['sign']), "
        "await g({name: 'ECDSA', namedCurve: 'P-1'}, ['sign']), await g({name: 'ECDSA', "
        "namedCurve: 'P-256'}, ['verify']), await g({name: 'ECDSA', namedCurve: 'P-256'}, "
        "['encrypt']), await g({...rsa, publicExponent: U('04')}, ['sign']), await g({...rsa, "
        "modulusLength: 1001}, ['sign']), await g(rsa, ['verify']), await g('Nope', "
        "['sign'])].join(), 'ok,OperationError,SyntaxError,SyntaxError,OperationError,"
        "NotSupportedError,SyntaxError,SyntaxError,OperationError,OperationError,SyntaxError,"
        "NotSupportedError', 'errors');\n"
        "eq((await S.generateKey({name: 'HMAC', hash: 'SHA-512'}, true, ['sign'])).algorithm"
        ".length, 1024, 'default length');" END);
    TEST_DONE();
}
