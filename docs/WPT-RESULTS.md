# Test results

Conformance of one recorded run (26 December 2026, Linux). Run the tools for current numbers: [WPT.md](WPT.md).

| Suite | Passed | Of | % |
|---|--:|--:|--:|
| web platform tests (whole tests) | 42,479 | 53,151 | 79.9 |
| test262 (language, built-ins, annexB, intl402) | 51,342 | 51,449 | 99.8 |

- Time limits were halved; there were 472 timeouts and 443 errors.
- Not run: HTTP/2, HTTP/3 WebSocket, manual, visual and print tests. The checkout lacks whole areas, so the numbers are not comparable with public dashboards.
- About 270 passing reftests show a single colour and prove little.
- test262 leaves out 1,056 tests of features not shipped.

## Web platform tests by directory

| directory | tests | passed | % |
|---|--:|--:|--:|
| console | 19 | 14 | 73.7 |
| cookies | 89 | 60 | 67.4 |
| css | 36879 | 29939 | 81.2 |
| dom | 902 | 797 | 88.4 |
| domparsing | 104 | 56 | 53.8 |
| ecmascript | 2 | 2 | 100.0 |
| encoding | 1351 | 1341 | 99.3 |
| fetch | 960 | 726 | 75.6 |
| hr-time | 23 | 15 | 65.2 |
| html | 11269 | 8118 | 72.0 |
| streams | 322 | 292 | 90.7 |
| url | 79 | 69 | 87.3 |
| webidl | 63 | 54 | 85.7 |
| websockets | 586 | 508 | 86.7 |
| webstorage | 57 | 57 | 100.0 |
| xhr | 446 | 431 | 96.6 |
| **total** | 53151 | 42479 | 79.9 |
| kind | tests | now | % |
|---|--:|--:|--:|
| testharness | 22948 | 17512 | 76.3 |
| reftest | 28583 | 23373 | 81.8 |
| crashtest | 1620 | 1594 | 98.4 |
| **total** | 53151 | 42479 | 79.9 |
