"""What the services that keep their data next to their executable let out , and the pages that work on that data.

Each service runs from a copy of its folder in a temporary directory , so the real data/ is never touched.
"""

import json
import os
import re
import shutil
import subprocess
import tempfile
import time
import unittest
import urllib.request
import urllib.error
import http.cookiejar

from tests.harness import LIBRARY_DIR, REPO_ROOT, free_port

SERVICES = os.path.join(REPO_ROOT, "src", "Services")
CAPTCHA_WORD = "hello"
SOF = b"\xff\xd8\xff\xc0"
BROKEN_JPEGS = (SOF + b"\x00\x03\x08\xff\xd9",
                SOF + b"\x00\x11\x08\xff\xdc\xff\xdc\x03\x01\x22\x00\x02\x11\x01\x03\x11\x01\xff\xd9")


def multipart(fields):
    boundary = "ServicesTestBoundary"
    body = b""
    for name, value in fields.items():
        filename = ""
        if isinstance(value, tuple):
            filename = '; filename="%s"' % value[0]
            value = value[1]
        if isinstance(value, str):
            value = value.encode()
        body += ("--%s\r\nContent-Disposition: form-data; name=\"%s\"%s\r\n\r\n" % (boundary, name, filename)).encode()
        body += value + b"\r\n"
    body += ("--%s--\r\n" % boundary).encode()
    return body, "multipart/form-data; boundary=" + boundary


class Client:
    """A browser with its own cookies."""

    def __init__(self, port):
        self.base = "http://127.0.0.1:%u/" % port
        self.opener = urllib.request.build_opener(
            urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))

    def request(self, path, fields=None):
        request = urllib.request.Request(self.base + path)
        if fields is not None:
            request.data, content_type = multipart(fields)
            request.add_header("Content-Type", content_type)
        try:
            with self.opener.open(request, timeout=20) as response:
                return response.status, response.headers, response.read()
        except urllib.error.HTTPError as error:
            return error.code, error.headers, error.read()

    def text(self, path, fields=None):
        return self.request(path, fields)[2].decode("utf-8", "replace")


class ServiceTest(unittest.TestCase):
    service = None
    binary = None
    first_page = "index.html"
    environment = {}

    @classmethod
    def setUpClass(cls):
        if cls.service is None:
            raise unittest.SkipTest("base class")
        source = os.path.join(SERVICES, cls.service)
        if not os.path.exists(os.path.join(source, cls.binary)):
            raise unittest.SkipTest("%s is not built" % cls.binary)
        cls.temp_dir = tempfile.mkdtemp(prefix="ammarserver-services-")
        cls.folder = os.path.join(cls.temp_dir, "src", "Services", cls.service)
        cls.data = os.path.join(cls.folder, "data")
        os.makedirs(cls.data)
        shutil.copy(os.path.join(source, cls.binary), cls.folder)
        source_data = os.path.join(source, "data")
        for name in os.listdir(source_data) if os.path.isdir(source_data) else []:
            path = os.path.join(source_data, name)
            if os.path.isfile(path):
                shutil.copy(path, cls.data)
        cls.prepare()
        cls.start()

    @classmethod
    def prepare(cls):
        pass

    @classmethod
    def start(cls):
        cls.port = free_port()
        cls.log = open(os.path.join(cls.temp_dir, "service.log"), "ab")
        cls.process = subprocess.Popen(
            [os.path.join(cls.folder, cls.binary), "-p", str(cls.port), "-bind", "127.0.0.1", "--nobanlist"],
            cwd=cls.temp_dir, stdout=cls.log, stderr=cls.log,
            env=dict(os.environ, LD_LIBRARY_PATH=LIBRARY_DIR, **cls.environment))
        for _ in range(100):
            try:
                if Client(cls.port).request(cls.first_page)[0] == 200:
                    return
            except OSError:
                pass
            time.sleep(0.1)
        raise RuntimeError("%s did not start , see %s" % (cls.binary, cls.log.name))

    @classmethod
    def stop(cls):
        cls.process.terminate()
        try:
            cls.process.wait(10)
        except subprocess.TimeoutExpired:
            cls.process.kill()
            cls.process.wait()
        cls.log.close()

    @classmethod
    def tearDownClass(cls):
        cls.stop()
        shutil.rmtree(cls.temp_dir, ignore_errors=True)

    def assertNothingLeaks(self, secrets):
        """No file under data/ that holds one of the secrets can be downloaded by its path."""
        client = Client(self.port)
        checked = 0
        for folder, _, files in os.walk(self.data):
            for name in files:
                path = os.path.join(folder, name)
                with open(path, "rb") as opened:
                    content = opened.read()
                if not any(secret.encode() in content for secret in secrets):
                    continue
                checked += 1
                relative = os.path.relpath(path, self.data)
                for url in (relative, "data/" + relative, "../data/" + relative, "%2e%2e/data/" + relative):
                    status, _, body = client.request(url)
                    self.assertNotEqual(status, 200, url)
                    for secret in secrets:
                        self.assertNotIn(secret.encode(), body, url)
        self.assertGreater(checked, 0)


