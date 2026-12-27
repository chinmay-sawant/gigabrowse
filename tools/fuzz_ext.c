#include "fuzz.h"
#if __has_include("../src/shell/ext.h")
#include "../src/shell/ext.h"
#include "../tests/shell/ext_fixture.h"

/**
 * Open a package that is these bytes.
 * @param in (Str)
 * @return (ExtPack*)
 */
static ExtPack* pack_of(Str in) {
    static Buf dir;
    char path[1200];
    if (!dir.n && !os_temp_dir("fuzz", &dir))
        panic("no temporary folder");
    snprintf(path, sizeof path, "%s/p.crx", dir.p);
    file_write(path, in);
    const char* why = NULL;
    ExtPack* p      = pack_open(path, &why);
    if (!p && !why)
        panic("a package is refused without a reason");
    return p;
}

/**
 * Read a file of a package; its name has to stay inside.
 * @param ud (void*) the package
 * @param name (Str)
 * @return (void)
 */
static void read_one(void* ud, Str name) {
    Buf b = {0};
    if (!ext_name_ok(name))
        panic("a name that leads out of the package: " STR_FMT, STR_ARG(name));
    pack_read(ud, name, &b);
    buf_free(&b);
}

/**
 * Read the manifest of a package and use what it says.
 * @param p (const ExtPack*)
 * @return (void)
 */
static void use_manifest(const ExtPack* p) {
    ExtManifest m;
    const char* why = NULL;
    if (!manifest_read(p, "abcdefghijklmnopabcdefghijklmnop", &m, &why)) {
        if (!why)
            panic("a manifest is refused without a reason");
        return;
    }
    Url u = {0};
    if (url_parse(S("https://a.b.test/x?y"), NULL, &u)) {
        patterns_fit(&m.hosts, &u);
        for (size_t i = 0; i < m.scripts.n; i++)
            patterns_fit(&m.scripts.p[i].matches, &u);
        url_free(&u);
    }
    const Str args[] = {S("$1$2"), S("two")};
    Buf b            = {0};
    manifest_message(&m.messages, S("n"), args, 2, &b);
    manifest_icon(m.icons, 32);
    manifest_icon(m.action_icons, 32);
    buf_free(&b);
    manifest_free(&m);
}

/**
 * Open bytes as a package, read all of its files and its manifest.
 * @param in (Str)
 * @return (void)
 */
static void run_crx(Str in) {
    ExtPack* p = pack_of(in);
    if (!p)
        return;
    pack_each(p, read_one, p);
    use_manifest(p);
    pack_free(p);
}

/**
 * Put a manifest and messages into a sound package and read it.
 * @param in (Str) the manifest, then after a NUL the messages
 * @return (void)
 */
static void run_manifest(Str in) {
    char* text       = str_dupz(in);
    size_t n         = strlen(text);
    const FxFile f[] = {{"manifest.json", text},
                        {"_locales/en/messages.json", n < in.n ? text + n + 1 : ""},
                        {"a.js", "1"}};
    Buf b            = {0};
    fx_zip(&b, f, ARRAY_LEN(f));
    ExtPack* p = pack_of(buf_str(&b));
    if (p)
        use_manifest(p);
    pack_free(p);
    buf_free(&b);
    free(text);
}

/**
 * Compile rules and ask them about a request.
 * @param in (Str) a line with an address, then the rules
 * @return (void)
 */
static void run_rules(Str in) {
    Str at   = fuzz_line(&in);
    Buf why  = {0};
    Rules* r = rules_compile(in, false, &why);
    Url u    = {0};
    if (r && (url_parse(at, NULL, &u) || url_parse(S("https://ads.test/a/b?c=1"), NULL, &u))) {
        for (u32 kind = 0; kind < KIND__N; kind += 3) {
            RuleAsk q;
            RuleHits h = {0};
            Buf to     = {0};
            ask_start(&q, &u, S("p.test"), 1u << kind, S("GET"), kind & 1, 7);
            rules_ask(r, &q, &h);
            rules_redirect(&h.best, &u, S("chrome-extension://id"), &to);
            buf_free(&to);
            vec_free(&h.headers);
            ask_free(&q);
        }
        url_free(&u);
    }
    if (r) {
        Buf copy = {0};
        buf_puts(&copy, rules_bytes(r));
        Rules* again = rules_load(&copy);
        if (!again || rules_count(again) != rules_count(r))
            panic("rules that were saved do not load");
        rules_free(again);
    }
    rules_free(r);
    buf_free(&why);
}

/**
 * Parse a match pattern, compare it with an address and with itself, and match a glob.
 * @param in (Str) a line with the pattern, then the address
 * @return (void)
 */
static void run_match(Str in) {
    Str pattern = fuzz_line(&in);
    ExtPattern p;
    Url u = {0};
    if (pattern_parse(pattern, &p)) {
        if (!pattern_covers(&p, &p))
            panic("a pattern that is not as wide as itself: " STR_FMT, STR_ARG(pattern));
        if (url_parse(in, NULL, &u)) {
            pattern_fits(&p, &u);
            url_free(&u);
        }
    }
    glob_fits(pattern, in, true);
    glob_fits(pattern, in, false);
}

