"""Request-target, Host, chunked-body and Expect: 100-continue behavior."""

import socket
import time
import unittest

from .harness import (
    MULTIPART_BOUNDARY,
    RANGE_BYTES,
    TESTSERVICE_BINARY,
    VALGRIND_LOG_DIR,
    ServerTestCase,
    chunk_encode,
    make_request,
    multipart_body,
)


class TestHostAndAbsoluteForm(ServerTestCase):
    server_config = {"Caching": "On"}

    def test_01_http11_requires_host(self):
        response = self.request("GET", "/range.bin", host=None)
        self.assertEqual(response.status, 400)

    def test_02_http10_without_host_is_accepted(self):
        response = self.request("GET", "/range.bin", version="HTTP/1.0", host=None)
        self.assertEqual(response.status, 200)
        self.assertEqual(response.body, RANGE_BYTES)

    def test_03_http11_with_host(self):
        response = self.request("GET", "/range.bin")
        self.assertEqual(response.status, 200)

    def test_04_duplicate_host_is_rejected(self):
        response = self.request("GET", "/range.bin", [("Host", "duplicate.example")])
        self.assertEqual(response.status, 400)

    def test_05_no_host_after_cache_warmup(self):
        # Warm the static cache first, so this also proves the fast path did not
        # answer the Host-less request by itself.
        self.assertEqual(self.request("GET", "/range.bin").status, 200)
        self.assertEqual(self.request("GET", "/range.bin", host=None).status, 400)

    def test_06_absolute_http_form(self):
        target = "http://127.0.0.1:%d/range.bin" % self.port
        response = self.request("GET", target)
        self.assertEqual(response.status, 200)
        self.assertEqual(response.body, RANGE_BYTES)

    def test_07_absolute_https_form(self):
        target = "https://127.0.0.1:%d/range.bin" % self.port
        response = self.request("GET", target)
        self.assertEqual(response.status, 200)
        self.assertEqual(response.body, RANGE_BYTES)

    def test_08_absolute_uppercase_scheme(self):
        target = "HTTP://127.0.0.1:%d/range.bin" % self.port
        response = self.request("GET", target)
        self.assertEqual(response.status, 200)

    def test_09_absolute_with_query(self):
        target = "http://127.0.0.1:%d/range.bin?x=1" % self.port
        response = self.request("GET", target)
        self.assertEqual(response.status, 200)
        self.assertEqual(response.body, RANGE_BYTES)

    def test_10_absolute_no_path_serves_index(self):
        target = "http://127.0.0.1:%d" % self.port
        response = self.request("GET", target)
        self.assertEqual(response.status, 200)
        self.assertIn(b"index fixture", response.body)

    def test_11_absolute_no_path_with_query(self):
        target = "http://127.0.0.1:%d?x=1" % self.port
        response = self.request("GET", target)
        self.assertEqual(response.status, 200)
        self.assertIn(b"index fixture", response.body)

    def test_12_absolute_head(self):
        target = "http://127.0.0.1:%d/range.bin" % self.port
        response = self.request("HEAD", target)
        self.assertEqual(response.status, 200)
        self.assertEqual(response.header("content-length"), "36")
        self.assertEqual(response.body, b"")

    def test_13_absolute_traversal_is_rejected(self):
        target = "http://127.0.0.1:%d/../etc/passwd" % self.port
        response = self.request("GET", target)
        self.assertIn(response.status, (400, 404))

    def test_14_trailing_space_version_still_requires_host(self):
        # Warm the static cache so the fast path is eligible.
        self.assertEqual(self.request("GET", "/range.bin").status, 200)
        response = self.request("GET", "/range.bin", version="HTTP/1.1 ", host=None)
        self.assertEqual(response.status, 400)

    def test_15_header_value_does_not_change_keepalive(self):
        # A User-Agent containing " HTTP/1.0" must not be mistaken for the
        # request-line version (which used to force Connection: close).
        self.assertEqual(self.request("GET", "/range.bin").status, 200)
        response = self.request(
            "GET", "/range.bin",
            [("User-Agent", "Mozilla HTTP/1.0")],
            close=False)
        self.assertEqual(response.status, 200)
        self.assertEqual((response.header("connection") or "").lower(), "keep-alive")


