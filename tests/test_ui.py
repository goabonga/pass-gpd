#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Chris <goabonga@pm.me>

"""Drive the pass-gpd interface in a pseudo-terminal: python3 test_ui.py BINARY."""

import base64
import codecs
import fcntl
import hashlib
import hmac
import os
import pty
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time
import unittest
import urllib.error
import urllib.request

BINARY = os.path.abspath(sys.argv.pop(1)) if len(sys.argv) > 1 else "build/pass-gpd"
VERSION = subprocess.run([BINARY, "--version"], capture_output=True,
                         check=True).stdout.strip()


class Screen:
    """Just enough of a terminal to know what is on the screen: the text of
    the cells, without the colours."""

    def __init__(self, rows, columns):
        self.rows, self.columns = rows, columns
        self.grid = [[" "] * columns for _ in range(rows)]
        self.y = self.x = 0
        self.top, self.bottom = 0, rows - 1
        self.saved = (0, 0)
        self.last = " "
        self.state, self.sequence = "text", ""
        self.decoder = codecs.getincrementaldecoder("utf-8")("replace")

    def text(self):
        return "\n".join("".join(row) for row in self.grid)

    def blank(self):
        return [" "] * self.columns

    def scroll_up(self, n=1, top=None):
        top = self.top if top is None else top
        for _ in range(n):
            del self.grid[top]
            self.grid.insert(self.bottom, self.blank())

    def scroll_down(self, n=1, top=None):
        top = self.top if top is None else top
        for _ in range(n):
            del self.grid[self.bottom]
            self.grid.insert(top, self.blank())

    def linefeed(self):
        if self.y == self.bottom:
            self.scroll_up()
        elif self.y < self.rows - 1:
            self.y += 1

    def put(self, char):
        if self.x >= self.columns:
            self.x = 0
            self.linefeed()
        self.grid[self.y][self.x] = char
        self.last = char
        self.x += 1

    def feed(self, data):
        for char in self.decoder.decode(data):
            getattr(self, "on_" + self.state)(char)

    def on_text(self, c):
        if c == "\x1b":
            self.state = "escape"
        elif c == "\r":
            self.x = 0
        elif c == "\n":
            self.linefeed()
        elif c == "\b":
            self.x = max(0, min(self.x, self.columns) - 1)
        elif c == "\t":
            self.x = min(self.columns - 1, (self.x // 8 + 1) * 8)
        elif c >= " ":
            self.put(c)

    def on_escape(self, c):
        self.state, self.sequence = "text", ""
        if c == "[":
            self.state = "csi"
        elif c == "]":
            self.state = "osc"
        elif c in "()*+":
            self.state = "charset"
        elif c == "M":
            if self.y == self.top:
                self.scroll_down()
            elif self.y > 0:
                self.y -= 1
        elif c == "7":
            self.saved = (self.y, self.x)
        elif c == "8":
            self.y, self.x = self.saved

    def on_charset(self, c):
        self.state = "text"

    def on_osc(self, c):
        if c == "\x07":
            self.state = "text"
        elif c == "\x1b":
            self.state = "escape"

    def on_csi(self, c):
        if not "\x40" <= c <= "\x7e":
            self.sequence += c
            return
        self.state = "text"
        private = self.sequence[:1] in ("?", ">", "<", "=")
        fields = (self.sequence[1:] if private else self.sequence).split(";")
        args = [int(f) if f.isdigit() else 0 for f in fields]
        self.sequence = ""
        if private:
            return
        n = max(1, args[0])
        x = min(self.x, self.columns - 1)
        row = self.grid[self.y]
        if c in "Hf":
            self.y = min(self.rows - 1, max(1, args[0]) - 1)
            self.x = min(self.columns - 1, max(1, args[1] if len(args) > 1 else 1) - 1)
        elif c == "d":
            self.y = min(self.rows - 1, n - 1)
        elif c in "G`":
            self.x = min(self.columns - 1, n - 1)
        elif c == "A":
            self.y = max(0, self.y - n)
        elif c == "B":
            self.y = min(self.rows - 1, self.y + n)
        elif c == "C":
            self.x = min(self.columns - 1, x + n)
        elif c == "D":
            self.x = max(0, x - n)
        elif c == "K":
            if args[0] == 0:
                row[x:] = [" "] * (self.columns - x)
            elif args[0] == 1:
                row[:x + 1] = [" "] * (x + 1)
            else:
                self.grid[self.y] = self.blank()
        elif c == "J":
            if args[0] == 0:
                row[x:] = [" "] * (self.columns - x)
                for y in range(self.y + 1, self.rows):
                    self.grid[y] = self.blank()
            elif args[0] == 1:
                for y in range(self.y):
                    self.grid[y] = self.blank()
                row[:x + 1] = [" "] * (x + 1)
            else:
                self.grid = [self.blank() for _ in range(self.rows)]
        elif c == "r":
            self.top = max(1, args[0]) - 1
            self.bottom = (args[1] if len(args) > 1 and args[1] else self.rows) - 1
            self.y = self.x = 0
        elif c == "L":
            if self.top <= self.y <= self.bottom:
                self.scroll_down(n, self.y)
        elif c == "M":
            if self.top <= self.y <= self.bottom:
                self.scroll_up(n, self.y)
        elif c == "S":
            self.scroll_up(n)
        elif c == "T":
            self.scroll_down(n)
        elif c == "@":
            row[x:] = ([" "] * n + row[x:])[:self.columns - x]
        elif c == "P":
            row[x:] = (row[x + n:] + [" "] * n)[:self.columns - x]
        elif c == "X":
            row[x:x + n] = [" "] * len(row[x:x + n])
        elif c == "b":
            for _ in range(n):
                self.put(self.last)


def quiet(*args, env, **kwargs):
    return subprocess.run(args, env=env, check=True, stdin=subprocess.DEVNULL,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                          **kwargs)


class Keyring:
    """A temporary GNUPGHOME with an unprotected key, whose agent never shows a
    pinentry of its own; never the user's keyring."""

    def __init__(self, agent="allow-loopback-pinentry\npinentry-program /bin/false\n"):
        self.root = tempfile.mkdtemp(prefix="pass-gpd-ui-")
        self.gnupg = os.path.join(self.root, "gnupg")
        os.mkdir(self.gnupg, 0o700)
        self.env = {
            "PATH": os.environ.get("PATH", "/usr/bin:/bin"),
            "HOME": self.root,
            "GNUPGHOME": self.gnupg,
            "GPG_TTY": "/dev/null",
            "GIT_CONFIG_GLOBAL": "/dev/null",
            "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_CEILING_DIRECTORIES": self.root,
            "GIT_AUTHOR_NAME": "Test",
            "GIT_AUTHOR_EMAIL": "test@example.org",
            "GIT_COMMITTER_NAME": "Test",
            "GIT_COMMITTER_EMAIL": "test@example.org",
        }
        self.agent("allow-loopback-pinentry\npinentry-program /bin/false\n")
        quiet("gpg", "--batch", "--pinentry-mode", "loopback", "--passphrase", "",
              "--quick-gen-key", "Alice <alice@example.org>", "default", "default",
              "never", env=self.env)
        # Bob's key is protected by a passphrase, which is never cached.
        quiet("gpg", "--batch", "--pinentry-mode", "loopback", "--passphrase",
              "bobpass", "--quick-gen-key", "Bob <bob@example.org>", "default",
              "default", "never", env=self.env)
        self.agent(agent + "default-cache-ttl 0\nmax-cache-ttl 0\n")

    def agent(self, conf):
        """Writes gpg-agent.conf and restarts the agent so that it reads it."""
        with open(os.path.join(self.gnupg, "gpg-agent.conf"), "w") as f:
            f.write(conf)
        subprocess.run(["gpgconf", "--homedir", self.gnupg, "--kill", "gpg-agent"],
                       env=self.env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)

    def store(self, entries, git=True, recipient="alice@example.org"):
        """A new store holding entries ({name: text}) encrypted for recipient."""
        store = tempfile.mkdtemp(prefix="store-", dir=self.root)
        with open(os.path.join(store, ".gpg-id"), "w") as f:
            f.write(recipient + "\n")
        for name, text in entries.items():
            path = os.path.join(store, name + ".gpg")
            os.makedirs(os.path.dirname(path), exist_ok=True)
            self.encrypt(text, path, recipient)
        if git:
            quiet("git", "-C", store, "init", "-q", env=self.env)
        return store

    def encrypt(self, text, path, recipient="alice@example.org"):
        subprocess.run(["gpg", "--batch", "--yes", "--trust-model", "always", "-e",
                        "-r", recipient, "-o", path], input=text.encode(),
                       env=self.env, check=True, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)

    def decrypt(self, path):
        return subprocess.run(["gpg", "--batch", "-q", "--pinentry-mode", "loopback",
                               "--passphrase", "bobpass", "-d", path], env=self.env,
                              check=True, capture_output=True).stdout.decode()

    def close(self):
        subprocess.run(["gpgconf", "--homedir", self.gnupg, "--kill", "all"],
                       env=self.env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)
        shutil.rmtree(self.root, ignore_errors=True)


KEYRING = None


def setUpModule():
    global KEYRING
    KEYRING = Keyring()


def tearDownModule():
    KEYRING.close()


ENTRIES = {
    "email/alice": "s3cr3t-mail\nlogin: alice\nurl: https://mail.example.org\n",
    "web/github": "gh-pass-42\nuser: octo\n",
    "web/gitlab": "gl-pass-7\n",
}


class Pty(unittest.TestCase):
    def setUp(self):
        self.home = tempfile.TemporaryDirectory()
        self.addCleanup(self.home.cleanup)
        self.store = os.path.join(self.home.name, "no-store")

    def configure(self, text):
        folder = os.path.join(self.home.name, "pass-gpd")
        os.makedirs(folder, exist_ok=True)
        with open(os.path.join(folder, "config.toml"), "w") as f:
            f.write(text)

    def spawn(self, rows=24, columns=80):
        self.screen = Screen(rows, columns)
        pid, master = pty.fork()
        if pid == 0:
            fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("HHHH", rows, columns, 0, 0))
            env = dict(KEYRING.env, TERM="xterm-256color", LC_ALL="C.UTF-8",
                       XDG_CONFIG_HOME=self.home.name,
                       PASSWORD_STORE_DIR=self.store)
            os.execve(BINARY, [BINARY], env)
        self.addCleanup(self.reap, pid, master)
        return pid, master

    def reap(self, pid, master):
        try:
            os.kill(pid, 9)
            os.waitpid(pid, 0)
        except (ChildProcessError, ProcessLookupError):
            pass
        os.close(master)

    def shown(self):
        """The text on the screen of the last interface spawned."""
        return self.screen.text().encode()

    def status_line(self):
        return self.screen.text().split("\n")[-1]

    def read_until(self, master, needle, timeout=10):
        """Reads until needle is on the screen or in the output read now."""
        data, end = b"", time.monotonic() + timeout
        while needle not in data and needle not in self.shown():
            left = end - time.monotonic()
            if left <= 0:
                self.fail(f"{needle!r} not shown; screen:\n{self.screen.text()}")
            ready, _, _ = select.select([master], [], [], left)
            if not ready:
                continue
            try:
                chunk = os.read(master, 4096)
            except OSError:
                break
            if not chunk:
                break
            data += chunk
            self.screen.feed(chunk)
        self.assertTrue(needle in data or needle in self.shown())
        return data

    def wait_exit(self, pid, master, timeout=10):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if select.select([master], [], [], 0.05)[0]:
                try:
                    self.screen.feed(os.read(master, 4096))
                except OSError:
                    pass
            done, status = os.waitpid(pid, os.WNOHANG)
            if done:
                return os.waitstatus_to_exitcode(status)
        self.fail("the interface did not exit")

    def open_help(self, key=b"\x1bOP"):
        pid, master = self.spawn()
        self.read_until(master, VERSION)
        os.write(master, key)
        self.read_until(master, b"shortcuts")
        return pid, master

    def still_running(self, pid, master, delay=0.3):
        end = time.monotonic() + delay
        while time.monotonic() < end:
            if select.select([master], [], [], 0.05)[0]:
                self.screen.feed(os.read(master, 4096))
            if os.waitpid(pid, os.WNOHANG)[0]:
                return False
        return True

    def close_and_quit(self, pid, master, closing):
        os.write(master, closing)
        time.sleep(0.2)  # past the escape delay
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)