static const Str manifest_seeds[] = {
    S("{\"manifest_version\":3,\"name\":\"__MSG_n__\",\"version\":\"1.2\",\"default_locale\":"
      "\"en\","
      "\"permissions\":[\"storage\",\"tabs\",\"x\",\"https://a.test/*\"],\"host_permissions\":["
      "\"<all_urls>\"],\"background\":{\"service_worker\":\"/js/sw.js\",\"type\":\"module\"},"
      "\"action\":{\"default_popup\":\"./p.html\",\"default_icon\":{\"16\":\"a.png\"}},"
      "\"content_scripts\":[{\"matches\":[\"https://a.b.test/*\"],\"exclude_matches\":[\"*://*/"
      "x\"],"
      "\"include_globs\":[\"*a?\"],\"js\":[\"a.js\"],\"css\":[\"a.css\"],\"run_at\":"
      "\"document_start\",\"all_frames\":true,\"world\":\"MAIN\"}],\"commands\":{\"go\":{"
      "\"suggested_key\":{\"default\":\"Ctrl+Y\",\"mac\":\"Alt+Y\"}}},\"declarative_net_request\":"
      "{\"rule_resources\":[{\"id\":\"r\",\"enabled\":true,\"path\":\"r.json\"}]},"
      "\"web_accessible_resources\":[{\"resources\":[\"x/*\"],\"matches\":[\"*://*/*\"]}],"
      "\"content_security_policy\":{\"extension_pages\":\"script-src 'self'\"}}\0"
      "{\"n\":{\"message\":\"$A$ of $2, $$5 $ "
      "x$\",\"placeholders\":{\"a\":{\"content\":\"$1\"}}}}"),
    S("{//c\n\"manifest_version\":2,\"name\":\"A\",\"version\":\"1\",\"background\":{\"scripts\":["
      "\"a.js\"],\"persistent\":false},\"browser_action\":{\"default_title\":\"T\"},"
      "\"options_ui\":{\"page\":\"o.html\"},\"sandbox\":{\"pages\":[\"s.html\"]}}")};
static const Str rules_seeds[] = {
    S("https://x.test/tracker/evil.js?utm=1&b=2#f\n[{\"id\":1,\"priority\":1,\"action\":{\"type\":"
      "\"block\"},\"condition\":{\"urlFilter\":\"||x.test/a*b^\",\"domainType\":\"thirdParty\"}},"
      "{\"id\":2,\"action\":{\"type\":\"allow\"},\"condition\":{\"urlFilter\":\"tracker\","
      "\"initiatorDomains\":[\"good.test\"],\"excludedRequestDomains\":[\"ok.test\"],"
      "\"requestMethods\":[\"get\"],\"tabIds\":[7]}},{\"id\":3,\"action\":{\"type\":\"redirect\","
      "\"redirect\":{\"transform\":{\"queryTransform\":{\"removeParams\":[\"utm\"],"
      "\"addOrReplaceParams\":[{\"key\":\"b\",\"value\":\"3\"}]},\"host\":\"b.test\"}}},"
      "\"condition\":{\"regexFilter\":\"^https://([a-z]+)\\\\.test/\"}},{\"id\":4,\"action\":{"
      "\"type\":\"modifyHeaders\",\"requestHeaders\":[{\"header\":\"x\",\"operation\":\"remove\"}]}"
      ","
      "\"condition\":{\"resourceTypes\":[\"script\",\"main_frame\"]}}]"),
    S("https://a12.test/x\n[{\"id\":5,\"action\":{\"type\":\"redirect\",\"redirect\":{"
      "\"regexSubstitution\":\"https://b.test/\\\\1\\\\0\"}},\"condition\":{\"regexFilter\":"
      "\"a([0-9]+)\"}},{\"id\":6,\"action\":{\"type\":\"redirect\",\"redirect\":{\"extensionPath\":"
      "\"/w/a.js\"}},\"condition\":{\"urlFilter\":\"|https://a*x|\",\"isUrlFilterCaseSensitive\":"
      "true}}]")};
static const Str match_seeds[] = {S("https://*.a.test:81/x*z\nhttps://b.a.test:81/x/y?z"),
                                  S("<all_urls>\nfile:///tmp/x"), S("*://*/*\nhttp://[::1]/"),
                                  S("file:///tmp/*a?c**\nfile:///tmp/xxabcx")};

/**
 * Make packages with and without signatures.
 * @param give (void (*)(Str seed))
 * @return (void)
 */
static void crx_seeds(void (*give)(Str seed)) {
    static const FxFile f[] = {
        {"x-1.0/manifest.json", "{\"manifest_version\":3,\"name\":\"A\",\"version\":\"1\"}"},
        {"x-1.0/js/a.js", "let a = 1"},
        {"x-1.0/_locales/en/messages.json", "{}"}};
    Buf zip = {0};
    char id[33];
    fx_zip(&zip, f, ARRAY_LEN(f));
    give(buf_str(&zip));
    for (int rsa = 0; rsa < 2; rsa++) {
        Buf crx = {0};
        fx_crx(&crx, buf_str(&zip), rsa, id);
        give(buf_str(&crx));
        buf_free(&crx);
    }
    buf_free(&zip);
}

#define TARGET(name) {#name, run_##name, name##_seeds, ARRAY_LEN(name##_seeds), NULL}

const FuzzTarget fuzz_targets[] = {
    {"crx", run_crx, NULL, 0, crx_seeds}, TARGET(manifest), TARGET(rules), TARGET(match), {0}};
#else
const FuzzTarget fuzz_targets[] = {{0}};
#endif
