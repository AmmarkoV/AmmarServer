# AmmarServer test suite

This directory is the home of AmmarServer's automated and manual testing.

The automated suite is a Python 3 `unittest` package. It starts the real
`ammarserver` binary on a free loopback port, with a temporary web root,
templates directory, log directory and configuration file for each test class,
and then drives it over raw sockets so status lines, header framing and bodies
can be asserted exactly. It does not touch `public_html/`, does not require a
server to already be running, and needs no third-party Python packages.

## Quick start

```bash
# from the repository root
bash tests/run_tests.sh
```

The runner builds `ammarserver` and the C unit tests first, runs the C unit
tests, then the Python suite. Pass `--no-build` to skip the build step.
To run a single module (from the repository root):

```bash
./tests/run_tests.sh tests.test_security
./tests/run_tests.sh tests.test_server_behavior
```

You can also run the package directly from the repository root:

```bash
python3 -m unittest discover -s tests -t . -p 'test_*.py' -v
```

### Static analysis, valgrind and sanitizers

```bash
./tests/run_cppcheck.sh                      # cppcheck report -> build/cppcheck/report.txt
./tests/run_valgrind.sh                      # every server-backed module, server under valgrind memcheck
./tests/run_valgrind.sh tests.test_security  # only some modules
./tests/run_valgrind.sh --helgrind           # data races / lock order instead of memory errors
./tests/run_sanitizers.sh                    # the suite against an ASan + LSan + UBSan build
```

`run_valgrind.sh` and `run_sanitizers.sh` build their own unstripped binaries
(`build_static.sh`) into `build/valgrind/` and `build/sanitizers/`, and write
one report per server process into the `logs/` directory next to them. All
three scripts exit non-zero on findings; known-benign valgrind reports are
listed in `valgrind.supp`. Findings are triaged in `knowledge/PLAN.md`.

### Environment variables

- `AMMARSERVER_BINARY` – use a different server binary (used by the harness).
- `AMMARSERVER_LIBRARY_DIR` – directory containing `libAmmarServer.so`.
- `AMMARSERVER_TESTSERVICE_BINARY` – the `testservice` binary (default
  `build/tests/testservice`, built by `run_tests.sh`).
- `AMMARSERVER_VALGRIND_LOG_DIR` – run every server under valgrind and write
  the reports here (set by `run_valgrind.sh`); `AMMARSERVER_VALGRIND_TOOL`
  selects `memcheck` or `helgrind`.
- `INPUTPARSER_TEST_BINARY` – use a different `testinputparser` binary.

## Layout

```
tests/
├── run_tests.sh              unified runner (build + C unit tests + unittest)
├── run_cppcheck.sh           cppcheck static analysis
├── run_valgrind.sh           the same suite with the server under valgrind
├── run_sanitizers.sh         the same suite against an ASan/UBSan build
├── build_static.sh           self-contained ammarserver + testservice builds
├── valgrind.supp             valgrind suppressions
├── fixtures/testservice.c    small application: cookies, sessions, API mode
├── harness.py                Server, RawConnection, fixtures and assertion helpers
├── test_ranges.py            byte ranges, 206/416, HEAD+Range, cached and disk profiles
├── test_conditionals.py      Last-Modified, If-Modified-Since, If-Unmodified-Since, ETag
├── test_request_framing.py   Host, absolute-form, chunked bodies, 100-continue, size limits
├── test_configuration.py     ammServ.conf keys, search order, KeepAlive/EnablePost/limits
├── test_server_behavior.py   MIME types, index files, directory listings, methods,
│                             keep-alive, ETag stability, concurrency and logging
├── test_security.py          traversal, symlink escape, malformed/oversized input,
│                             request smuggling and slow-client resilience
├── test_application.py       cookies, sessions, GET/POST fields, API mode (epoll and io_uring)
├── test_services.py          ShareTex, HabChan, Availability, SuperMarket: private data, uploads, escaping
├── test_inputparser.py       InputParser keepcopy ownership and NUL-termination regressions
├── run_cbmc.sh, run_lean.sh  the proofs in proofs/ ( see proofs/README.md )
├── legacy/                   original shell pentest scripts and raw request fixtures
├── load/                     manual siege/wget load and DoS trials
└── unit/                     C unit tests against the core libraries ( formerly src/UnitTests )
```

## What the tests cover

- **Functional HTTP features**: Range/HEAD download resume, conditional GETs,
  Host enforcement, absolute-form request targets, chunked request bodies,
  `Expect: 100-continue`, and configuration parsing.
- **General server behavior**: static file serving, MIME types, index files,
  generated directory listings, content-length framing, supported/unsupported
  methods, keep-alive semantics (HTTP/1.0 and 1.1), ETag stability, compression
  negotiation when compression is compiled out, concurrent requests, and
  access/error logging.
- **InputParser regressions**: zero-copy parsing of read-only strings, correct
  float conversion of the last token, and switching between `keepcopy=1` and
  `keepcopy=0` without writing into or freeing caller memory.
- **Security / pentests**: path traversal in several encodings, CRLF injection
  attempts, symlink escapes outside the web root, malformed and oversized
  requests, header floods, duplicate/invalid `Content-Length`, mixed
  `Transfer-Encoding`/`Content-Length`, oversized bodies, and a small
  slow-client test to make sure stalled connections do not block others.

## Legacy and load assets

`legacy/` retains the original shell-based pentest harness (`TestServer.sh`),
its raw request fixtures (`testfile1` … `testfile11`) and `unitTest.sh`. They
are kept for reference; their useful cases have been folded into
`tests/test_security.py` and `tests/test_server_behavior.py`.

`unit/` holds the C unit tests that used to live in `src/UnitTests`:
`HashMapTester/` (`testHashMap`, 10000-key hashmap with and without sorting plus
memory-handler variable replacement), `UserAccountsTester/` (a small server
exercising the UserAccounts library) and `libevent/` (a standalone libevent
HTTP comparison program with only a Code::Blocks project). The first two are
built by the top-level CMake only with `-DDO_TEST_COVERAGE=ON`, and their
binaries land next to their sources. Run `testHashMap` from the repository
root, since its injection test reads `src/Services/MyURL/myurl.html`.

`run_tests.sh` builds and runs `testHashMap` ( into `build/tests/` ) together
with each library's regression suite before the Python modules, on a full run
only : Hashmap , CSVParser , AmmCaptcha , UserAccounts , AmmClient and
BasicImaging ( C programs next to their sources ) , and FileToString ,
StringEscapeFile , StringRecognizer and AmmMessages ( `test*.sh` scripts next
to their sources ) - the list is `C_UNIT_TESTS` in `run_tests.sh`. Each logs to
`build/tests/logs/<name>.log`, and any failure makes the runner exit non-zero. `UserAccountsTester` ( a long-running server ) and `libevent/` are
not pass/fail tests and are not run.

`load/` contains the manual stress/DoS scripts (`siege_trial.sh`,
`multiSiege.sh`, `dos_trial.sh`). They expect a server on `127.0.0.1:8080` and
require external tools such as `siege`, `wget` and `gnuplot`; they are not run
by `run_tests.sh`.