class UiTests(Pty):
    def test_shows_the_bars_and_quits_on_q(self):
        pid, master = self.spawn()
        self.read_until(master, VERSION)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_the_header_shows_a_padlock_and_its_divider(self):
        pid, master = self.spawn()
        self.read_until(master, "\ue0b0".encode())
        self.read_until(master, "\uf023".encode())
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_quits_on_ctrl_q(self):
        pid, master = self.spawn()
        self.read_until(master, VERSION)
        os.write(master, b"\x11")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_requires_a_terminal(self):
        result = subprocess.run([BINARY], stdin=subprocess.DEVNULL, capture_output=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"an interactive terminal is required", result.stderr)

    def test_f1_opens_the_shortcuts_and_esc_closes_them(self):
        pid, master = self.open_help()
        self.close_and_quit(pid, master, b"\x1b")

    def test_question_mark_opens_the_shortcuts_and_f1_closes_them(self):
        pid, master = self.open_help(b"?")
        self.close_and_quit(pid, master, b"\x1bOP")

    def test_q_in_the_shortcuts_closes_them_only(self):
        pid, master = self.open_help()
        os.write(master, b"q")
        self.assertTrue(self.still_running(pid, master))
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_the_close_button_closes_the_shortcuts(self):
        helper = os.path.join(os.path.dirname(BINARY), "test_help")
        result = subprocess.run([helper, "--close", "24", "80"], capture_output=True, check=True)
        y, x = (int(n) + 1 for n in result.stdout.split())
        pid, master = self.open_help()
        click = f"\x1b[<0;{x};{y}M\x1b[<0;{x};{y}m".encode()
        self.close_and_quit(pid, master, click)
    def test_the_configuration_binds_the_shortcuts(self):
        self.configure('[keybindings]\nquit = "x"\nhelp = "h"\n')
        pid, master = self.spawn()
        self.read_until(master, VERSION)
        os.write(master, b"h")
        self.read_until(master, b"shortcuts")
        os.write(master, b"h")
        os.write(master, b"q")
        self.assertTrue(self.still_running(pid, master))
        os.write(master, b"x")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_an_invalid_configuration_stops_before_the_interface(self):
        self.configure("[colours]\n")
        pid, master = self.spawn()
        self.read_until(master, b"colours: unknown configuration table")
        self.assertEqual(self.wait_exit(pid, master), 1)


    def test_a_missing_store_tells_how_to_create_one(self):
        pid, master = self.spawn()
        self.read_until(master, b"No password store at")
        self.read_until(master, b"pass init")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)


