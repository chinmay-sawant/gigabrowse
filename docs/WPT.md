# Web platform tests

How to run the conformance tests. Needs `third_party/wpt`. Results: [WPT-RESULTS.md](WPT-RESULTS.md).

## Running tests: wptrun

`tools/wptrun.c` runs testharness tests, reftests (800x600, fuzzy metadata) and crashtests in the engine. It starts the server by itself.
Every test has a forked process of its own: a crash, a hang, a leak or a cookie ends with it.

    make -j3 BUILD=build/wpt tool-wptrun
    W=build/wpt/release/wptrun
    $W dom/nodes css/css-flexbox                       # path prefixes in third_party/wpt; a single file works too
    $W dom/nodes/Node-cloneNode.html --fails           # every failing subtest with its message
    $W css/css-flexbox --kind=reftest --images=build/wpt/img   # NAME.test.png and NAME.ref.png of the failures
    $W dom --json=build/wpt/before.json                 # then, after a change:
    $W dom --baseline=build/wpt/before.json             # lists what got worse; exit code 1 when something did
    $W html/dom/idlharness.https.html --verbose        # with the page's console and the engine's log
    $W css --sample=10 --timeout-mult=0.5 -j4          # a tenth of css, the same tenth every time
    $W "html/dom/idlharness.any.worker.html?include=X" # generated pages and variants by their URL
    $W --time=600 --json=build/wpt/run.json             # starts no new test after 600 s; the order is mixed, so every directory gets a like share

`wptrun --help` lists the rest (`--filter --skip --kind --shard --max --mem --top --by --list`). Default 4 processes, 8 at most.

To see each step backwards, keep the results of each version and compare (`tools/results.c`; some 460 KB for both suites):

    build/wpt/release/t262 -a t262.all language built-ins annexB intl402
    build/wpt/release/results keep 0.2.res "version 0.2" wpt-1.json wpt-2.json t262.all      # parts of a run, the last word counts
    build/wpt/release/results compare 0.1.res 0.2.res                                        # worse, better, new, gone; exit code 1 when worse
    build/wpt/release/results show 0.2.res 0.1.res                                           # the tables of docs/WPT-RESULTS.md

Compare runs of one system: fonts of Linux and macOS differ, and some 30 tests with them.

The report has the most frequent failure messages (values blanked out, with the directory and the likely owner), crashes and hangs by place with
file and line, and a table per directory. A test passes when its harness status is OK and all subtests pass. In the JSON, one test per line,
passing subtests are only counted; `fails` holds `[name, status, message]`.

| Status | Meaning |
|---|---|
| OK, PASS | the harness finished (see the subtests); the reftest or crashtest passed |
| FAIL | the pictures differ. The message gives the number of pixels and the largest channel difference |
| ERROR | the harness reported an error, or testharness.js never loaded; the message has the first error on the console |
| TIMEOUT | "went idle without finishing": no timer, request or frame was left, so waiting on is useless (after 0.6 s; 2.5 s for workers and sockets). "ran out of time": 10 s, or 60 s for long tests, times `--timeout-mult` |
| HANG | did not return to the event loop. The stack says where it was |
| CRASH, OOM | signal or `panic`, with the stack; more than `--mem` MB (1500) |

"in teardown" marks a crash after the result, while the page and the browser were being freed.

`test_driver` works for `click send_keys bless action_sequence` (mouse, key and wheel sources), `delete_all_cookies get_all_cookies get_named_cookie`
(name and value only), `set_window_rect` (size only) and virtual authenticators with their credentials (`tools/wptrun_keys.h`: security keys made of
software). Not there: touch and pen pointers, input in cross-origin frames, permissions, accessibility (`get_computed_role`, `get_computed_label`)
and everything `bidi`. Those calls reject, as in a browser without a driver.
`--kind=print-reftest` runs the print-reftests, which are left out otherwise: both pages are printed on sheets of 5 by 3 inches, and the sheets are
compared, those that `reftest-pages` names when it is there.
Not run: manual and visual tests, HTTP/2 tests and the `websocket-h3` variants, references of references.

The reporter and `test_driver_internal` are native functions (`tools/wptrun_driver.h`). The checkout's own `testharnessreport.js` and
`testdriver-vendor.js` do nothing; when one of them has run in a page, `PageHost.script_ran` tells the runner, which installs the functions on that
page's window with `page_call`. A `test_driver` call becomes a `Command` that the event loop takes up between two tasks, one action per turn.
Files: `wptrun.c` (options, processes), `wptrun_results.h` (JSON), `wptrun_report.h` (printing), and for the process of one test `wptrun_tabs.h`,
`wptrun_input.h` (keyboard, mouse), `wptrun_driver.h` and `wptrun_child.h` (event loop, reftests).

`third_party/wpt-support/` holds 30 unchanged support files (244 KB) from directories that the checkout lacks, such as `web-animations/testcommon.js`. The
server looks there when `third_party/wpt` has no such file; its README names the upstream commit.

# Server

