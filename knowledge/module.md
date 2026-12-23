# AmmarServer — Module Review Tracker

A checklist of every module/library/service in the repository, to be worked through incrementally. For each
row, in order:

1. **Security Gaps** — identify and fix any security-relevant issues.
2. **Bugs** — identify and fix any correctness bugs.
3. **Common-Module Refactor** — identify any API workflow duplicated here that's also duplicated elsewhere and
   worth extracting into (or reusing from) a shared module.
4. **Automated Tests** — does an automated test suite exist for this module? (Not load/stress testing —
   correctness tests.)
5. **Optimized** — has this module's computational performance been reviewed/optimized (e.g. the SIMD work
   already done on `BasicImaging`'s resize path)?

All status columns start blank. See `knowledge/ammarserver.md` for how each module works and
`knowledge/issues.md` for the issues already found as of this writing (useful starting context when a row's
turn comes up, but not a substitute for actually reviewing the row).

**Legend for filling in cells as work happens:** ✅ done · 🟡 in progress / partial · ❌ reviewed, issue(s) found
and open · — not yet reviewed (default/starting state).

## Core library — `src/AmmServerlib/`

| Module | Path | Security Gaps | Bugs | Common-Module Refactor | Automated Tests | Optimized |
|---|---|---|---|---|---|---|
| Public API surface | `main.c` | ✅ `filterStringForShellInjection`/`filterStringForHtmlInjection`/`AmmServer_StringHasSafePath` all implemented properly (were stubs), verified incl. real shell round-trip + symlink-bypass tests ; ✅ `_SESSION*` family + `AmmServer_SetCookie()` implemented from stubs ; ✅ `AmmServer_GenerateCSRFToken`/`ValidateCSRFToken` added, session-bound (issues.md, MyURL CSRF) | 🟡 2 bugs fixed (issues.md #1 `AmmServer_DynamicRequestReturnMemoryHandler`, #2 `SIGKILL` registration); rest of file not yet reviewed ; ✅ response header injection through a value with a line break ; two missing terminators ; wrong clear size on a failed allocation | 🟡 supersedes `HabChan/csrf.c`'s weaker, non-session-bound (global token pool, unseeded `rand()`) CSRF implementation — HabChan not yet migrated | 🟡 ad-hoc tests for the sanitizers/safe-path/sessions/CSRF only (scratchpad, not in-repo) ; ✅ tests/ suites | |
| Configuration | `server_configuration.c/h` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ test_configuration | |
| Accept loop + epoll accept layer | `threads/threadedServer.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ tests/ suites | |
| Epoll static-content fast path | `threads/epollFastPathServer.c` | ✅ reviewed 2026-12-23 | 🟡 keepalive default logic updated to match http_header_analysis.c's fix (issues.md); rest of file not re-reviewed ; ✅ rest of the file reviewed | | ✅ tests/ suites | |
| Per-connection serving | `threads/clientServer.c` | ✅ reviewed 2026-12-23 | 🟡 open : a pipelined request after a worker-handled one is dropped | | ✅ tests/ suites | |
| Fresh worker threads | `threads/freshThreads.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ tests/ suites | |
| Prespawned thread pool | `threads/prespawnedThreads.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ tests/ suites | |
| Socket abstraction (plain/TLS) | `network/networkAbstraction.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | | |
| TLS/SSL wiring | `network/openssl_server.c` | ✅ reviewed 2026-12-23 | ❌ open : intermediate certificates are not sent | | | |
| File/response transmission | `network/file_server.c` | ✅ symlink-escape guard added at `SendFile()` (clean early 400) and `TransmitFileToSocket()` (disk-streaming fallback) — found via live testing that the caching-layer fix alone missed this second path entirely (issues.md) | 🟡 range sent past its end , HEAD with a body , short body followed by another response , listing icons ; open : If-Range not implemented | | ✅ test_ranges , test_conditionals | |
| Response header sending | `network/sendHTTPHeader.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | 🟡 `SendSuccessCodeHeader()` now emits `transaction->pendingResponseHeaders` (Set-Cookie etc — issues.md "Sessions") | ✅ tests/ suites | |
| Request header receiving | `network/recvHTTPHeader.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ test_request_framing , CBMC | |
| Request line + header dispatch | `header_analysis/http_header_analysis.c` | ✅ reviewed 2026-12-23 | 🟡 keep-alive default fixed (issues.md) — HTTP/1.1 now defaults to keep-alive per spec, verified +4x throughput impact; rest of file not fully reviewed ; ✅ rest of the file reviewed | | ✅ test_request_framing | |
| Header tokenizing/buffer growth | `header_analysis/generic_header_tools.c` | ✅ request smuggling : space before the colon , folded values | ✅ reviewed 2026-12-23 | | ✅ test_request_framing , CBMC , Lean | |
| POST header parsing | `header_analysis/post_header_analysis.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ tests/ suites | |
| POST body/multipart parsing | `header_analysis/post_data.c` | ✅ reviewed 2026-12-23 | ✅ 5 issues fixed (2 real bounds bugs, 2 stale TODOs removed, `success`/return-value semantics fixed — see issues.md); verified live via MyLoader upload + malformed-multipart robustness test ; ✅ content ended at bare boundary text , trailing line breaks stripped ; urlencoded bodies are still not parsed | | ✅ tests/ suites , CBMC | |
| GET query parsing | `header_analysis/get_data.c` | ✅ reviewed 2026-12-23 | 🟡 issues.md #3 prefix-match lookup fixed; possible dropped-trailing-field bug spotted, not yet confirmed/fixed ; ✅ rest of the file reviewed | | ✅ tests/ suites , CBMC | |
| Cookie parsing | `header_analysis/cookie_data.c` | ✅ reviewed 2026-12-23 | 🟡 issues.md #3 prefix-match lookup fixed (length-bounded, not strcmp — see rationale in issues.md) ; ✅ rest of the file reviewed | | ✅ tests/ suites , CBMC | |
| Static file + dynamic resource cache | `cache/file_caching.c` | ✅ symlink-escape guard added to the one-time (per-unique-file, not per-request) disk-load path in `cache_GetResource()`, covers both `SendFile()` and the epoll fast path (issues.md) ; ✅ item count wrapped and the cache was written past its end | 🟡 failed loads used up the cache ; open : `cache_RemoveContextAndResource` looks up without the web root | | ✅ tests/ suites | |
| Dynamic content dispatch (SAME/DIFFERENT_PAGE) | `cache/dynamic_requests.c` | ✅ reviewed 2026-12-23 | ✅ `cacheMemory`/`shared_context->requestContext.content` now re-synced from `rqst->content` after a callback returns, fixing a callback whose content buffer gets `realloc()`'d (e.g. via `AmmServer_ReplaceVariableInMemoryHandler` growing) previously being served stale/freed memory — verified live under a 100-request concurrent burst (issues.md, MyURL CSRF) | | ✅ tests/ suites | |
| Client list / ban tracking | `cache/client_list.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ test_security | |
| Session storage | `cache/session_list.c` | ✅ implemented from a complete stub: PHP-`$_SESSION`-style cookie-based store, CSPRNG tokens, salted-hash user-account integration (issues.md §5 "Sessions") | ✅ reviewed 2026-12-23 | | 🟡 live end-to-end tested (scratchpad, not in-repo) — cookie issuance/reuse/expiry, login/logout, 200-concurrent-request race test, capacity eviction | |
| Response compression | `cache/file_compression.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | | |
| Logging | `tools/logs.c` | ✅ `system()` call in `compressLog()` audited (issues.md) — only ever called with server-configured log paths, no client input reaches it | ✅ found+fixed `pthread_self()%N` shard-hash bug (always shard 0) and unreliable exit()-flush from signal-handler context (issues.md) | | | ✅ `LOG_LINE_BUFFERED`/`LOG_SHARD_COUNT` (server_configuration.h) — sharded mutex recovered ~40-60% throughput at c=100/200, verified live (issues.md) |
| Date/time formatting | `tools/time_provider.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ test_conditionals | |
| Path safety / misc HTTP helpers | `tools/http_tools.c` | ✅ `popen()` in `ServerThreads_DropRootUID()` audited (issues.md) — username is a server-config constant, not client input, no fix needed ; added shared `PathResolvesWithinDirectory()` (canonicalization core, reused by `AmmServer_StringHasSafePath()` and the file-serving/caching guards) without touching `FilenameStripperOk()` itself — that one stays string-only deliberately, since it runs on the hot per-request/fast-path route where a `realpath()` syscall per request wasn't acceptable ; ✅ dropping root kept root's groups ( checked with logged calls , not as real root ) | ✅ reads past the end in the string searches , missed matches | | ✅ tests/ suites , CBMC | |
| Directory listing generation | `tools/directory_lists.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ tests/ suites | |
| IP geolocation | `tools/geolocation.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | | |
| Built-in monitor.html page | `tools/serverMonitor.c` | ✅ page overflow with hundreds of active threads | ✅ reviewed 2026-12-23 | | | |
| Built-in error pages | `templates/errors.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | | |
| Directory-listing icons | `templates/icons.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | | |
| Built-in editor UI | `templates/editor.c` | ✅ reviewed 2026-12-23 | ❌ open : its form posts urlencoded , which the server does not parse | | | |
| Built-in login UI | `templates/login.c` | ✅ reviewed 2026-12-23 | ❌ open : its form posts urlencoded , which the server does not parse | | | |
| IP ban-list execution | `security/banlist.c` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ test_security | |
| Periodic callback scheduler | `scheduler/scheduler.c` | | 📋 deferred — full stub, needs real implementation (design notes in issues.md §5) | | | |
| Generated method/header/content-type lexers | `stringscanners/*.c` | ✅ generated code , skimmed | ✅ generated code , skimmed | | ✅ tests/ suites | |
| Template-variable substitution / file I/O helper | `AString/AString.c` | ✅ reviewed 2026-12-23 | ✅ realloc-grow path audited + fixed (issues.md), verified under ASan/UBSan ; ✅ a value that contains its own variable name was expanded into itself | | 🟡 standalone ASan test written for this fix (not a full suite — covers grow/shrink/shrink-then-grow/repeated-grow) ; ✅ CBMC | |

## Supporting libraries — `src/`

| Module | Path | Security Gaps | Bugs | Common-Module Refactor | Automated Tests | Optimized |
|---|---|---|---|---|---|---|
| Hashmap | `src/Hashmap/` | ✅ reviewed 2026-12-23 | ✅ `hashMap_GetPayload()` already fixed ; reviewed 2026-12-23 | | testHashmap | |
| InputParser | `src/InputParser/` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ test_inputparser | |
| BasicImaging | `src/BasicImaging/` | ✅ EXIF underflow , size products that wrapped | ✅ libjpeg exit() on corrupt files , 16-bit / palette / low-bit PNG , leaks | | ✅ testBasicImaging incl. hostile files | |
| AmmCaptcha | `src/AmmCaptcha/` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ testRegressions | |
| AmmClient | `src/AmmClient/` | ✅ reviewed 2026-12-23 | 🟡 open : reconnect in the middle of an upload | | ✅ testAmmClient | |
| AmmMessages | `src/AmmMessages/` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | ✅ testRoundTrip | |
| UserAccounts | `src/UserAccounts/` | ✅ plaintext passwords → salted/iterated SHA-256 (new `sha256.c`/`.h`) ; ✅ weak unseeded-`rand()` session-ID generation → CSPRNG ; ✅ session-ID-in-URL → real cookie-based login added (`AmmServer_Login`/`Logout`/`CurrentUsername`, additive — legacy `?s=` idiom kept intact since `Social`/`ShareTex` still depend on it) (issues.md "Sessions") ; ✅ unreadable database no longer treated as a first run | ✅ use after free of the user list , concurrent sign ups | 🟡 `Social`/`ShareTex` not yet migrated to the new cookie-based login API — still on the legacy URL-param idiom | 🟡 standalone ASan test for password hashing only (scratchpad, not in-repo) ; ✅ testUserAccounts | |
| StringRecognizer (generator for stringscanners) | `src/StringRecognizer/` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | | |

## Services — `src/Services/`

| Service | Path | Security Gaps | Bugs | Common-Module Refactor | Automated Tests | Optimized |
|---|---|---|---|---|---|---|
| AmmarServer (reference/demo) | `src/Services/AmmarServer/` | ✅ `/execute.html` audited (issues.md) — only ever runs the server's own `-e` startup CLI argument, operator-controlled not client-controlled, no fix needed ; ✅ reflected markup in the form pages | ✅ reviewed 2026-12-23 | | | |
| SimpleTemplate (starter template) | `src/Services/SimpleTemplate/` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | | |
| MyURL | `src/Services/MyURL/` | ✅ CSRF on `/go`'s URL-creation branch fixed — session-bound `AmmServer_GenerateCSRFToken`/`ValidateCSRFToken`, verified live (upstream #27, issues.md) ; ✅ reviewed 2026-12-23 | ✅ failed image sent the whole buffer | | | |
| MyLoader | `src/Services/MyLoader/` | ✅ arbitrary-file-write risk closed — `AmmServer_StringHasSafePath()` (gates both its `/vfile.html` read-by-name and its upload write path) now does real `realpath()`-based canonicalization, not just a character blacklist (issues.md) ; 🟡 attribute injection by file name ; open : uploads are listable and same-origin | ✅ reviewed 2026-12-23 | | | |
| MyBlog | `src/Services/MyBlog/` | ❌ open : editor and posting have no login | 🟡 write past the post array ; open : add.html posts urlencoded , post 0 is never listed | | | |
| MyTube | `src/Services/MyTube/` | ✅ command-injection fixed: YouTube video title (attacker-influenceable, reachable by default since `DO_YOUTUBE_DOWNLOADING=1`) whitelist-filtered before it reaches any filename/ffmpeg command (issues.md) ; ✅ ffmpeg command injection by file name , upvote index , reflected query | ✅ videos were refused ( directory not registered ) , last video missing | | | |
| MySearch | `src/Services/MySearch/` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | | |
| GeoPosShare | `src/Services/GeoPosShare/` | ✅ reviewed 2026-12-23 | 🟡 crash with no stored point ; open : line breaks in fields | | | |
| Social | `src/Services/Social/` | ✅ reviewed 2026-12-23 | ✅ reviewed 2026-12-23 | | | |
| HabChan | `src/Services/HabChan/` | 🟡 data/ ( with post passwords ) could be downloaded , line break injection ; CSRF tokens are already session-bound ; open : post passwords stored as plain text | ✅ threads of different boards mixed up , locking , deleted threads kept their pictures | | ✅ test_services | |
| ShareTex | `src/Services/ShareTex/` | 🟡 data/ ( with users.db ) could be downloaded , XSS in the editor page ; open : pdflatex may read system files | 🟡 open : missing locks | | ✅ test_services | |
| Availability | `src/Services/Availability/` | ✅ data/ ( with owner tokens ) could be downloaded , guessable tokens , XSS | ✅ locking | | ✅ test_services | |
| SuperMarket | `src/Services/SuperMarket/` | 🟡 stored XSS , guessable tokens ; open : tokens are only 32 bits | ✅ photos were refused ( directory not registered ) | | | |
| WebFramebuffer | `src/Services/WebFramebuffer/` | ❌ open : upload has no login | ✅ use after free on a new upload | | | |
| V4L2ToHTTP | `src/Services/V4L2ToHTTP/` | ✅ reviewed 2026-12-23 | ✅ frame size taken from the driver's answer ( fake camera only ) , page size | | | |
| ImageGeneration | `src/Services/ImageGeneration/` | ✅ audited (issues.md) — client input reaches `system()` but is already whitelist-filtered via `filterQuery()`, no fix needed there ; also benefits from the `AmmServer_StringHasSafePath()` fix (same upload-write pattern as MyLoader) ; ✅ reviewed 2026-12-23 | ✅ file name shared between threads | | | |
| AmmBus | `src/Services/AmmBus/` | ❌ open : GET requests change state , no login | 🟡 ESP32 "auto off" left valves open , Uno time wrapped to 250+ minutes , Nano "all off" switched one valve ( not tested on the boards ) ; open : `serialport_read_until` off by one , inverted warnings | | | |
| APushService | `src/Services/APushService/` | 🟡 stack overflow through k= ; open : device key is not checked | 🟡 uninitialised values could raise an alarm ; open : graph buffer has no lock | | | |
| MyRemoteDesktop (opt-in, `USE_XSERVER`) | `src/Services/MyRemoteDesktop/` | ✅ `/cmd` keystroke path hardened against shell metacharacters, defense-in-depth (issues.md) — was already double-gated (compile+runtime flags off by default) ; 🟡 open : no CSRF token on /cmd | ✅ crop and screen size overflows , last row | | | |
| Various/NaoNetWalk | `src/Services/Various/NaoNetWalk/` | ✅ reviewed 2026-12-23 | ❌ open : /terminate.html runs the control callback | | | |
| Various/ScriptRunner | `src/Services/Various/ScriptRunner/` | ✅ command-injection fixed: `?say=` text (client-controlled, no auth, built unconditionally) blacklist-filtered before reaching a two-layer-quoted shell command, UTF-8 preserved (issues.md) ; ❌ open : controls the robot without login | ✅ settings page wrote past its buffer | | | |
| Deprecated/CinemaPilot | `src/Services/Deprecated/CinemaPilot/` | ✅ audited (issues.md) — all `system()` calls hardcoded or fed from a server-side playlist file, no client-controlled input reaches them, no fix needed ; ✅ reviewed 2026-12-23 | ✅ uninitialised playlist and missing checks ( compiled , not run ) | | | |
| Apolls *(not currently built)* | `src/Services/Apolls/` | 🟡 read only , not built | ❌ uses an outdated API | | | |
| Deprecated/SQLiteServer *(not currently built)* | `src/Services/Deprecated/SQLiteServer/` | 🟡 read only , not built | ❌ uses an outdated API | | | |
| Various/libkindrvserver *(not currently built)* | `src/Services/Various/libkindrvserver/` | ❌ controls the arm without login | 🟡 read only , not built ; `initializeArm` has no return value at its end | | | |
| ASVIO (Gradio clone) | `src/ASVIO/` | ✅ reviewed 2026-12-23 | 🟡 open : a malformed inline picture in chat output fails the job | | ✅ its own 50 tests | |
| Frisk (game) | `src/AmmarServerGames/frisk/` | ✅ the log named cards drawn in secret | ✅ resigning while a discard was due blocked the next player , Greek chat garbled | | ✅ its own suite , 10000 fuzzed games , smoke test | |