class StoreTests(Pty):
    def setUp(self):
        super().setUp()
        self.store = KEYRING.store(ENTRIES)

    def test_lists_the_entries_in_order(self):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        shown = self.shown()
        self.assertLess(shown.index(b"email/alice"), shown.index(b"web/github"))
        self.assertLess(shown.index(b"web/github"), shown.index(b"web/gitlab"))
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_the_filter_narrows_the_list_and_esc_clears_it(self):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        os.write(master, b"/lab")
        self.read_until(master, b"1/3")
        os.write(master, b"\r")
        self.read_until(master, b"web/gitlab")
        # Enter left the filter: q quits again only after Esc cleared it.
        os.write(master, b"\x1b")
        self.read_until(master, b"3/3")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_q_in_the_filter_is_typed(self):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        os.write(master, b"/q")
        self.read_until(master, b"0/3")
        self.assertTrue(self.still_running(pid, master))
        os.write(master, b"\x1b")
        time.sleep(0.2)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_enter_opens_an_entry_with_its_password_hidden(self):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        os.write(master, b"\x1bOB\r")  # Down, Enter: web/github
        self.read_until(master, b"user: octo")
        self.read_until(master, b"Password")
        self.assertNotIn(b"gh-pass-42", self.shown())
        os.write(master, b"r")
        self.read_until(master, b"gh-pass-42")
        os.write(master, b"\x1b")
        self.read_until(master, b"3/3")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_a_click_selects_and_a_second_click_opens(self):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        click = b"\x1b[<0;5;4M\x1b[<0;5;4m"  # row 4: the third entry
        os.write(master, click)
        time.sleep(0.2)
        os.write(master, click)
        self.read_until(master, b"web/gitlab")
        self.read_until(master, b"Password")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_an_empty_store(self):
        self.store = KEYRING.store({})
        pid, master = self.spawn()
        self.read_until(master, b"The store is empty")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_a_bad_pinentry_setting_stops_before_the_interface(self):
        self.configure('[gpg]\npinentry = "tty"\n')
        pid, master = self.spawn()
        self.read_until(master, b'pinentry: expected "internal" or "gpg"')
        self.assertEqual(self.wait_exit(pid, master), 1)


BOB = {"bob/site": "b0b-secret\nuser: bob\n"}


class PinentryTests(Pty):
    """The internal pinentry asks the passphrase of Bob's key."""

    def setUp(self):
        super().setUp()
        self.store = KEYRING.store(BOB, recipient="bob@example.org")

    def open_dialog(self):
        pid, master = self.spawn()
        self.read_until(master, b"1/1")
        os.write(master, b"\r")
        self.read_until(master, b"Passphrase of the key of Bob <bob@example.org>")
        return pid, master

    def test_asks_the_passphrase_and_again_when_it_is_wrong(self):
        pid, master = self.open_dialog()
        os.write(master, b"wrong\r")
        self.read_until(master, b"Wrong passphrase, try again.")
        self.assertNotIn(b"wrong", self.shown())
        os.write(master, b"bobpass")
        self.read_until(master, b"*******")
        self.assertNotIn(b"bobpass", self.shown())
        os.write(master, b"\r")
        self.read_until(master, b"user: bob")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_esc_cancels(self):
        pid, master = self.open_dialog()
        os.write(master, b"abc\x1b")
        self.read_until(master, b"Cancelled")
        self.assertNotIn(b"user: bob", self.shown())
        time.sleep(0.2)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_the_close_button_cancels(self):
        helper = os.path.join(os.path.dirname(BINARY), "test_pinentry")
        result = subprocess.run([helper, "--close", "24", "80"], capture_output=True,
                                check=True)
        y, x = (int(n) + 1 for n in result.stdout.split())
        pid, master = self.open_dialog()
        os.write(master, f"\x1b[<0;{x};{y}M\x1b[<0;{x};{y}m".encode())
        self.read_until(master, b"Cancelled")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)


FAKE_PINENTRY = """#!/bin/sh
# Answers the passphrase of Bob's key like a pinentry, and says it ran.
echo used >> "$(dirname "$0")/pinentry.log"
echo "OK pleased to meet you"
while read -r command rest; do
    case "$command" in
    GETPIN) echo "D bobpass"; echo OK ;;
    BYE) echo OK; exit 0 ;;
    *) echo OK ;;
    esac
done
"""


class AgentPinentryTests(Pty):
    """gpg-agent asks with its own pinentry: when it refuses the internal
    one, or when the configuration chooses it."""

    @classmethod
    def setUpClass(cls):
        cls.keyring = Keyring()
        fake = os.path.join(cls.keyring.root, "pinentry")
        with open(fake, "w") as f:
            f.write(FAKE_PINENTRY)
        os.chmod(fake, 0o755)
        cls.log = os.path.join(cls.keyring.root, "pinentry.log")
        cls.fake = fake

    @classmethod
    def tearDownClass(cls):
        cls.keyring.close()

    def setUp(self):
        super().setUp()
        self.store = self.keyring.store(BOB, recipient="bob@example.org")
        if os.path.exists(self.log):
            os.unlink(self.log)

    def spawn(self, rows=24, columns=80):
        global KEYRING
        saved, KEYRING = KEYRING, self.keyring
        try:
            return super().spawn(rows, columns)
        finally:
            KEYRING = saved

    def open_twice(self):
        pid, master = self.spawn()
        self.read_until(master, b"1/1")
        os.write(master, b"\r")
        self.read_until(master, b"user: bob")
        self.assertTrue(self.still_running(pid, master))  # the whole screen
        first = self.status_line()
        os.write(master, b"\x1b")
        self.read_until(master, b"1/1")
        os.write(master, b"\r")
        self.read_until(master, b"user: bob")
        self.assertTrue(self.still_running(pid, master))
        second = self.status_line()
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)
        with open(self.log) as f:
            self.assertEqual(f.read(), "used\nused\n")
        return first, second

    def test_a_refused_internal_pinentry_is_told_once(self):
        self.keyring.agent(f"no-allow-loopback-pinentry\npinentry-program {self.fake}\n"
                           "default-cache-ttl 0\nmax-cache-ttl 0\n")
        first, second = self.open_twice()
        self.assertIn("refused the internal pinentry", first)
        self.assertNotIn("refused", second)

    def test_the_gpg_pinentry_when_configured(self):
        self.keyring.agent(f"pinentry-program {self.fake}\n"
                           "default-cache-ttl 0\nmax-cache-ttl 0\n")
        self.configure('[gpg]\npinentry = "gpg"\n')
        first, second = self.open_twice()
        self.assertNotIn("refused", first + second)