class TestChunkedAndExpect(ServerTestCase):
    server_config = {"Caching": "On", "EnablePost": "On", "MaxPostTransactionSize": 4 * 1024 * 1024}

    def _chunked_post(self, encoded_body, extra_headers=None, close=True):
        headers = [
            ("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY),
            ("Transfer-Encoding", "chunked"),
        ]
        headers.extend(extra_headers or [])
        return self.request("POST", "/formtest.html", headers, encoded_body, close=close)

    def assert_echo(self, response, value):
        self.assertEqual(response.status, 200)
        self.assertIn(b"GOT A POST USERNAME", response.body)
        self.assertIn(value.encode("latin-1"), response.body)

    def test_01_chunked_multipart_post(self):
        response = self._chunked_post(chunk_encode(multipart_body(value="chunkeduser"), [5, 7, 11]))
        self.assert_echo(response, "chunkeduser")

    def test_02_chunk_extension(self):
        body = multipart_body(value="extensionuser")
        encoded = ("5;ext=1\r\n" + body[:5].decode("latin-1") + "\r\n").encode("latin-1")
        encoded += chunk_encode(body[5:])
        self.assert_echo(self._chunked_post(encoded), "extensionuser")

    def test_03_chunked_with_trailers(self):
        body = multipart_body(value="traileruser")
        encoded = chunk_encode(body)
        encoded = encoded[:-len(b"0\r\n\r\n")] + b"0\r\nX-Pentest-Trailer: yes\r\n\r\n"
        self.assert_echo(self._chunked_post(encoded), "traileruser")

    def test_04_header_split_across_writes(self):
        connection = self.connect()
        try:
            body = chunk_encode(multipart_body(value="splituser"), [9])
            headers = (
                "POST /formtest.html HTTP/1.1\r\n"
                "Host: 127.0.0.1:%d\r\n"
                "Transfer-Encoding: chunked\r\n" % self.port
            ).encode("latin-1")
            connection.send(headers)
            time.sleep(0.05)
            rest = (
                "Content-Type: multipart/form-data; boundary=%s\r\n"
                "Connection: close\r\n\r\n" % MULTIPART_BOUNDARY
            ).encode("latin-1") + body
            connection.send(rest)
            self.assert_echo(connection.read_response("POST"), "splituser")
        finally:
            connection.close()

    def test_05_chunked_then_second_request_on_same_connection(self):
        connection = self.connect()
        try:
            body = chunk_encode(multipart_body(value="keepaliveuser"))
            connection.send(make_request(
                "POST", "/formtest.html",
                [("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY),
                 ("Transfer-Encoding", "chunked")],
                body, port=self.port))
            self.assert_echo(connection.read_response("POST"), "keepaliveuser")

            connection.send(make_request("GET", "/range.bin", [("Connection", "close")], port=self.port))
            response = connection.read_response("GET")
            self.assertEqual(response.status, 200)
            self.assertEqual(response.body, RANGE_BYTES)
        finally:
            connection.close()

    def test_06_expect_continue_chunked(self):
        connection = self.connect()
        try:
            body = chunk_encode(multipart_body(value="expectchunked"))
            connection.send(make_request(
                "POST", "/formtest.html",
                [("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY),
                 ("Transfer-Encoding", "chunked"),
                 ("Expect", "100-continue"),
                 ("Connection", "close")],
                b"", port=self.port))
            interim = connection.read_response("POST", skip_interim=False)
            self.assertEqual(interim.status, 100)
            connection.send(body)
            self.assert_echo(connection.read_response("POST"), "expectchunked")
        finally:
            connection.close()

    def test_07_expect_continue_content_length(self):
        connection = self.connect()
        try:
            body = multipart_body(value="expectlength")
            connection.send(make_request(
                "POST", "/formtest.html",
                [("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY),
                 ("Content-Length", str(len(body))),
                 ("Expect", "100-continue"),
                 ("Connection", "close")],
                b"", port=self.port))
            interim = connection.read_response("POST", skip_interim=False)
            self.assertEqual(interim.status, 100)
            connection.send(body)
            self.assert_echo(connection.read_response("POST"), "expectlength")
        finally:
            connection.close()

    def test_08_body_sent_with_expect_headers(self):
        body = multipart_body(value="samewrite")
        response = self.request(
            "POST", "/formtest.html",
            [("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY),
             ("Content-Length", str(len(body))),
             ("Expect", "100-continue")],
            body)
        self.assert_echo(response, "samewrite")

    def test_09_unknown_expect(self):
        response = self.request("POST", "/formtest.html", [("Expect", "banana"), ("Content-Length", "0")])
        self.assertEqual(response.status, 417)

    def test_10_expect_without_host(self):
        response = self.request(
            "POST", "/formtest.html",
            [("Transfer-Encoding", "chunked"), ("Expect", "100-continue")],
            b"", host=None)
        self.assertEqual(response.status, 400)

    def test_11_chunked_and_content_length_are_rejected(self):
        response = self.request(
            "POST", "/formtest.html",
            [("Transfer-Encoding", "chunked"), ("Content-Length", "5")],
            b"0\r\n\r\n")
        self.assertEqual(response.status, 400)

    def test_12_malformed_chunk_size(self):
        response = self._chunked_post(b"ZZ\r\n")
        self.assertEqual(response.status, 400)

    def test_13_empty_chunked_body(self):
        response = self._chunked_post(b"0\r\n\r\n")
        self.assertEqual(response.status, 200)
        self.assertNotIn(b"GOT A POST USERNAME", response.body)

    def test_14_unsupported_transfer_coding(self):
        response = self.request(
            "POST", "/formtest.html",
            [("Transfer-Encoding", "gzip, chunked")],
            b"0\r\n\r\n")
        self.assertEqual(response.status, 501)

    def test_16_part_content_type_with_boundary_does_not_reset_items(self):
        # A multipart part's own Content-Type/boundary must not call
        # createPOSTData() and wipe the fields registered before it.
        body = multipart_body(
            value="partctype",
            extra_part_headers=['Content-Type: multipart/mixed; boundary=INNER'],
        )
        response = self.request(
            "POST", "/formtest.html",
            [("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY),
             ("Content-Length", str(len(body)))],
            body)
        self.assert_echo(response, "partctype")

    def test_15_multipart_part_content_length_is_ignored(self):
        # A Content-Length line inside a multipart part header must not override
        # the request's own body length.
        body = multipart_body(
            value="partlength",
            extra_part_headers=['Content-Length: 999'],
        )
        response = self.request(
            "POST", "/formtest.html",
            [("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY),
             ("Content-Length", str(len(body)))],
            body)
        self.assert_echo(response, "partlength")


class TestStrictHeaderSyntax(ServerTestCase):
    """Header lines another HTTP parser could read differently must be refused,
    otherwise a body is taken for the next request (request smuggling)."""

    SMUGGLED = b"GET /text.txt HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"

    def assert_refused(self, first_request):
        connection = self.connect()
        try:
            connection.send(first_request)
            time.sleep(0.2)  # its body arrives separately, as from a proxy
            try:
                connection.send(self.SMUGGLED)
            except OSError:
                pass
            response = connection.read_response()
            self.assertEqual(response.status, 400, first_request)
            self.assertNotIn(b"plain text fixture", response.body)
        finally:
            connection.close()

    def test_01_malformed_field_lines(self):
        for method, target in (("GET", "/range.bin"), ("POST", "/formtest.html")):
            for line in (
                b"Content-Length : 40",
                b"Content-Length\t: 40",
                b"Transfer-Encoding : chunked",
                b"X-Test: a\r\n Content-Length: 40",
                b"X-Test: a\rContent-Length: 40",
                b"no colon in this line",
                b": empty name",
            ):
                with self.subTest(method=method, line=line):
                    self.assert_refused(("%s %s HTTP/1.1\r\nHost: x\r\n" % (method, target)).encode() + line + b"\r\n\r\n")

    def test_02_chunk_size_followed_by_garbage(self):
        for size in (b"0x5", b"5zz", b"5_"):
            with self.subTest(size=size):
                self.assert_refused(
                    b"POST /formtest.html HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n" + size + b"\r\n\r\n"
                )

    def test_05_one_chunk_per_packet(self):
        # The end of a packet between two chunks used to be a malformed chunk size
        body = multipart_body()
        connection = self.connect()
        try:
            connection.send(make_request("POST", "/formtest.html", [
                ("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY),
                ("Transfer-Encoding", "chunked")], port=self.port))
            for start in range(0, len(body), 40):
                time.sleep(0.05)
                connection.send(chunk_encode(body[start:start + 40]).replace(b"0\r\n\r\n", b""))
            time.sleep(0.05)
            connection.send(b"0\r\n\r\n")
            self.assertEqual(connection.read_response().status, 200)
        finally:
            connection.close()

    def test_03_nul_does_not_hide_a_body_from_the_fast_path(self):
        self.assertEqual(self.request("GET", "/range.bin").status, 200)  # now cached
        connection = self.connect()
        try:
            connection.send(b"GET /range.bin HTTP/1.1\r\nHost: x\r\nX-Test: \0\r\nContent-Length: %d\r\n\r\n" % len(self.SMUGGLED))
            connection.read_response()
            time.sleep(0.2)
            with self.assertRaises(OSError):
                connection.send(self.SMUGGLED)
                connection.read_response()
        finally:
            connection.close()

    def test_04_unusual_but_valid_lines(self):
        response = self.request("GET", "/range.bin", [("X-Empty", ""), ("X-Colons", "a:b : c")])
        self.assertEqual(response.status, 200)


class TestRequestsInPieces(ServerTestCase):
    """How a request is split into packets must not change what it means."""
    server_binary = TESTSERVICE_BINARY

    def _connect_without_delay(self):
        connection = self.connect()
        connection.socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        return connection

    def _send_split_everywhere(self, request, expected):
        connection = self._connect_without_delay()
        try:
            for position in range(1, len(request)):
                connection.send(request[:position])
                time.sleep(0.002)
                connection.send(request[position:])
                # A wrongly framed request also shows up as a wrong answer to the next one on this connection
                response = connection.read_response("POST")
                self.assertEqual((response.status, response.body), (200, expected),
                                 "split after %r" % request[:position][-24:])
        finally:
            connection.close()

    def _multipart_request(self, framing, body):
        return make_request("POST", "/echo.html?a=1", [
            ("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY)] + framing,
            body, port=self.port)

    def test_01_content_length_body(self):
        body = multipart_body(field="b", value="line one\r\n\r\nline two")
        request = self._multipart_request([("Content-Length", str(len(body)))], body)
        self._send_split_everywhere(request, b"a=[1] b=[line one\r\n\r\nline two]")

    def test_02_chunked_body(self):
        body = multipart_body(field="b", value="value")
        encoded = chunk_encode(body, [5, 40, 11]).replace(b"0\r\n\r\n", b"0\r\nX-Trailer: 1\r\n\r\n")
        request = self._multipart_request([("Transfer-Encoding", "chunked")], encoded)
        self._send_split_everywhere(request, b"a=[1] b=[value]")

    def test_03_bare_line_feeds(self):
        body = multipart_body(field="b", value="value")
        head = self._multipart_request([("Content-Length", str(len(body)))], b"").replace(b"\r\n", b"\n")
        self._send_split_everywhere(head + body, b"a=[1] b=[value]")

    def test_04_one_byte_at_a_time(self):
        body = multipart_body(field="b", value="value")
        request = self._multipart_request([("Content-Length", str(len(body)))], body)
        connection = self._connect_without_delay()
        try:
            for position in range(len(request)):
                connection.send(request[position:position + 1])
                time.sleep(0.001)
            self.assertEqual(connection.read_response("POST").body, b"a=[1] b=[value]")
        finally:
            connection.close()

    def test_05_body_is_not_served_as_a_request(self):
        # The LF of the CRLF before Content-Length arriving on its own used to hide that header
        smuggled = make_request("GET", "/style.css", port=self.port)
        connection = self._connect_without_delay()
        try:
            connection.send(b"POST /echo.html HTTP/1.1\r\nHost: x\r")
            time.sleep(0.05)
            connection.send(("\nContent-Length: %d\r\n\r\n" % len(smuggled)).encode("latin-1"))
            time.sleep(0.05)
            connection.send(smuggled)
            self.assertEqual(connection.read_response("POST").body, b"a=[] b=[]")
            connection.send(make_request("GET", "/echo.html?a=next", port=self.port))
            self.assertEqual(connection.read_response("GET").body, b"a=[next] b=[]")
        finally:
            connection.close()

    def _cpu_seconds(self):
        with open("/proc/%d/stat" % self.server.process.pid, encoding="latin-1") as stat:
            fields = stat.read().rsplit(")", 1)[1].split()
        return (int(fields[11]) + int(fields[12])) / 100.0

    @unittest.skipIf(VALGRIND_LOG_DIR, "measures time")
    def test_06_small_packets_do_not_rescan_the_body(self):
        size = 3 * 1024 * 1024
        for framing in ("Content-Length: %d\r\n\r\n" % (size + 500),
                        "Transfer-Encoding: chunked\r\n\r\n"):
            connection = self._connect_without_delay()
            try:
                connection.send(("POST /echo.html HTTP/1.1\r\nHost: x\r\n" + framing).encode("latin-1"))
                chunked = framing.startswith("Transfer")
                connection.send(b"4\r\nabcd\r\n" * (size // 9) if chunked else b"x" * size)
                time.sleep(0.5)
                before = self._cpu_seconds()
                for _ in range(500):
                    connection.send(b"1\r\nx\r\n" if chunked else b"x")
                    time.sleep(0.001)
                if chunked:
                    connection.send(b"0\r\n\r\n")
                self.assertEqual(connection.read_response("POST").status, 200)
                self.assertLess(self._cpu_seconds() - before, 0.5, framing)
            finally:
                connection.close()


class TestPipelinedRequests(ServerTestCase):
    """Requests sent without waiting for the answers are all answered, in order, and never mixed up."""
    server_binary = TESTSERVICE_BINARY
    server_config = {"Timeout": 2}

    def _get(self, value, headers=None):
        return make_request("GET", "/echo.html?a=%s" % value, headers, port=self.port)

    def _post(self, value, chunked=False, body=None):
        body = body if body is not None else multipart_body(field="b", value=value)
        framing = ("Transfer-Encoding", "chunked") if chunked else ("Content-Length", str(len(body)))
        if chunked:
            body = chunk_encode(body, [7, 50]).replace(b"0\r\n\r\n", b"0\r\nX-Trailer: 1\r\n\r\n")
        return make_request("POST", "/echo.html", [
            ("Content-Type", "multipart/form-data; boundary=%s" % MULTIPART_BOUNDARY), framing], body, port=self.port)

    def _connect(self):
        connection = self.connect()
        connection.socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        return connection

    def _assert_answers(self, connection, bodies):
        for number, body in enumerate(bodies):
            response = connection.read_response("GET")
            self.assertEqual((response.status, response.body), (200, body), "answer %d" % number)

    def _assert_closed(self, connection):
        try:
            self.assertEqual(connection.socket.recv(65536), b"")
        except ConnectionResetError:
            pass
        self.assertEqual(connection.buffer, b"")

    def test_01_more_requests_than_fit_the_buffer(self):
        connection = self._connect()
        try:
            connection.send(b"".join(self._get(number) for number in range(400)))
            self._assert_answers(connection, [b"a=[%d] b=[]" % number for number in range(400)])
        finally:
            connection.close()

    def test_02_bodies_do_not_leak_into_each_other(self):
        # The same boundary everywhere : a parser reading past a body would find more parts of the same form
        requests = [self._post("one"), self._post("two", chunked=True), self._get("three"), self._post("four"),
                    self._post("five"), self._post("six", chunked=True), self._post("seven", chunked=True), self._get("8")]
        expected = [b"a=[] b=[one]", b"a=[] b=[two]", b"a=[three] b=[]", b"a=[] b=[four]",
                    b"a=[] b=[five]", b"a=[] b=[six]", b"a=[] b=[seven]", b"a=[8] b=[]"]
        connection = self._connect()
        try:
            for _ in range(5):
                connection.send(b"".join(requests))
                self._assert_answers(connection, expected)
        finally:
            connection.close()

    def test_03_split_at_every_byte(self):
        payload = self._post("x", chunked=True) + self._post("y") + self._get("z")
        expected = [b"a=[] b=[x]", b"a=[] b=[y]", b"a=[z] b=[]"]
        connection = self._connect()
        try:
            for position in range(1, len(payload)):
                connection.send(payload[:position])
                time.sleep(0.002)
                connection.send(payload[position:])
                self._assert_answers(connection, expected)
        finally:
            connection.close()

    def test_04_large_uploads_back_to_back(self):
        # Larger than the first buffer , and the last piece of a chunked body arrives with whatever follows it
        connection = self._connect()
        connection.socket.settimeout(20)
        try:
            large = multipart_body(field="c", value="v" * 1500000)
            payload = b"".join((self._post("", body=large, chunked=True), self._get("1"),
                                self._post("", body=large), self._get("2"), self._post("3")))
            connection.send(payload)
            self._assert_answers(connection, [b"a=[] b=[]", b"a=[1] b=[]", b"a=[] b=[]", b"a=[2] b=[]", b"a=[] b=[3]"])
        finally:
            connection.close()

    def test_05_static_and_dynamic_mixed(self):
        # The epoll fast path answers cached files and hands the rest of the connection to a worker
        style = make_request("GET", "/style.css", port=self.port)
        css = self.request("GET", "/style.css").body
        connection = self._connect()
        try:
            connection.send(style + style + self._get(1) + style + make_request("HEAD", "/style.css", port=self.port) + self._get(2))
            self._assert_answers(connection, [css, css, b"a=[1] b=[]", css])
            self.assertEqual(connection.read_response("HEAD").status, 200)
            self._assert_answers(connection, [b"a=[2] b=[]"])
        finally:
            connection.close()

    def test_06_second_request_still_arriving(self):
        second = self._get(2)
        connection = self._connect()
        try:
            connection.send(self._get(1) + second[:20])
            self._assert_answers(connection, [b"a=[1] b=[]"])
            connection.send(second[20:])
            self._assert_answers(connection, [b"a=[2] b=[]"])
        finally:
            connection.close()

    def test_07_nothing_is_answered_after_the_last_request(self):
        smuggled = self._get("smuggled")
        for last in (self._get(1, [("Connection", "close")]),
                     self._get(1, [("Content-Length", str(len(smuggled)))])):  # the body of a GET is not a request
            connection = self._connect()
            try:
                connection.send(last + smuggled)
                self._assert_answers(connection, [b"a=[1] b=[]"])
                self._assert_closed(connection)
            finally:
                connection.close()

    def test_08_error_ends_the_connection(self):
        connection = self._connect()
        try:
            connection.send(self._get(1) + b"GET /echo.html?a=2 HTTP/1.1\r\nContent-Length : 5\r\n\r\n" + self._get(3))
            self._assert_answers(connection, [b"a=[1] b=[]"])
            self.assertEqual(connection.read_response("GET").status, 400)
            self._assert_closed(connection)
        finally:
            connection.close()

    def test_09_line_break_after_a_body(self):
        # Old clients send one that Content-Length does not count , RFC 9112 2.2 wants it ignored
        for pause in (0, 0.05):
            connection = self._connect()
            try:
                for number in range(3):
                    connection.send(self._post(number) + b"\r")
                    time.sleep(pause)
                    connection.send(b"\n" + self._get(number))
                    self._assert_answers(connection, [b"a=[] b=[%d]" % number, b"a=[%d] b=[]" % number])
                connection.send(self._post("last") + b"\r\n")
                self._assert_answers(connection, [b"a=[] b=[last]"])
                self._assert_closed(connection)  # an idle connection that times out , not a bad request
            finally:
                connection.close()


class TestRequestDeadline(ServerTestCase):
    """Timeout is per packet. A whole request gets 4 of them , and more if its bytes keep coming at 500 per second."""
    server_config = {"Timeout": 1}

    def _drip(self, start, piece, interval, seconds):
        connection = self.connect()
        self.addCleanup(connection.close)
        connection.send(start)
        connection.socket.settimeout(interval)
        started = time.time()
        while time.time() - started < seconds:
            try:
                return connection, connection.socket.recv(65536), time.time() - started
            except socket.timeout:
                connection.send(piece)
        connection.socket.settimeout(5.0)
        return connection, None, seconds

    def test_01_dripping_header_is_given_up_on(self):
        _, answer, elapsed = self._drip(b"GET / HTTP/1.1\r\nHost: x\r\nX-Slow: ", b"a", 0.3, 12)
        self.assertIsNotNone(answer, "still being received after 12 seconds")
        self.assertIn(b" 408 ", answer.split(b"\n")[0])
        self.assertGreater(elapsed, 3)

    def test_02_slow_upload_is_not_cut_off(self):
        connection, answer, _ = self._drip(
            b"POST /formtest.html HTTP/1.1\r\nHost: x\r\nConnection: close\r\nContent-Length: 9000\r\n\r\n", b"x" * 300, 0.3, 7)
        self.assertIsNone(answer)
        connection.send(b"x" * 9000)
        self.assertEqual(connection.read_response("POST").status, 200)


class TestExpectAndSizeLimits(ServerTestCase):
    server_config = {"Caching": "On", "EnablePost": "On", "MaxPostTransactionSize": 512}

    def test_01_expect_oversized_content_length(self):
        connection = self.connect()
        try:
            connection.send(make_request(
                "POST", "/formtest.html",
                [("Content-Type", "text/plain"),
                 ("Content-Length", "1024"),
                 ("Expect", "100-continue"),
                 ("Connection", "close")],
                b"", port=self.port))
            response = connection.read_response("POST", skip_interim=False)
            self.assertEqual(response.status, 413)
        finally:
            connection.close()

    def test_02_oversized_chunk_declaration(self):
        connection = self.connect()
        try:
            connection.send(make_request(
                "POST", "/formtest.html",
                [("Content-Type", "text/plain"),
                 ("Transfer-Encoding", "chunked"),
                 ("Connection", "close")],
                b"400\r\n", port=self.port))
            response = connection.read_response("POST")
            self.assertEqual(response.status, 413)
        finally:
            connection.close()


class TestBodySizeLimit(ServerTestCase):
    LIMIT = 100000
    server_config = {"EnablePost": "On", "MaxPostTransactionSize": LIMIT}

    def test_01_limit_applies_to_the_body_alone(self):
        for size, status in ((self.LIMIT - 60, 200), (self.LIMIT, 200), (self.LIMIT + 1, 413)):
            response = self.request("POST", "/formtest.html", [("Content-Length", str(size))],
                                    b"x" * size if status == 200 else b"")
            self.assertEqual(response.status, status, size)

    def test_02_chunked(self):
        for size, status in ((self.LIMIT, 200), (self.LIMIT + 1, 413)):
            response = self.request("POST", "/formtest.html", [("Transfer-Encoding", "chunked")],
                                    chunk_encode(b"x" * size, [16384] * 7) if status == 200 else b"%x\r\n" % size)
            self.assertEqual(response.status, status, size)


if __name__ == "__main__":
    unittest.main(verbosity=2)