class AvailabilityTest(ServiceTest):
    service = "Availability"
    binary = "availability"

    def test_poll(self):
        client = Client(self.port)
        for name, kind in (("style.css", "css"), ("poll.js", "javascript"), ("", "html")):
            status, headers, body = client.request(name)
            self.assertEqual((status, bool(body)), (200, True), name)
            self.assertIn(kind, headers["Content-Type"])

        created = client.text("createPoll.html", {"title": "Dinner", "optionDate0": "2027-01-02", "optionDate1": "2027-01-03"})
        poll, owner = re.search(r"poll=(\w+)&owner=([\w-]+)", created).groups()
        self.assertNothingLeaks([owner])

        client.text("submitVote.html", {"poll": poll, "name": "Bob", "vote0": "1", "vote1": "0"})
        self.assertIn("Bob", client.text("vote.html?poll=" + poll))
        self.assertIn("Bob", client.text("manage.html?poll=%s&owner=%s" % (poll, owner)))
        self.assertNotIn("Bob", client.text("manage.html?poll=%s&owner=wrong" % poll))
        self.assertNotIn("<script>", client.text("submitVote.html", {"poll": "<script>", "name": "\"><script>"}))


class ShareTexTest(ServiceTest):
    service = "ShareTex"
    binary = "sharetex"

    @classmethod
    def prepare(cls):
        os.makedirs(os.path.join(cls.data, "db"))
        os.makedirs(os.path.join(cls.data, "projects"))
        # Stands in for LaTeX : a document compiles unless it says "broken"
        tools = os.path.join(cls.temp_dir, "tools")
        os.makedirs(tools)
        with open(os.path.join(tools, "pdflatex"), "w", encoding="utf-8") as script:
            script.write("#!/bin/sh\ngrep -q broken main.tex && exit 1\ncp main.tex main.pdf\n")
        os.chmod(os.path.join(tools, "pdflatex"), 0o755)
        cls.environment = {"PATH": tools + ":" + os.environ["PATH"]}

    def test_empty_files_and_failed_compiles(self):
        bob = Client(self.port)
        bob.text("doSignup.html", {"username": "bob", "password": "secret3"})
        project = re.search(r"project=(\w+)", bob.text("createProject.html", {"title": "Drafts"})).group(1)
        files = os.path.join(self.data, "projects", project, "files")

        def save(name, version, **fields):
            return bob.text("saveFileContent.html", dict(fields, project=project, file=name, baseVersion=version))

        bob.text("newFile.html", {"project": project, "relativePath": "chapter.tex"})
        self.assertEqual(os.path.getsize(os.path.join(files, "chapter.tex")), 0)
        self.assertEqual(save("chapter.tex", "1", content="something"), "2 0")
        self.assertEqual(save("chapter.tex", "2"), "0 0")  # no content field at all : nothing to save
        self.assertEqual(os.path.getsize(os.path.join(files, "chapter.tex")), len("something"))
        self.assertEqual(save("chapter.tex", "2", content=""), "3 0")
        self.assertEqual(os.path.getsize(os.path.join(files, "chapter.tex")), 0)

        self.assertEqual(save("main.tex", "1", content="fine"), "2 0")
        self.assertIn("###OK main_v1.pdf###", bob.text("compile.html", {"project": project}))
        self.assertEqual(save("main.tex", "2", content="broken"), "3 0")
        self.assertIn("###FAIL###", bob.text("compile.html", {"project": project}))
        self.assertFalse(os.path.exists(os.path.join(files, "main_v2.pdf")))
        self.assertEqual(bob.request("pdf.html?project=%s&v=1" % project)[2], b"fine")

    def test_private_project(self):
        alice, mallory = Client(self.port), Client(self.port)
        self.assertIn("dashboard", alice.text("doSignup.html", {"username": "alice", "password": "secret1"}))
        self.assertIn("dashboard", mallory.text("doSignup.html", {"username": "mallory", "password": "secret2"}))
        project = re.search(r"project=(\w+)", alice.text("createProject.html", {"title": "Private"})).group(1)
        self.assertEqual(alice.text("saveFileContent.html", {"project": project, "file": "main.tex",
                                                              "baseVersion": "1", "content": "unpublished"}), "2 0")
        self.assertIn("unpublished", alice.text("editor.html?project=" + project))
        self.assertNotIn("unpublished", mallory.text("editor.html?project=" + project))
        with open(os.path.join(self.data, "db", "users.db"), encoding="utf-8") as users:
            password_hash = users.read().split("\n")[2]
        self.assertNothingLeaks([password_hash, "unpublished"])

        pdf = b"%PDF-1.5 unpublished"
        with open(os.path.join(self.data, "projects", project, "files", "main_v3.pdf"), "wb") as output:
            output.write(pdf)
        status, headers, body = alice.request("pdf.html?project=%s&v=3" % project)
        self.assertEqual((status, body), (200, pdf))
        self.assertIn("pdf", headers["Content-Type"])
        self.assertEqual(mallory.request("pdf.html?project=%s&v=3" % project)[0], 403)
        self.assertEqual(Client(self.port).request("pdf.html?project=%s&v=3" % project)[0], 403)

        for name in ("style.css", "editor.js", ""):
            self.assertEqual(alice.request(name)[0], 200, name)
        self.assertNotIn("<script>", mallory.text("newFile.html", {"project": "\"><script>", "relativePath": "x"}))


