#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Liav A

"""A small interactive client for ufedm-server. Needs pycurl and cbor2."""

import argparse
import cmd
import errno
import glob
import os
import shlex
import sys
import time
from io import BytesIO

import cbor2
import pycurl

try:
    import readline
except ImportError:
    readline = None

MIB = 1024 * 1024


class ClientError(Exception):
    pass


class HTTPClient:
    """One persistent HTTP/2 connection."""

    def __init__(self, url):
        self.multi = pycurl.CurlMulti()
        self.curl = pycurl.Curl()
        self.curl.setopt(pycurl.HTTP_VERSION,
                         pycurl.CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE)
        self.curl.setopt(pycurl.NOSIGNAL, 1)
        self.curl.setopt(pycurl.TCP_NODELAY, 1)
        self.curl.setopt(pycurl.CONNECTTIMEOUT, 5)

        if url.startswith("unix:"):
            self.curl.setopt(pycurl.UNIX_SOCKET_PATH, url[len("unix:"):])
            url = "http://localhost"
        self.base_url = url.rstrip("/")

    def post(self, path, data=b""):
        body = BytesIO()
        self.curl.setopt(pycurl.URL, self.base_url + path)
        self.curl.setopt(pycurl.POST, 1)
        self.curl.setopt(pycurl.POSTFIELDS, data)
        self.curl.setopt(pycurl.WRITEFUNCTION, body.write)
        self._perform()

        status = self.curl.getinfo(pycurl.RESPONSE_CODE)
        content_type = self.curl.getinfo(pycurl.CONTENT_TYPE)
        result = body.getvalue()
        if content_type == "application/cbor":
            result = cbor2.loads(result)
        if status != 200:
            raise ClientError(self._describe_error(status, result))
        return result

    def _perform(self):
        # Curl.perform() can't be interrupted while it waits for the server,
        # but this loop can.
        self.multi.add_handle(self.curl)
        try:
            running = 1
            while running:
                _, running = self.multi.perform()
                if running:
                    self.multi.select(1.0)
            _, _, failed = self.multi.info_read()
            if failed:
                raise ClientError(failed[0][2])
        finally:
            self.multi.remove_handle(self.curl)

    @staticmethod
    def _describe_error(status, result):
        if isinstance(result, dict):
            # Requests that the server can't parse have a negative errno
            code = abs(result.get("positive_errno", 0))
            name = errno.errorcode.get(code, code)
            reason = result.get("reason", "").strip()
            return f"HTTP {status}, {name}: {reason}"
        return result.decode(errors="replace").strip() or f"HTTP {status}"

    def close(self):
        self.curl.close()
        self.multi.close()


class Progress:
    """Shows how far a transfer got, also when it fails or is interrupted."""

    def __init__(self, unit, total, unit_size):
        self.unit = unit
        self.total = total
        self.unit_size = unit_size
        self.done = 0
        self.is_tty = sys.stdout.isatty()

    def __enter__(self):
        self.start = self.last = time.perf_counter()
        return self

    def __exit__(self, *_):
        self._print("\n")

    def advance(self):
        self.done += 1
        now = time.perf_counter()
        if self.is_tty and now - self.last >= 0.2:
            self.last = now
            self._print("")

    def _print(self, end):
        size = self.done * self.unit_size
        elapsed = max(time.perf_counter() - self.start, 1e-9)
        start = "\r" if self.is_tty else ""
        print(f"{start}"
              f"{self.done}/{self.total} {self.unit}s, {size:,} bytes, "
              f"{size / elapsed / MIB:.2f} MiB/s", end=end, flush=True)


def parse_number(text):
    try:
        number = int(text, 0)
    except ValueError:
        number = -1
    if number < 0:
        raise ClientError(f"not a valid number: {text}")
    return number