`tools/wptserve.c` serves `third_party/wpt` the way wpt's own `wptserve` does, written in C on POSIX sockets and OpenSSL. It shares
only `base.h`, `image.h` (gzip) and one URL helper from `net.h` with the browser.

    make BUILD=build/wpt tool-wptserve
    wptserve                                   # http 8000 8001, https 8443 8444, ws 8888, wss 8889
    wptserve --ephemeral --report my-report.js # kernel-chosen ports, printed as "http=52311 http2=52312 https=... ws=..."
    wptserve --port http=9000 --verbose        # one fixed port; log requests to stderr
    wptserve --manifest css/css-flexbox        # list tests: kind, URL, flags, references, fuzzy ranges (tab separated)
    wptserve --count dom                       # totals only
    wptserve --coverage                        # handler references that have a C equivalent, and the missing ones

It listens on 127.0.0.1 only. SIGINT or SIGTERM ends sleeping handlers and exits. Several `--ephemeral` instances can run at once.
Clients must map `web-platform.test`, `not-web-platform.test` and their subdomains (`www`, `www1`, `www2`, the two `xn--` ones) to
127.0.0.1, leave `nonexistent.*` unresolvable, and skip certificate checks: `NetConfig.insecure_test_mode` does all three. The certificate is
self-signed and made in memory at each start.

## Embedding

Both parts are headers of static functions, so a runner includes them and needs no second process:

    #include "wptserve.h"
    #include "wptmanifest.h"
    WptServer *s = wpt_serve_start(&(WptServeConfig){.root = "third_party/wpt", .support = "third_party/wpt-support", .ephemeral = true, .report_js = "my-report.js"}, &err);
    int port = wpt_serve_port(s, WPT_HTTP);
    WptManifest m; wpt_manifest_scan("third_party/wpt", "dom/", &m);   /* m.v[i].url, .kind, .refs, .fuzzy, .timeout_long, .https, .h2 */
    wpt_manifest_free(&m); wpt_serve_stop(s);

Include each in one .c file only. Ignore SIGPIPE in the process when TLS is used (OpenSSL writes with plain `write`).

## What the server does

- Static files, directory listings, `.headers` / `.sub.headers`, `__dir__.headers`, `.asis`, HEAD, single and multiple ranges. A 304 is given
  only where a `.headers` file supplies the validator, as upstream.
- `.sub.` files and `pipe=`: `sub`, `status`, `header`, `slice`, `trickle`, `gzip`. Substitutions: `host domains hosts ports location headers GET
  header_or_default uuid() file_hash fs_path url_base` and `$name:` variables.
- Generated pages (`tools/wptserve_gen.h`, written with small HTML and JavaScript builders) for `.any.js` (window, dedicated, shared and service worker, and their module forms), `.window.js`, `.worker.js`, with META
  `global script timeout title`. A scope that the file does not name gives 404.
- WebSocket: all 34 handlers in `websockets/handlers`, with permessage-deflate (no context takeover).
- Paths containing `..` are refused, symlinks are resolved and must stay under the root, and `/tools/`, `/.git/`, `/_certs/`, `/results/` give 404.

## Python handlers

They cannot run, so `tools/wptserve_py.h` holds C equivalents in one table, `py_rows`, keyed by path. To add one, write a function with the helpers
at the top of the file and add a row. Long or binary bodies are read out of the `.py` file itself (`py_lit`), not copied. A handler without an
equivalent answers 501 and is named on stderr.

`wptserve --coverage` on this checkout: **333 of 338 handlers, 2153 of 2159 references (99.72 %)**. Missing, by reference count:

| References | Handler | Why |
|---|---|---|
| 2 | `/fetch/api/resources/redirect.h2.py` | writes HTTP/2 frames |
| 2 | `/fetch/compression-dictionary/resources/early-hint-for-compression-dictionary-test-loader.h2.py` | writes HTTP/2 frames |
| 1 | `/fetch/api/resources/echo-content.h2.py` | writes HTTP/2 frames |
| 1 | `/fetch/compression-dictionary/resources/compressed-data.h2.py` | writes HTTP/2 frames |
| 0 | `/xhr/resources/accept-language.py` | returns a malformed value, so it fails upstream too |

A reference is a `name.py` in a test or support file that resolves to a request handler; generator scripts and files under `tools/` are not counted.
"Covered" means that an equivalent exists, not that each was compared with the Python original, which was never run here.

## Known gaps

- No HTTP/2, WebTransport or WebSocket over HTTP/3. `{{ports[h2][0]}}` and the like name a port that refuses connections, so `.h2.` tests fail.
- `/media` and `/webaudio` are not in the checkout: handlers that read audio or video files from them answer 500.
- The wrapper pages were written without upstream's `tools/serve`, which the checkout lacks. Shadow realm and extension scopes are absent.
- The `ws` port answers only WebSocket handshakes, not plain file requests.

## Manifest rules

`tools/wptmanifest.h` follows wpt's `sourcefile.py`: support directories and `*-ref`-style helpers without links are not listed, the file name decides
`-manual`, `-visual`, `-crash`, `-print` and the `.https.`, `.h2.`, `.any.` flags, and the markup decides testharness or reftest. Variants and globals give one entry each.