class TerminalClipboard:
    """Copies are read from the output of pass-gpd, the last OSC 52 sequence
    it wrote: never the clipboard of the user. The environment has no
    display and no tmux unless a test sets them."""

    OSC52 = re.compile(rb"\x1b\]52;c;([A-Za-z0-9+/=]*)\x07")

    def spawn(self, rows=24, columns=80):
        pid, master = super().spawn(rows, columns)
        self.output = b""
        feed = self.screen.feed

        def record(data):
            self.output += data
            feed(data)

        self.screen.feed = record
        return pid, master

    def configure_clipboard(self, timeout):
        self.configure(f"[clipboard]\ntimeout = {timeout}\n")

    def clipboard(self):
        found = self.OSC52.findall(self.output)
        return base64.b64decode(found[-1]).decode() if found else None

    def wait_clipboard(self, pid, master, want, timeout=5):
        end = time.monotonic() + timeout
        while self.clipboard() != want and time.monotonic() < end:
            self.still_running(pid, master, 0.1)
        self.assertEqual(self.clipboard(), want)

    def setenv(self, **values):
        """Adds values to the environment of the interfaces of the test."""
        saved = dict(KEYRING.env)
        KEYRING.env.update(values)
        self.addCleanup(lambda: (KEYRING.env.clear(), KEYRING.env.update(saved)))


class ClipboardTests(TerminalClipboard, Pty):
    def setUp(self):
        super().setUp()
        self.store = KEYRING.store(ENTRIES)

    def copy_github(self):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        os.write(master, b"\x1bOB\r")
        self.read_until(master, b"user: octo")
        os.write(master, b"c")
        self.read_until(master, b"Copied the password of web/github")
        self.assertEqual(self.clipboard(), "gh-pass-42")
        return pid, master

    def test_copies_the_password_and_clears_it_after_the_timeout(self):
        self.configure_clipboard(1)
        pid, master = self.copy_github()
        self.read_until(master, b"cleared in 1 s")
        self.wait_clipboard(pid, master, "")
        self.read_until(master, b"Clipboard cleared")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_quitting_before_the_timeout_clears_it(self):
        pid, master = self.copy_github()
        self.read_until(master, b"cleared in 45 s")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)
        self.assertEqual(self.clipboard(), "")

    def test_a_timeout_of_zero_never_clears(self):
        self.configure_clipboard(0)
        pid, master = self.copy_github()
        self.assertTrue(self.still_running(pid, master, 1.5))
        self.assertEqual(self.clipboard(), "gh-pass-42")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)
        self.assertEqual(self.clipboard(), "gh-pass-42")

    def test_copies_from_the_list(self):
        self.configure_clipboard(0)
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        os.write(master, b"c")
        self.read_until(master, b"Copied the password of email/alice")
        self.assertEqual(self.clipboard(), "s3cr3t-mail")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_in_tmux_only_through_its_passthrough(self):
        self.setenv(TMUX="/nonexistent/tmux-test,1,0", TMUX_PANE="%0")
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        os.write(master, b"c")
        encoded = base64.b64encode(b"s3cr3t-mail")
        self.read_until(master, b"\x1bPtmux;\x1b\x1b]52;c;" + encoded
                        + b"\x07\x1b\\")
        # Never the plain form, which tmux would keep in a buffer.
        self.assertNotIn(b"\x1b]52;c;" + encoded, self.output.replace(
            b"\x1bPtmux;\x1b\x1b]52;c;" + encoded, b""))
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)
        # Quitting clears it, through the passthrough too.
        self.assertIn(b"\x1bPtmux;\x1b\x1b]52;c;\x07\x1b\\", self.output)
        self.assertNotIn(b"\x1b]52;c;\x07", self.output.replace(
            b"\x1bPtmux;\x1b\x1b]52;c;\x07", b""))

    def test_a_display_without_a_clipboard_is_skipped(self):
        # A Wayland display that does not exist: the terminal still gets it.
        self.setenv(WAYLAND_DISPLAY=os.path.join(self.home.name, "none"),
                    XDG_RUNTIME_DIR=self.home.name)
        pid, master = self.copy_github()
        self.assertTrue(self.still_running(pid, master))
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)


def cell(*args):
    """The screen cell (1-based row, column) printed by the cells helper."""
    helper = os.path.join(os.path.dirname(BINARY), "cells")
    result = subprocess.run([helper, *args], capture_output=True, check=True)
    return tuple(int(n) + 1 for n in result.stdout.split())


def click(y, x):
    return f"\x1b[<0;{x};{y}M\x1b[<0;{x};{y}m".encode()


QUESTION = "The store is not a git repository. Initialise one to record its changes?"


class GitTests(Pty):
    def setUp(self):
        super().setUp()
        self.store = KEYRING.store(ENTRIES, git=False)

    def is_repo(self):
        return os.path.isdir(os.path.join(self.store, ".git"))

    def log(self):
        return subprocess.run(["git", "-C", self.store, "log", "--format=%s"],
                              env=KEYRING.env, capture_output=True,
                              text=True).stdout

    def asked(self):
        pid, master = self.spawn()
        self.read_until(master, b"not a git repository")
        return pid, master

    def test_yes_makes_the_store_a_repository(self):
        pid, master = self.asked()
        os.write(master, b"y")
        self.read_until(master, b"The store is now a git repository")
        self.assertTrue(self.is_repo())
        self.assertIn("Add current contents of password store.", self.log())
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def answered_no(self, keys):
        pid, master = self.asked()
        os.write(master, keys)
        time.sleep(0.2)
        os.write(master, b"\x1bOB\r")
        self.read_until(master, b"user: octo")
        self.assertFalse(self.is_repo())
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_no_leaves_it_alone(self):
        self.answered_no(b"n")

    def test_esc_leaves_it_alone(self):
        self.answered_no(b"\x1b")

    def test_the_close_button_leaves_it_alone(self):
        y, x = cell("confirm", QUESTION, self.store, "24", "80")
        self.answered_no(click(y, x))

    def test_not_asked_when_git_is_disabled(self):
        self.configure("[git]\nenabled = false\n")
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        self.assertNotIn(b"git repository", self.shown())
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)