class Shell(cmd.Cmd):
    intro = "Type help for a list of commands."

    def __init__(self, url):
        super().__init__()
        self.client = HTTPClient(url)
        self.location = None
        self.uuid = None
        self.failed = False
        self.interactive = False
        self._update_prompt()

    # Helpers

    def _update_prompt(self):
        self.prompt = f"ufedm {self.location or '(no device)'}> "

    def _query(self, location):
        return self.client.post(f"/query_device/{location}")

    def _device(self):
        """Fetch the current state of the selected device."""
        if not self.location:
            raise ClientError("no device is selected, see: help use")
        device = self._query(self.location)
        if device["uuid"] != self.uuid:
            raise ClientError("the device was replaced by another one, "
                              f"select it again with: use {self.location}")
        return device

    def _loaded_device(self):
        device = self._device()
        if not device["owned"]:
            raise ClientError("no configuration is loaded, see: help load")
        return device

    def _path(self, command, *args):
        return "/".join(["", command, self.location, self.uuid, *map(str, args)])

    @staticmethod
    def _unit(name, device):
        """Return the size and count of blocks or pages."""
        pages = device["total_pages_count"]
        blocks = device["eraseblocks_count"]
        if name == "page":
            return device["page_data_size"], pages
        if name == "block":
            return device["page_data_size"] * (pages // blocks), blocks
        raise ClientError(f"expected block or page, not {name}")

    @staticmethod
    def _check_range(name, start, count, total):
        if count == 0 or start + count > total:
            raise ClientError(f"the device has {total} {name}s, can't use "
                              f"{count} starting from {start}")

    @staticmethod
    def _args(line, minimum, maximum):
        try:
            args = shlex.split(line)
        except ValueError as e:
            raise ClientError(str(e)) from None
        if not minimum <= len(args) <= maximum:
            raise ClientError("wrong number of arguments, see help")
        return args

    def _confirm(self, question):
        if not self.interactive:
            return True
        return input(f"{question} Type yes to continue: ").strip() == "yes"

    # Commands

    def do_ping(self, line):
        """ping
        Show the version of the server."""
        self._args(line, 0, 0)
        print(self.client.post("/ping").decode().strip())

    def do_platform(self, line):
        """platform
        Show the platform that the server runs on."""
        self._args(line, 0, 0)
        print(self.client.post("/query_platform").decode().strip())

    def do_devices(self, line):
        """devices
        List all devices. The first column is the location for "use"."""
        self._args(line, 0, 0)
        for location, device in self._locations():
            print(f"{location}  {device['vendor_name']} "
                  f"{device['chip_name']}, "
                  f"{device['total_data_size'] / MIB:g} MiB")

    def _locations(self):
        for bus in self.client.post("/query_devices")["adapters"]:
            for device in bus["devices"]:
                yield (f"{bus['bus_type']}/{bus['bus_num']}/"
                       f"{device['slot_idx']}", device)

    def do_use(self, line):
        """use BUS_TYPE/BUS_NUMBER/SLOT
        Select a device, for example: use 0/0/0"""
        location, = self._args(line, 1, 1)
        parts = [str(parse_number(part)) for part in location.split("/")]
        if len(parts) != 3:
            raise ClientError("expected BUS_TYPE/BUS_NUMBER/SLOT")
        location = "/".join(parts)
        self.uuid = self._query(location)["uuid"]
        self.location = location
        self._update_prompt()

    def use_first_device(self):
        location = next((loc for loc, _ in self._locations()), None)
        if location:
            self.do_use(location)

    def do_info(self, line):
        """info
        Show the details of the selected device."""
        self._args(line, 0, 0)
        device = self._device()
        block_size, _ = self._unit("block", device)
        for name, value in device.items():
            print(f"{name + ':':20}{value}")
        print(f"{'block_data_size:':20}{block_size}")

    def do_load(self, line):
        """load FILE
        Load a JSON configuration. It replaces the configuration of the
        device, if there is one already."""
        path, = self._args(line, 1, 1)
        with open(path, "rb") as f:
            config = f.read()
        owned = self._device()["owned"]
        self.client.post(self._path("reload_mtd" if owned else "load_mtd"),
                         config)
        print("Configuration replaced." if owned else "Configuration loaded.")

    def do_unload(self, line):
        """unload
        Unload the configuration of the device."""
        self._args(line, 0, 0)
        self._device()
        self.client.post(self._path("unload_mtd"))
        print("Configuration unloaded.")

    def do_read(self, line):
        """read block|page FILE [START [COUNT]]
        Read blocks or pages into a file. Reads until the end of the device
        if there is no COUNT."""
        name, path, *numbers = self._args(line, 2, 4)
        device = self._loaded_device()
        size, total = self._unit(name, device)
        start, count = self._range(numbers, total)
        self._check_range(name, start, count, total)

        with open(path, "wb") as f, Progress(name, count, size) as progress:
            for i in range(count):
                data = self.client.post(self._path(
                    f"read_{name}", device["cookie"], start + i))
                if len(data) != size:
                    raise ClientError(f"{name} {start + i}: expected {size} "
                                      f"bytes, got {len(data)}")
                f.write(data)
                progress.advance()

    @staticmethod
    def _range(numbers, total):
        numbers = [parse_number(number) for number in numbers]
        start = numbers[0] if numbers else 0
        count = numbers[1] if len(numbers) > 1 else max(total - start, 0)
        return start, count

    def do_write(self, line):
        """write block|page FILE [START]
        Write a file to blocks or pages. This doesn't erase them first."""
        name, path, *numbers = self._args(line, 2, 3)
        device = self._loaded_device()
        size, total = self._unit(name, device)
        start = parse_number(numbers[0]) if numbers else 0

        with open(path, "rb") as f:
            length = os.fstat(f.fileno()).st_size
            if length == 0 or length % size:
                raise ClientError(f"the size of the file ({length}) isn't a "
                                  f"multiple of the {name} size ({size})")
            count = length // size
            self._check_range(name, start, count, total)

            with Progress(name, count, size) as progress:
                for i in range(count):
                    self.client.post(self._path(
                        f"write_{name}", device["cookie"], start + i),
                        f.read(size))
                    progress.advance()

    def do_erase(self, line):
        """erase BLOCK [COUNT]
        erase all
        Erase blocks, or the whole device. This needs a configuration, but
        erases in the same way with any of them."""
        args = self._args(line, 1, 2)
        device = self._loaded_device()
        cookie = device["cookie"]
        if args == ["all"]:
            if self._confirm(f"This erases all of {self.location}."):
                self.client.post(self._path("erase_all_blocks", cookie))
                print("All blocks were erased.")
            return

        start = parse_number(args[0])
        count = parse_number(args[1]) if len(args) > 1 else 1
        self._check_range("block", start, count, device["eraseblocks_count"])
        for block in range(start, start + count):
            self.client.post(self._path("erase_block", cookie, block))
        print(f"Erased {count} block{'s' if count > 1 else ''}.")

    def do_dump(self, line):
        """dump PAGE
        Show the data of a page."""
        number, = self._args(line, 1, 1)
        page = parse_number(number)
        device = self._loaded_device()
        self._check_range("page", page, 1, device["total_pages_count"])
        data = self.client.post(
            self._path("read_page", device["cookie"], page))

        previous = None
        for offset in range(0, len(data), 16):
            row = data[offset:offset + 16]
            # Like hexdump, show repeating lines only once
            if row == previous:
                if not repeating:
                    print("*")
                repeating = True
                continue
            previous, repeating = row, False
            text = "".join(chr(b) if 32 <= b < 127 else "." for b in row)
            print(f"{offset:08x}  {row.hex(' '):47}  |{text}|")
        print(f"{len(data):08x}")

    def do_exit(self, line):
        """exit
        Leave. Ctrl-D does the same. Configurations stay loaded."""
        return True

    def do_EOF(self, line):
        print()
        return True

    # Behaviour of the shell

    def onecmd(self, line):
        self.failed = True
        try:
            stop = super().onecmd(line)
            self.failed = False
            return stop
        except (ClientError, pycurl.error, OSError) as e:
            print(f"Error: {e}", file=sys.stderr)
        except KeyboardInterrupt:
            print("\nInterrupted.", file=sys.stderr)
        return False

    def default(self, line):
        raise ClientError(f"unknown command: {line.split()[0]}")

    def emptyline(self):
        # The default is to run the last command again
        pass

    def get_names(self):
        return [name for name in super().get_names() if name != "do_EOF"]

    def _complete_path(self, text, *_):
        return [path + "/" if os.path.isdir(path) else path
                for path in glob.glob(glob.escape(text) + "*")]

    complete_load = complete_read = complete_write = _complete_path

    def run(self):
        self.interactive = True
        if readline:
            # Complete whole paths
            readline.set_completer_delims(" \t\n")
        print(self.intro)
        while True:
            try:
                self.cmdloop(intro="")
                return
            except KeyboardInterrupt:
                print()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-u", "--url", default="http://localhost:8080",
                        help="server URL, or unix:PATH for a Unix socket "
                             "(default: %(default)s)")
    parser.add_argument("-e", "--execute", metavar="COMMAND", action="append",
                        help="run a command and exit, can be repeated. Stops "
                             "at the first failure and never asks questions.")
    args = parser.parse_args()

    shell = Shell(args.url)
    try:
        try:
            shell.use_first_device()
        except ClientError as e:
            print(f"Error: {e}", file=sys.stderr)
            return 1

        if not args.execute:
            shell.run()
            return 0
        for command in args.execute:
            if shell.onecmd(command):
                break
            if shell.failed:
                return 1
        return 0
    finally:
        shell.client.close()


if __name__ == "__main__":
    sys.exit(main())