class HabChanTest(ServiceTest):
    service = "HabChan"
    binary = "habchan"

    @classmethod
    def prepare(cls):
        for board in ("b", "g"):
            os.makedirs(os.path.join(cls.data, "board", board))
        captcha = os.path.join(cls.temp_dir, "src", "AmmCaptcha")
        os.makedirs(captcha)
        shutil.copy(os.path.join(REPO_ROOT, "src", "AmmCaptcha", "font.ppm"), captcha)
        with open(os.path.join(captcha, "ourDictionaryCaptcha.txt"), "w", encoding="utf-8") as dictionary:
            dictionary.write((CAPTCHA_WORD + "\n") * 4)

    def post(self, client, board, thread, **fields):
        page = client.text("threadIndexView.html?board=" + board)
        token = re.search(r'name="csrftoken" value="([^"]*)"', page).group(1)
        captcha = re.search(r"captcha.jpg\?id=(\d+)", page).group(1)
        client.request("captcha.jpg?id=" + captcha)  # the word is picked when the picture is made
        values = {"board": board, "replythread": thread, "csrftoken": token, "captchaID": captcha,
                  "captcha": CAPTCHA_WORD, "name": "tester", "postpassword": "opensesame"}
        values.update(fields)
        answer = client.text("postReceiver.html", values)
        found = re.search(r"thread=(\w+)", answer)
        self.assertIsNotNone(found, answer)
        return found.group(1)

    def test_board(self):
        client = Client(self.port)
        with open(os.path.join(REPO_ROOT, "public_html", "captcha.jpg"), "rb") as picture:
            jpeg = picture.read()
        first = self.post(client, "b", "new", s="On b", message="message on b", imagefile=("a.jpg", jpeg))
        second = self.post(client, "g", "new", s="On g", message="message on g")
        self.assertIn("message on b", client.text("threadView.html?board=b&thread=" + first))
        self.assertIn("message on g", client.text("threadView.html?board=g&thread=" + second))

        images = re.findall(r'(image\.html\?[^"]+)', client.text("threadView.html?board=b&thread=" + first))
        self.assertEqual(len(images), 2)
        for image in images:
            status, headers, body = client.request(image)
            self.assertEqual((status, body[:2]), (200, b"\xff\xd8"), image)
            self.assertIn("image/", headers["Content-Type"])
        self.assertEqual(client.request("empty.png")[0], 200)
        self.assertNothingLeaks(["opensesame"])
        for name in ("header_0", "status.ini", "image_/../header_0", "image_0.jpg/../header_0"):
            self.assertNotIn("opensesame", client.text("image.html?board=b&thread=%s&file=%s" % (first, name)))

        victim = os.path.join(self.data, "victim.txt")
        with open(victim, "w", encoding="utf-8") as output:
            output.write("still here")
        reply = {"board": "b", "thread": first, "postindex": "1", "postpassword": "opensesame"}
        self.post(client, "b", first, message="a reply",
                  name="x)\nimagename(a.jpg)\nimagecached(../../../victim.txt)\nop(y")
        type(self).stop()
        type(self).start()
        client = Client(self.port)
        self.assertIn("a reply", client.text("threadView.html?board=b&thread=" + first))

        self.assertIn("wrong password", client.text("deletePost.html", dict(reply, postpassword="no")))
        self.assertIn("Post deleted", client.text("deletePost.html", reply))
        self.assertNotIn("a reply", client.text("threadView.html?board=b&thread=" + first))
        self.assertTrue(os.path.exists(victim))
        self.assertIn("multipart/form-data", re.search(r'<form action="deletePost.html"[^>]*>',
                      client.text("threadView.html?board=b&thread=" + first)).group(0))
        # Pictures that libjpeg gives up on : it used to exit() , taking the service with it
        for broken in BROKEN_JPEGS:
            self.post(client, "b", first, message="broken picture", imagefile=("a.jpg", broken))
        self.assertIsNone(self.process.poll())

        self.assertIn("Thread deleted", client.text("deletePost.html", dict(reply, postindex="0")))
        self.assertEqual([name for name in os.listdir(os.path.join(self.data, "board", "b", first))
                          if name.startswith(("image_", "thumb_"))], [])