class InitTests(Pty):
    def init(self, *ids, config=None):
        env = dict(KEYRING.env, PASSWORD_STORE_DIR=self.store,
                   XDG_CONFIG_HOME=self.home.name)
        return subprocess.run([BINARY, "--init", *ids], env=env,
                              capture_output=True, text=True)

    def test_init_creates_the_store_and_its_repository(self):
        result = self.init("alice@example.org", "bob@example.org")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "Password store initialized for "
                         "alice@example.org, bob@example.org\n")
        with open(os.path.join(self.store, ".gpg-id")) as f:
            self.assertEqual(f.read(), "alice@example.org\nbob@example.org\n")
        self.assertTrue(os.path.isdir(os.path.join(self.store, ".git")))
        pid, master = self.spawn()
        self.read_until(master, b"The store is empty")
        self.assertNotIn(b"git repository", self.shown())
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_init_without_git(self):
        self.configure("[git]\nenabled = false\n")
        self.assertEqual(self.init("alice@example.org").returncode, 0)
        self.assertFalse(os.path.exists(os.path.join(self.store, ".git")))

    def test_init_refuses_an_initialised_store(self):
        self.assertEqual(self.init("alice@example.org").returncode, 0)
        result = self.init("bob@example.org")
        self.assertEqual(result.returncode, 1)
        self.assertIn("already exists", result.stderr)

    def test_init_needs_an_id(self):
        result = self.init()
        self.assertEqual(result.returncode, 2)
        self.assertIn("Usage: pass-gpd --init GPG-ID...", result.stderr)

    def test_a_missing_store_tells_about_init(self):
        pid, master = self.spawn()
        self.read_until(master, b"pass-gpd --init GPG-ID")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)


class EditTests(Pty):
    """Adding, editing, renaming and deleting, committed to git."""

    def setUp(self):
        super().setUp()
        self.store = KEYRING.store(ENTRIES)
        os.makedirs(os.path.join(self.store, "bob"))
        with open(os.path.join(self.store, "bob", ".gpg-id"), "w") as f:
            f.write("bob@example.org\n")
        quiet("git", "-C", self.store, "add", "-A", env=KEYRING.env)
        quiet("git", "-C", self.store, "commit", "-q", "-m", "Initial.",
              env=KEYRING.env)

    def log(self):
        return subprocess.run(["git", "-C", self.store, "log", "--format=%s"],
                              env=KEYRING.env, capture_output=True,
                              text=True).stdout.splitlines()

    def entry(self, name):
        return KEYRING.decrypt(os.path.join(self.store, name + ".gpg"))

    def recipients(self, name):
        return subprocess.run(["gpg", "--batch", "--list-packets", "--pinentry-mode",
                               "cancel", os.path.join(self.store, name + ".gpg")],
                              env=KEYRING.env, capture_output=True,
                              text=True).stdout

    def started(self):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        return pid, master

    def quit(self, pid, master):
        time.sleep(0.2)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_adds_an_entry_with_a_generated_password(self):
        pid, master = self.started()
        os.write(master, b"anew/one\r")
        self.read_until(master, b"leave it empty to generate 25")
        os.write(master, b"\r")
        self.read_until(master, b"Added new/one")
        self.assertNotIn(b"****\n", self.shown())
        self.quit(pid, master)
        password = self.entry("new/one")
        self.assertEqual(len(password), 26)
        self.assertTrue(password.endswith("\n"))
        self.assertEqual(self.log()[0], "Add generated password for new/one.")

    def test_adds_an_entry_with_a_given_password_typed_twice(self):
        pid, master = self.started()
        os.write(master, b"agiven\r")
        self.read_until(master, b"Password of given")
        os.write(master, b"hunter2\r")
        self.read_until(master, b"Retype the password")
        os.write(master, b"hunter3\r")
        self.read_until(master, b"The passwords do not match")
        os.write(master, b"hunter2\r")
        self.read_until(master, b"Retype the password")
        os.write(master, b"hunter2\r")
        self.read_until(master, b"Added given")
        self.quit(pid, master)
        self.assertEqual(self.entry("given"), "hunter2\n")
        self.assertEqual(self.log()[0], "Add given password for given to store.")

    def test_adding_over_an_entry_asks_first(self):
        pid, master = self.started()
        os.write(master, b"aweb/github\r")
        self.read_until(master, b"Replace the existing entry?")
        os.write(master, b"n")
        self.assertTrue(self.still_running(pid, master))
        self.quit(pid, master)
        self.assertEqual(self.entry("web/github"), ENTRIES["web/github"])

    def test_an_invalid_name_is_refused(self):
        pid, master = self.started()
        os.write(master, b"a../out\r")
        self.read_until(master, b"Invalid entry name")
        self.quit(pid, master)

    def test_the_close_button_cancels_the_name(self):
        y, x = cell("prompt", "Name of the new entry", "24", "80")
        pid, master = self.started()
        os.write(master, b"a")
        self.read_until(master, b"Name of the new entry")
        os.write(master, click(y, x))
        time.sleep(0.2)
        os.write(master, b"q")  # quits only once the prompt is closed
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_the_close_button_cancels_the_password(self):
        helper = os.path.join(os.path.dirname(BINARY), "test_pinentry")
        y, x = (int(n) + 1 for n in subprocess.run(
            [helper, "--close", "24", "80"], capture_output=True,
            check=True).stdout.split())
        pid, master = self.started()
        os.write(master, b"anew\r")
        self.read_until(master, b"Password of new")
        os.write(master, click(y, x))
        self.quit(pid, master)
        self.assertFalse(os.path.exists(os.path.join(self.store, "new.gpg")))

    def edit(self):
        pid, master = self.started()
        os.write(master, b"\x1bOB\r")
        self.read_until(master, b"user: octo")
        os.write(master, b"e")
        self.read_until(master, b"Edit web/github")
        os.write(master, b"\x1bOB\x1bOFnote: hi")
        self.read_until(master, b"note: hi")
        return pid, master

    def test_edits_an_entry(self):
        pid, master = self.edit()
        os.write(master, b"\x13")  # Ctrl+S
        self.read_until(master, b"Saved web/github")
        self.quit(pid, master)
        self.assertEqual(self.entry("web/github"), "gh-pass-42\nuser: octonote: hi\n")
        self.assertEqual(self.log()[0], "Edit password for web/github using pass-gpd.")

    def test_esc_cancels_the_edit(self):
        pid, master = self.edit()
        os.write(master, b"\x1b")
        time.sleep(0.2)
        self.quit(pid, master)
        self.assertEqual(self.entry("web/github"), ENTRIES["web/github"])
        self.assertEqual(self.log(), ["Initial."])

    def test_the_close_button_cancels_the_edit(self):
        helper = os.path.join(os.path.dirname(BINARY), "test_editdlg")
        y, x = (int(n) + 1 for n in subprocess.run(
            [helper, "--close", "24", "80"], capture_output=True,
            check=True).stdout.split())
        pid, master = self.edit()
        os.write(master, click(y, x))
        self.quit(pid, master)
        self.assertEqual(self.entry("web/github"), ENTRIES["web/github"])

    def test_renames_into_a_folder_of_other_keys(self):
        pid, master = self.started()
        os.write(master, b"\x1bOBm")
        self.read_until(master, b"New name of the entry")
        os.write(master, b"\x15bob/github\r")  # Ctrl+U clears the name
        self.read_until(master, b"Renamed web/github to bob/github")
        self.quit(pid, master)
        self.assertFalse(os.path.exists(os.path.join(self.store, "web", "github.gpg")))
        self.assertEqual(self.entry("bob/github"), ENTRIES["web/github"])
        packets = self.recipients("bob/github")
        bob = subprocess.run(["gpg", "--batch", "--with-colons", "--list-keys",
                              "bob@example.org"], env=KEYRING.env,
                             capture_output=True, text=True).stdout
        subkey = [line.split(":")[4] for line in bob.splitlines()
                  if line.startswith("sub:")][0]
        self.assertIn(subkey, packets)
        self.assertEqual(self.log()[0], "Rename web/github to bob/github.")

    def test_deletes_after_asking(self):
        pid, master = self.started()
        os.write(master, b"d")
        self.read_until(master, b"Delete this entry?")
        os.write(master, b"y")
        self.read_until(master, b"Deleted email/alice")
        self.read_until(master, b"2/2")
        self.quit(pid, master)
        self.assertFalse(os.path.exists(os.path.join(self.store, "email")))
        self.assertEqual(self.log()[0], "Remove email/alice from store.")

    def test_the_close_button_keeps_the_entry(self):
        y, x = cell("confirm", "Delete this entry?", "email/alice", "24", "80")
        pid, master = self.started()
        os.write(master, b"d")
        self.read_until(master, b"Delete this entry?")
        os.write(master, click(y, x))
        self.quit(pid, master)
        self.assertTrue(os.path.exists(os.path.join(self.store, "email", "alice.gpg")))

    def test_without_git_nothing_is_committed(self):
        self.configure("[git]\nenabled = false\n[generate]\nlength = 8\n"
                       "symbols = false\n")
        pid, master = self.started()
        os.write(master, b"ashort\r")
        self.read_until(master, b"generate 8 characters")
        os.write(master, b"\r")
        self.read_until(master, b"Added short")
        self.quit(pid, master)
        self.assertTrue(self.entry("short")[:8].isalnum())
        self.assertEqual(self.log(), ["Initial."])


