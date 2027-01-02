#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Liav A

"""Test ufedm-server with an emulated NAND device. Needs pycurl and cbor2."""

import argparse
import contextlib
import filecmp
import importlib.util
import json
import os
import platform
import random
import signal
import socket
import subprocess
import sys
import tempfile
import time
import traceback
from pathlib import Path

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parent
CONFIG = ROOT / "libs/ufedmd/configs/linux-ecc-hamming-nand.json"

PAGE_SIZE = 2048
OOB_SIZE = 64
PAGES_PER_BLOCK = 64
BLOCKS = 64
BLOCK_SIZE = PAGE_SIZE * PAGES_PER_BLOCK

LOCATION = "0/0/0"

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location(
    "ufedm_client", TESTS / "ufedm-client.py")
ufedm_client = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ufedm_client)


class Failure(Exception):
    pass


def check(condition, message):
    if not condition:
        raise Failure(message)


class Context:
    """A running server, and a directory for the files of one test."""

    def __init__(self, server, directory):
        self.directory = directory
        self.backing = directory / "nand.bin"
        self.socket_path = directory / "server.sock"
        self.log_path = directory / "server.log"
        self.client = None

        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        self.url = f"http://127.0.0.1:{port}"

        ini = directory / "server.ini"
        ini.write_text(f"""[server.tcp]
host = 127.0.0.1
port = {port}

[server.ipc]
path = {self.socket_path}

[demo]
file = {self.backing}
page_data_size = {PAGE_SIZE}
page_oob_size = {OOB_SIZE}
pages_per_block = {PAGES_PER_BLOCK}
blocks_cnt = {BLOCKS}
""")

        # The example configuration is for a bigger device
        config = json.loads(CONFIG.read_text())
        for partition in config["partitions"]:
            partition["eraseblocks"]["length"] = BLOCKS
        self.config = self.file("config.json", json.dumps(config).encode())

        with open(self.log_path, "wb") as log:
            self.process = subprocess.Popen(
                [server, "-c", ini], stdout=log, stderr=subprocess.STDOUT)

    def wait_until_ready(self):
        self.client = ufedm_client.HTTPClient(self.url)
        deadline = time.monotonic() + 10
        while True:
            check(self.process.poll() is None, "the server didn't start")
            try:
                self.client.post("/ping")
                return
            except ufedm_client.ClientError:
                check(time.monotonic() < deadline, "the server doesn't answer")
                time.sleep(0.05)

    def stop(self):
        """Stop the server, which also shows if it crashed during the test."""
        if self.client:
            self.client.close()
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)
        try:
            code = self.process.wait(10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
            raise Failure("the server didn't stop") from None
        check(code == 0, f"the server exited with {code}")

    def file(self, name, data):
        path = self.directory / name
        path.write_bytes(data)
        return path

    def random_file(self, name, size):
        return self.file(name, random.randbytes(size))

    # Requests without the command line client

    def query(self):
        return self.client.post(f"/query_device/{LOCATION}")

    def load(self):
        """Load the configuration, and return the UUID and cookie."""
        uuid = self.query()["uuid"]
        reply = self.client.post(f"/load_mtd/{LOCATION}/{uuid}",
                                 self.config.read_bytes())
        return uuid, reply["cookie"]

    def check_rejected(self, path, status, data=b""):
        try:
            self.client.post(path, data)
        except ufedm_client.ClientError as e:
            check(str(e).startswith(f"HTTP {status}") or
                  str(e).startswith(f"{status} "),
                  f"{path}: expected HTTP {status}, got: {e}")
            return
        raise Failure(f"{path}: expected HTTP {status}, but it succeeded")

    # Programs

    def run(self, script, *args, fails=False):
        result = subprocess.run(
            [sys.executable, TESTS / script, *map(str, args)],
            cwd=self.directory, stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            timeout=60)
        check((result.returncode != 0) == fails,
              f"{script} {' '.join(map(str, args))} exited with "
              f"{result.returncode}:\n{result.stdout}")
        return result.stdout

    def shell(self, *commands, fails=False, url=None):
        args = ["-u", url or self.url]
        for command in commands:
            args += ["-e", command]
        return self.run("ufedm-client.py", *args, fails=fails)


def check_same(a, b):
    check(filecmp.cmp(a, b, shallow=False),
          f"{a.name} and {b.name} are different")


# Tests of the server


def test_query(t):
    check(t.client.post("/ping").startswith(b"ufedm-server"), "wrong version")
    check(t.client.post("/query_platform"), "no platform")

    adapters = t.client.post("/query_devices")["adapters"]
    check(len(adapters) == 1, f"expected one adapter, got {adapters}")
    check(len(adapters[0]["devices"]) == 1, "expected one device")

    device = t.query()
    for name, expected in {
            "total_pages_count": BLOCKS * PAGES_PER_BLOCK,
            "eraseblocks_count": BLOCKS,
            "page_data_size": PAGE_SIZE,
            "page_oob_size": OOB_SIZE,
            "total_data_size": BLOCKS * BLOCK_SIZE,
            "owned": False}.items():
        check(device[name] == expected, f"{name} is {device[name]}")
    check("cookie" not in device, "got a cookie without a configuration")


def test_wrong_location(t):
    uuid, cookie = t.load()
    config = t.config.read_bytes()
    # Only slot 0 of bus 0 exists, and these have different errors
    for location, status in ("0/0/5", 416), ("0/5/0", 410), ("1/0/0", 410):
        t.check_rejected(f"/query_device/{location}", status)
        t.check_rejected(f"/load_mtd/{location}/{uuid}", status, config)
        t.check_rejected(f"/reload_mtd/{location}/{uuid}", status, config)
        t.check_rejected(f"/unload_mtd/{location}/{uuid}", status)
        t.check_rejected(f"/erase_all_blocks/{location}/{uuid}/{cookie}",
                         status)
        t.check_rejected(f"/erase_block/{location}/{uuid}/{cookie}/0", status)
        t.check_rejected(f"/read_page/{location}/{uuid}/{cookie}/0", status)
        t.check_rejected(f"/write_page/{location}/{uuid}/{cookie}/0", status,
                         bytes(PAGE_SIZE))
    t.check_rejected("/query_device/200/0/0", 400)
    t.check_rejected("/query_device/0/0", 400)
    t.check_rejected("/no_such_command", 403)


def test_wrong_parameters(t):
    uuid, cookie = t.load()
    wrong = "11111111-1111-4111-8111-111111111111"
    pages = BLOCKS * PAGES_PER_BLOCK

    t.check_rejected(f"/read_page/{LOCATION}/{wrong}/{cookie}/0", 410)
    t.check_rejected(f"/erase_all_blocks/{LOCATION}/{wrong}/{cookie}", 410)
    t.check_rejected(f"/unload_mtd/{LOCATION}/{wrong}", 410)
    for name, size, count in (("page", PAGE_SIZE, pages),
                              ("block", BLOCK_SIZE, BLOCKS)):
        read = f"/read_{name}/{LOCATION}/{uuid}"
        write = f"/write_{name}/{LOCATION}/{uuid}"
        t.check_rejected(f"{read}/{wrong}/0", 500)
        t.check_rejected(f"{write}/{wrong}/0", 500, bytes(size))
        t.check_rejected(f"{read}/{cookie}/{count}", 500)
        t.check_rejected(f"{write}/{cookie}/{count}", 500, bytes(size))
        t.check_rejected(f"{write}/{cookie}/0", 500, bytes(size - 1))
        t.check_rejected(f"{write}/{cookie}/0", 500)
        t.check_rejected(f"{write}/{cookie}/0", 413, bytes(2 * 1024 * 1024))
    device = f"{LOCATION}/{uuid}"
    t.check_rejected(f"/erase_block/{device}/{cookie}/{BLOCKS}", 500)
    for path in (f"/erase_block/{device}/0", f"/erase_block/{device}/{cookie}",
                 f"/erase_block/{device}/{cookie}/x",
                 f"/erase_block/{device}/{cookie}/0/0",
                 f"/erase_all_blocks/{device}",
                 f"/erase_all_blocks/{device}/0",
                 f"/erase_all_blocks/{device}/{cookie}/0"):
        t.check_rejected(path, 400)


def test_erase_authority(t):
    uuid, old_cookie = t.load()
    cookie = t.client.post(f"/reload_mtd/{LOCATION}/{uuid}",
                           t.config.read_bytes())["cookie"]
    wrong = "11111111-1111-4111-8111-111111111111"
    page = f"{LOCATION}/{uuid}/{cookie}/1"

    def paths(cookie):
        return (f"/erase_block/{LOCATION}/{uuid}/{cookie}/0",
                f"/erase_all_blocks/{LOCATION}/{uuid}/{cookie}")

    for allowed in paths(cookie):
        data = random.randbytes(PAGE_SIZE)
        t.client.post(f"/write_page/{page}", data)
        for path in (*paths(wrong), *paths(old_cookie)):
            t.check_rejected(path, 500)
        check(t.client.post(f"/read_page/{page}") == data,
              "a rejected request erased the page")
        t.client.post(allowed)
        check(t.client.post(f"/read_page/{page}") == b"\xff" * PAGE_SIZE,
              "the page wasn't erased")

    # Nobody can erase a device without a configuration
    t.client.post(f"/unload_mtd/{LOCATION}/{uuid}")
    for path in paths(cookie):
        t.check_rejected(path, 500)
    t.shell("erase 0", fails=True)
    t.shell("erase all", fails=True)


def test_configurations(t):
    uuid = t.query()["uuid"]
    config = json.loads(t.config.read_text())
    load = f"/load_mtd/{LOCATION}/{uuid}"

    def changed(change):
        copy = json.loads(t.config.read_text())
        change(copy)
        return json.dumps(copy).encode()

    bad_configs = [
        b"{", b"[]", b"{}", json.dumps([config]).encode(),
        changed(lambda c: c["codecs"][0].update(type="unknown")),
        changed(lambda c: c["codecs"][0]["params"][0].update(value=1000)),
        changed(lambda c: c["codecs"].append(c["codecs"][0])),
        changed(lambda c: c["pipelines"][1]["request_mappings"].clear()),
        changed(lambda c: c["pipelines"][1]["request_mappings"].update(
            read={})),
        changed(lambda c: c["partitions"][1]["pages"].update(offset=0)),
        changed(lambda c: c["partitions"][1]["eraseblocks"].update(
            length=BLOCKS + 1)),
    ]
    for bad_config in bad_configs:
        t.check_rejected(load, 500, bad_config)
        check(not t.query()["owned"], "a bad configuration was loaded")

    _, cookie = t.load()
    check(t.query()["cookie"] == cookie, "wrong cookie")
    t.check_rejected(load, 500, t.config.read_bytes())
    reply = t.client.post(f"/reload_mtd/{LOCATION}/{uuid}",
                          t.config.read_bytes())
    check(reply["cookie"] != cookie, "the cookie didn't change")
    t.check_rejected(f"/read_page/{LOCATION}/{uuid}/{cookie}/0", 500)

    t.client.post(f"/unload_mtd/{LOCATION}/{uuid}")
    t.check_rejected(f"/unload_mtd/{LOCATION}/{uuid}", 500)
    t.check_rejected(f"/read_page/{LOCATION}/{uuid}/{reply['cookie']}/0", 500)


def test_ecc(t):
    uuid, cookie = t.load()
    data = random.randbytes(PAGE_SIZE)
    t.client.post(f"/erase_block/{LOCATION}/{uuid}/{cookie}/0")
    t.client.post(f"/write_page/{LOCATION}/{uuid}/{cookie}/1", data)

    read = f"/read_page/{LOCATION}/{uuid}/{cookie}/1"
    offset = PAGE_SIZE + OOB_SIZE + 100

    def flip(bits):
        with open(t.backing, "r+b") as f:
            f.seek(offset)
            value = f.read(1)[0]
            check(value == data[100], "the page isn't where it should be")
            f.seek(offset)
            f.write(bytes([value ^ bits]))

    # Hamming corrects one wrong bit, and detects two
    flip(0x10)
    check(t.client.post(read) == data, "the wrong bit wasn't corrected")
    with open(t.backing, "r+b") as f:
        f.seek(offset)
        f.write(data[100:101])
    flip(0x11)
    t.check_rejected(read, 500)


# Tests of the scripts, which also test the server


def test_client(t):
    output = t.shell("ping", "platform", "devices", "info")
    check(LOCATION in output and "ufedm-server" in output, output)

    t.shell("read block out.bin", fails=True)
    check("Configuration loaded" in t.shell(f"load {t.config}"), "not loaded")
    check("Configuration replaced" in t.shell(f"load {t.config}"),
          "not replaced")

    blocks = t.random_file("blocks.bin", 3 * BLOCK_SIZE)
    pages = t.random_file("pages.bin", 5 * PAGE_SIZE)
    first_page = 10 * PAGES_PER_BLOCK + 7
    t.shell("erase all", f"write block {blocks} 2",
            f"write page {pages} {first_page}",
            "read block blocks-out.bin 2 3",
            f"read page same-blocks.bin {2 * PAGES_PER_BLOCK} "
            f"{3 * PAGES_PER_BLOCK}",
            f"read page pages-out.bin {first_page} 5", "read block all.bin")
    check_same(blocks, t.directory / "blocks-out.bin")
    check_same(blocks, t.directory / "same-blocks.bin")
    check_same(pages, t.directory / "pages-out.bin")
    check((t.directory / "all.bin").stat().st_size == BLOCKS * BLOCK_SIZE,
          "the whole device wasn't read")

    # Only the block in the middle is erased
    t.shell("erase 3", "read block erased.bin 2 3")
    expected = bytearray(blocks.read_bytes())
    expected[BLOCK_SIZE:2 * BLOCK_SIZE] = b"\xff" * BLOCK_SIZE
    check((t.directory / "erased.bin").read_bytes() == expected,
          "the wrong data was erased")

    for command in ("unknown", "use 0/0/9", "use 0", f"erase {BLOCKS}",
                    "erase -1", "read block", f"read block out.bin {BLOCKS}",
                    "write block missing.bin", f"write block {pages}",
                    f"write block {blocks} {BLOCKS - 1}", "load pages.bin",
                    "dump 1000000"):
        t.shell(command, fails=True)


def test_client_unix_socket(t):
    output = t.shell("ping", "info", url=f"unix:{t.socket_path}")
    check("ufedm-server" in output, output)


def test_page_scripts(t):
    image = t.random_file("image.bin", 100 * PAGE_SIZE)
    t.run("erase_all_blocks.py", "-u", t.url, "-c", t.config)
    # The second round replaces the configuration
    for name in "first.bin", "second.bin":
        t.run("write-nand-from-file.py", "-u", t.url, "-c", t.config,
              "-i", image, "-s", PAGE_SIZE)
        t.run("dump-nand-to-file.py", "-u", t.url, "-c", t.config,
              "-o", name, "-n", 100)
        check_same(image, t.directory / name)


def test_block_scripts(t):
    image = t.random_file("image.bin", 4 * BLOCK_SIZE)
    t.run("erase_all_blocks.py", "-u", t.url, "-c", t.config)
    t.run("nand_write_blocks.py", "-u", t.url, "-c", t.config,
          "-i", image, "-s", BLOCK_SIZE, "-b", 5)
    t.run("nand_read_blocks.py", "-u", t.url, "--no-load",
          "-o", "out.bin", "-s", BLOCK_SIZE, "-b", 5, "-n", 4)
    check_same(image, t.directory / "out.bin")

    t.run("erase_all_blocks.py", "-u", t.url)
    t.run("nand_read_blocks.py", "-u", t.url, "--no-load",
          "-o", "out.bin", "-s", BLOCK_SIZE, "-b", 5, "-n", 4)
    check((t.directory / "out.bin").read_bytes() == b"\xff" * 4 * BLOCK_SIZE,
          "the blocks weren't erased")


def test_failed_start(t):
    """A demo file is removed only if the failed start created it."""
    t.stop()
    ini = (t.directory / "server.ini").read_text()
    for name, exists in (("new.bin", False), (t.backing.name, True)):
        path = t.directory / name
        before = path.read_bytes() if exists else None
        config = t.file("broken.ini", (
            ini.replace(str(t.backing), str(path)) +
            f"badblocks = {BLOCKS}\n").encode())
        result = subprocess.run([t.process.args[0], "-c", config],
                                stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL, timeout=10)
        check(result.returncode == 1,
              f"the server exited with {result.returncode}")
        check(path.exists() == exists, f"{name}: wrong file left behind")
        check(not exists or path.read_bytes() == before,
              f"{name} was changed")


def run_test(server, function):
    """Run a test with its own server, and return what went wrong."""
    with tempfile.TemporaryDirectory(prefix="ufedm-") as directory:
        context = Context(server, Path(directory))
        errors = []
        try:
            context.wait_until_ready()
            function(context)
        except Failure as e:
            errors.append(str(e))
        except Exception:  # pylint: disable=broad-except
            errors.append(traceback.format_exc())
        finally:
            try:
                context.stop()
            except Failure as e:
                errors.append(str(e))
        if errors:
            log = context.log_path.read_text(errors="replace").strip()
            errors.append(f"Output of the server:\n{log or '(empty)'}")
        return errors


def main():
    default_server = (ROOT / "build" /
                      f"{platform.machine()}-linux-{platform.release()}" /
                      "ImNANDConnector")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("filter", nargs="?", default="",
                        help="only run tests with this in their name")
    parser.add_argument("-s", "--server", type=Path, default=default_server,
                        help="server program (default: the one that build.sh "
                             "creates)")
    args = parser.parse_args()

    server = args.server.resolve()
    if not os.access(server, os.X_OK):
        parser.error(f"{server} doesn't exist, run ./build.sh first")

    tests = {name.removeprefix("test_"): function
             for name, function in globals().items()
             if name.startswith("test_") and args.filter in name}
    if not tests:
        parser.error(f"no test has {args.filter} in its name")

    failed = 0
    for name, function in tests.items():
        start = time.monotonic()
        errors = run_test(server, function)
        result = "FAIL" if errors else "PASS"
        print(f"{result} {name} ({time.monotonic() - start:.1f} s)",
              flush=True)
        for error in errors:
            print("  " + error.replace("\n", "\n  "), flush=True)
        failed += bool(errors)

    print(f"\n{len(tests) - failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    with contextlib.suppress(KeyboardInterrupt):
        sys.exit(main())
    sys.exit(130)