class SuperMarketTest(ServiceTest):
    service = "SuperMarket"
    binary = "supermarket"
    first_page = "go.php"

    @classmethod
    def prepare(cls):
        os.makedirs(os.path.join(cls.temp_dir, "public_html"))

    def test_cart(self):
        client = Client(self.port)
        cart = "go.php?i=0123abcd"
        name = "</script><script>alert(1)</script>"
        items = json.loads(client.text(cart, {"a": "add", "n": name}))["items"]
        item = [item for item in items if item["n"] == name][0]["id"]
        self.assertNotIn("<script>alert(1)", client.text(cart))

        with open(os.path.join(REPO_ROOT, "public_html", "captcha.jpg"), "rb") as picture:
            answer = json.loads(client.text(cart, {"a": "img", "id": item, "f": ("a.jpg", picture.read())}))
        self.assertNotIn("error", answer)
        photo = client.request("%s&img=%s" % (cart, item))[2]
        self.assertEqual(photo[:2], b"\xff\xd8")
        for broken in BROKEN_JPEGS:
            self.assertIn("error", json.loads(client.text(cart, {"a": "img", "id": item, "f": ("a.jpg", broken)})))
        self.assertEqual(client.request("%s&img=%s" % (cart, item))[2], photo)
        self.assertIsNone(self.process.poll())


if __name__ == "__main__":
    unittest.main()