def hotp(secret, counter, digits=6):
    key = base64.b32decode(secret)
    mac = hmac.new(key, struct.pack(">Q", counter), hashlib.sha1).digest()
    offset = mac[-1] & 15
    value = struct.unpack(">I", mac[offset:offset + 4])[0] & 0x7FFFFFFF
    return str(value % 10 ** digits).zfill(digits)


SECRET = "JBSWY3DPEHPK3PXP"
OTP_ENTRIES = {
    "totp/site": f"pw-totp\notpauth://totp/Example:alice?secret={SECRET}&issuer=Example\n",
    "hotp/site": f"pw-hotp\nlogin: bob\notpauth://hotp/Example:bob?secret={SECRET}&counter=5\n",
    "plain": "pw-plain\n",
}


def totp_codes():
    """The TOTP codes of SECRET around now, whatever the second."""
    now = int(time.time()) // 30
    return {hotp(SECRET, now + d) for d in (-1, 0, 1)}


class OtpTests(TerminalClipboard, Pty):
    def setUp(self):
        super().setUp()
        self.store = KEYRING.store(OTP_ENTRIES)
        quiet("git", "-C", self.store, "add", "-A", env=KEYRING.env)
        quiet("git", "-C", self.store, "commit", "-q", "-m", "Initial.",
              env=KEYRING.env)
        self.configure_clipboard(0)

    def totp_codes(self):
        return totp_codes()

    def open_entry(self, downs):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        os.write(master, b"\x1bOB" * downs + b"\r")
        self.read_until(master, b"OTP")
        return pid, master

    def otp_line(self):
        return [line for line in self.screen.text().split("\n")
                if line.startswith(" OTP")][0]

    def test_shows_the_totp_code_and_its_countdown(self):
        pid, master = self.open_entry(2)  # hotp, plain, totp
        self.read_until(master, b"s left")
        line = self.otp_line()
        self.assertTrue(any(code in line for code in self.totp_codes()), line)
        # The password stays masked, the URI is shown in clear.
        self.read_until(master, OTP_ENTRIES["totp/site"].split("\n")[1].encode())
        self.assertIn(b"Password  ************", self.shown())
        self.assertNotIn(b"pw-totp", self.shown())
        # Redrawn every second without a key.
        end = time.monotonic() + 3
        while self.otp_line() == line and time.monotonic() < end:
            self.still_running(pid, master, 0.1)
        self.assertNotEqual(self.otp_line(), line)
        os.write(master, b"r")
        self.read_until(master, b"pw-totp")
        os.write(master, b"o")
        self.read_until(master, b"Copied the OTP code of totp/site")
        self.assertIn(self.clipboard(), self.totp_codes())
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_a_hotp_code_increments_the_counter(self):
        pid, master = self.open_entry(0)
        self.read_until(master, b"counter 5")
        os.write(master, b"o")
        self.read_until(master, b"Copied the OTP code of hotp/site")
        self.read_until(master, b"(counter 6)")
        self.assertEqual(self.clipboard(), hotp(SECRET, 6))
        self.read_until(master, hotp(SECRET, 6).encode())
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)
        text = KEYRING.decrypt(os.path.join(self.store, "hotp/site.gpg"))
        self.assertEqual(text, OTP_ENTRIES["hotp/site"].replace("counter=5", "counter=6"))
        log = subprocess.run(["git", "-C", self.store, "log", "--format=%s"],
                             env=KEYRING.env, capture_output=True, text=True).stdout
        self.assertEqual(log.splitlines()[0], "Increment HOTP counter for hotp/site.")

    def test_copies_the_code_from_the_list(self):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        os.write(master, b"\x1bOB\x1bOBo")
        self.read_until(master, b"Copied the OTP code of totp/site")
        self.assertIn(self.clipboard(), self.totp_codes())
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_an_entry_without_otp(self):
        pid, master = self.spawn()
        self.read_until(master, b"3/3")
        os.write(master, b"\x1bOBo")
        self.read_until(master, b"The entry has no otpauth:// line")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)


TOTP_URI = f"otpauth://totp/Ex:carol?secret={SECRET}"
NEW_URI = f"otpauth://totp/New:frank?secret={SECRET}&issuer=New"
OTP_ONLY_ENTRIES = {
    "otp/counter": f"otpauth://hotp/Ex:dan?secret={SECRET}&counter=2\n",
    "otp/site": TOTP_URI + "\nnote: kept\n",
    "web/mixed": "pw-mixed\nlogin: eve\n",
    "web/withotp": "pw-old\notpauth://totp/Old:x?secret=MZXW6YTB\nnote\n",
}


class OtpEntryTests(TerminalClipboard, Pty):
    """Entries whose first line is an otpauth:// URI, and the dialog adding
    an OTP secret."""

    def setUp(self):
        super().setUp()
        self.store = KEYRING.store(OTP_ONLY_ENTRIES)
        quiet("git", "-C", self.store, "add", "-A", env=KEYRING.env)
        quiet("git", "-C", self.store, "commit", "-q", "-m", "Initial.",
              env=KEYRING.env)
        self.configure_clipboard(0)

    def log(self):
        return subprocess.run(["git", "-C", self.store, "log", "--format=%s"],
                              env=KEYRING.env, capture_output=True,
                              text=True).stdout.splitlines()

    def entry(self, name):
        return KEYRING.decrypt(os.path.join(self.store, name + ".gpg"))

    def started(self, downs=0, rows=24):
        pid, master = self.spawn(rows=rows)
        self.read_until(master, b"4/4")
        os.write(master, b"\x1bOB" * downs)
        return pid, master

    def quit(self, pid, master):
        time.sleep(0.2)  # past the escape delay
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def ask_uri(self, master, name=None):
        """A, then the name (None: the one proposed), up to the URI."""
        os.write(master, b"A")
        self.read_until(master, b"Name of the entry of the OTP secret")
        if name:
            os.write(master, name.encode())
        os.write(master, b"\r")
        self.read_until(master, b"Add an OTP secret")

    def test_an_otp_entry_shows_its_code_and_uri(self):
        pid, master = self.started(1)
        os.write(master, b"\r")
        self.read_until(master, b"s left")
        self.read_until(master, b"note: kept")  # the last line of the entry
        text = self.screen.text()
        self.assertNotIn("Password", text)
        self.assertNotIn("*****", text)
        line = [l for l in text.split("\n") if l.startswith(" OTP")][0]
        self.assertTrue(any(code in line for code in totp_codes()), line)
        self.assertIn(" URI       " + TOTP_URI, text)
        self.assertIn("note: kept", text)
        os.write(master, b"r")
        self.read_until(master, b"An OTP entry has no password to reveal")
        self.assertNotIn("Password", self.screen.text())
        # c copies the code: an OTP entry has no password.
        os.write(master, b"c")
        self.read_until(master, b"Copied the OTP code of otp/site")
        self.assertIn(self.clipboard(), totp_codes())
        self.quit(pid, master)

    def test_c_in_the_list_makes_the_next_hotp_code(self):
        pid, master = self.started(0)
        os.write(master, b"c")
        self.read_until(master, b"Copied the OTP code of otp/counter")
        self.assertEqual(self.clipboard(), hotp(SECRET, 3))
        self.quit(pid, master)
        self.assertEqual(self.entry("otp/counter"),
                         OTP_ONLY_ENTRIES["otp/counter"].replace("counter=2", "counter=3"))
        self.assertEqual(self.log()[0], "Increment HOTP counter for otp/counter.")

    def test_adds_an_otp_entry(self):
        pid, master = self.started()
        self.ask_uri(master, "new/otp")
        self.read_until(master, b"otpauth:// URI of the new OTP entry new/otp")
        os.write(master, b"nope\r")
        self.read_until(master, b"not an otpauth:// URI")
        self.assertTrue(self.still_running(pid, master))
        self.assertIn(b"Add an OTP secret", self.shown())
        os.write(master, b"\x7f" * 4 + b"otpauth://totp/x?issuer=Y\r")
        self.read_until(master, b"missing secret")
        # The URI is visible while it is typed.
        self.assertIn(b"otpauth://totp/x?issuer=Y", self.shown())
        os.write(master, b"\x7f" * 25 + NEW_URI.encode() + b"\r")
        self.read_until(master, b"Added the OTP entry new/otp")
        self.read_until(master, b"s left")
        self.read_until(master, b" URI       " + NEW_URI.encode())
        self.quit(pid, master)
        self.assertEqual(self.entry("new/otp"), NEW_URI + "\n")
        self.assertEqual(self.log()[0], "Add OTP secret for new/otp to store.")

    def test_adding_to_an_open_entry_keeps_its_password(self):
        pid, master = self.started(2)
        os.write(master, b"\r")
        self.read_until(master, b"login: eve")
        self.ask_uri(master)  # the open entry is proposed
        self.read_until(master, b"otpauth:// URI of web/mixed; its password is kept")
        os.write(master, NEW_URI.encode() + b"\r")
        self.read_until(master, b"Added the OTP secret to web/mixed")
        self.read_until(master, b"s left")
        self.read_until(master, NEW_URI.encode())
        self.assertIn(b"Password  ************", self.shown())
        self.quit(pid, master)
        self.assertEqual(self.entry("web/mixed"),
                         "pw-mixed\nlogin: eve\n" + NEW_URI + "\n")
        self.assertEqual(self.log()[0], "Append OTP secret for web/mixed.")

    def test_adding_to_an_entry_with_otp_replaces_its_uri(self):
        pid, master = self.started(3)
        self.ask_uri(master, "web/withotp")
        os.write(master, NEW_URI.encode() + b"\r")
        self.read_until(master, b"Replaced the OTP secret of web/withotp")
        self.quit(pid, master)
        self.assertEqual(self.entry("web/withotp"),
                         "pw-old\n" + NEW_URI + "\nnote\n")
        self.assertEqual(self.log()[0], "Replace OTP secret for web/withotp.")

    def test_esc_cancels_the_name(self):
        pid, master = self.started()
        os.write(master, b"A")
        self.read_until(master, b"Name of the entry of the OTP secret")
        os.write(master, b"\x1b")
        self.quit(pid, master)  # quits only once the prompt is closed

    def test_esc_cancels_the_uri(self):
        pid, master = self.started()
        self.ask_uri(master, "new/otp")
        os.write(master, NEW_URI.encode())
        self.read_until(master, NEW_URI[-20:].encode())
        os.write(master, b"\x1b")
        self.quit(pid, master)
        self.assertFalse(os.path.exists(os.path.join(self.store, "new/otp.gpg")))
        self.assertEqual(self.log(), ["Initial."])

    def test_the_close_button_cancels_the_name(self):
        y, x = cell("prompt", "Name of the entry of the OTP secret", "24", "80")
        pid, master = self.started()
        os.write(master, b"A")
        self.read_until(master, b"Name of the entry of the OTP secret")
        os.write(master, click(y, x))
        self.quit(pid, master)  # quits only once the prompt is closed

    def test_the_close_button_cancels_the_uri(self):
        helper = os.path.join(os.path.dirname(BINARY), "test_otpdlg")
        y, x = (int(n) + 1 for n in subprocess.run(
            [helper, "--close", "24", "80"], capture_output=True,
            check=True).stdout.split())
        pid, master = self.started()
        self.ask_uri(master, "new/otp")
        os.write(master, NEW_URI.encode())
        self.read_until(master, NEW_URI[-20:].encode())
        os.write(master, click(y, x))
        self.quit(pid, master)
        self.assertFalse(os.path.exists(os.path.join(self.store, "new/otp.gpg")))

    def test_the_shortcuts_list_add_otp(self):
        pid, master = self.started(rows=50)
        os.write(master, b"\x1bOP")
        self.read_until(master, b"A           Add an OTP entry")
        self.assertIn(b"A           Add or replace the OTP", self.shown())
        os.write(master, b"\x1b")
        self.quit(pid, master)

    def test_the_configuration_binds_add_otp(self):
        self.configure('[clipboard]\ntimeout = 0\n[keybindings]\nadd_otp = "O"\n')
        pid, master = self.started()
        os.write(master, b"A")
        self.assertTrue(self.still_running(pid, master))
        self.assertNotIn(b"Name of the entry of the OTP secret", self.shown())
        os.write(master, b"O")
        self.read_until(master, b"Name of the entry of the OTP secret")
        os.write(master, b"\x1b")
        self.quit(pid, master)


class ShareTests(Pty):
    """The share server listens on the loopback interface only."""

    def setUp(self):
        super().setUp()
        self.store = KEYRING.store(OTP_ENTRIES)
        quiet("git", "-C", self.store, "add", "-A", env=KEYRING.env)
        quiet("git", "-C", self.store, "commit", "-q", "-m", "Initial.",
              env=KEYRING.env)

    def share(self, downs, choice, ttl=60, listed=b"3/3"):
        self.configure(f'[share]\nttl = {ttl}\naddress = "127.0.0.1"\n'
                       '[qr]\ngraphics = "ascii"\n')
        pid, master = self.spawn(rows=60, columns=100)
        self.read_until(master, listed)
        os.write(master, b"\x1bOB" * downs + b"s")
        self.read_until(master, b"What to share?")
        os.write(master, choice)
        self.read_until(master, b"Waiting for the phone")
        url = self.search(master, rb"http://127\.0\.0\.1:\d+/[0-9a-f]{32}")
        code = self.search(master, rb"Code to type on the phone: (\d{6})")
        self.code = code.group(1).decode()
        return pid, master, url.group(0).decode()

    def search(self, master, pattern, timeout=10):
        """Reads until pattern matches the screen, and returns the match."""
        end = time.monotonic() + timeout
        found = re.search(pattern, self.shown())
        while not found and time.monotonic() < end:
            if select.select([master], [], [], 0.05)[0]:
                self.screen.feed(os.read(master, 4096))
            found = re.search(pattern, self.shown())
        self.assertIsNotNone(found, self.screen.text())
        return found

    def fetch(self, url, master=None, code=None):
        """GETs url, or POSTs code to it; the screen is read meanwhile, so
        that pass-gpd never blocks on a full terminal while it serves."""
        result = {}
        data = None if code is None else f"code={code}".encode()

        def get():
            try:
                with urllib.request.urlopen(url, data=data, timeout=5) as response:
                    result["page"] = response.read().decode()
            except OSError as error:
                result["error"] = error

        thread = threading.Thread(target=get)
        thread.start()
        while thread.is_alive():
            if master is not None and select.select([master], [], [], 0.05)[0]:
                self.screen.feed(os.read(master, 4096))
            thread.join(0.01)
        if "error" in result:
            raise result["error"]
        return result["page"]

    def test_shares_the_password_once(self):
        pid, master, url = self.share(1, b"\r")  # plain
        self.read_until(master, "\u2588".encode())  # its QR code
        form = self.fetch(url, master)  # the URL alone asks the code
        self.assertIn('name="code"', form)
        self.assertNotIn("pw-plain", form)
        page = self.fetch(url, master, self.code)
        self.assertIn('<pre id="secret" hidden>pw-plain</pre>', page)
        self.assertIn("Show password", page)
        self.assertIn("Copy to clipboard", page)
        self.read_until(master, b"Served")
        with self.assertRaises(OSError):
            self.fetch(url, master, self.code)
        os.write(master, b"\x1b")
        self.read_until(master, b"3/3")
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_the_otp_code_is_made_when_the_phone_asks(self):
        pid, master, url = self.share(2, b"\x1bOB\r")  # totp, OTP code
        page = self.fetch(url, master, self.code)
        now = int(time.time()) // 30
        self.assertTrue(any(hotp(SECRET, now + d) in page for d in (-1, 0, 1)), page)
        self.assertNotIn("pw-totp", page)
        os.write(master, b"q")
        self.assertTrue(self.still_running(pid, master))  # q is not Esc
        os.write(master, b"\x1b")
        time.sleep(0.2)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_an_otp_entry_shares_only_its_code(self):
        self.store = KEYRING.store({"otp/site": TOTP_URI + "\n"})
        # Its password is not offered: Enter takes the OTP code.
        pid, master, url = self.share(0, b"\r", listed=b"1/1")
        page = self.fetch(url, master, self.code)
        self.assertTrue(any(code in page for code in totp_codes()), page)
        self.assertNotIn("otpauth", page)
        os.write(master, b"\x1b")
        time.sleep(0.2)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_a_hotp_code_shared_increments_the_counter(self):
        pid, master, url = self.share(0, b"\x1bOB\r")
        self.assertNotIn(hotp(SECRET, 6), self.fetch(url, master))
        self.assertIn(hotp(SECRET, 6), self.fetch(url, master, self.code))
        self.read_until(master, b"Served")
        os.write(master, b"\x1b")
        time.sleep(0.2)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)
        text = KEYRING.decrypt(os.path.join(self.store, "hotp/site.gpg"))
        self.assertIn("counter=6", text)

    def test_three_wrong_codes_block_the_share(self):
        pid, master, url = self.share(1, b"\r")
        wrong = f"{(int(self.code) + 1) % 1000000:06d}"
        for left in ("2 attempts", "1 attempt", None):
            with self.assertRaises(urllib.error.HTTPError) as raised:
                self.fetch(url, master, wrong)
            body = raised.exception.read().decode()
            self.assertEqual(raised.exception.code, 403)
            self.assertNotIn("pw-plain", body)
            if left:
                self.assertIn(f"Wrong code: {left} left.", body)
        self.read_until(master, b"Blocked")
        with self.assertRaises(OSError):
            self.fetch(url, master, self.code)
        os.write(master, b"\x1b")
        time.sleep(0.2)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_the_share_expires(self):
        pid, master, url = self.share(1, b"\r", ttl=1)
        self.read_until(master, b"Expired")
        with self.assertRaises(OSError):
            self.fetch(url, master)
        os.write(master, b"\x1b")
        time.sleep(0.2)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def close_button(self, stage):
        helper = os.path.join(os.path.dirname(BINARY), "test_sharedlg")
        result = subprocess.run([helper, "--close", stage, "60", "100"],
                                capture_output=True, check=True)
        return (int(n) + 1 for n in result.stdout.split())

    def test_the_close_button_stops_the_server(self):
        y, x = self.close_button("share")
        pid, master, url = self.share(1, b"\r")
        os.write(master, click(y, x))
        self.read_until(master, b"3/3")
        self.assertTrue(self.still_running(pid, master))
        with self.assertRaises(OSError):
            self.fetch(url, master)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)

    def test_the_close_button_closes_the_menu(self):
        y, x = self.close_button("menu")
        self.configure('[qr]\ngraphics = "ascii"\n')
        pid, master = self.spawn(rows=60, columns=100)
        self.read_until(master, b"3/3")
        os.write(master, b"s")
        self.read_until(master, b"What to share?")
        os.write(master, click(y, x))
        time.sleep(0.2)
        os.write(master, b"q")
        self.assertEqual(self.wait_exit(pid, master), 0)


if __name__ == "__main__":
    unittest.main()
