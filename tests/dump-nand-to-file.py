#!/usr/bin/env python3

import argparse
import pycurl
import cbor2
import time
import os
import sys
from io import BytesIO


class HTTPClient:
    def __init__(self, base_url):
        self.base_url = base_url.rstrip("/")
        self.curl = pycurl.Curl()
        self.curl.setopt(
            pycurl.HTTP_VERSION,
            pycurl.CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE
        )
        self.curl.setopt(pycurl.NOSIGNAL, 1)
        self.buffer = BytesIO()

    def post(self, path, data=None):
        self.buffer.seek(0)
        self.buffer.truncate(0)

        self.curl.setopt(pycurl.URL, self.base_url + path)
        self.curl.setopt(pycurl.POST, 1)
        self.curl.setopt(pycurl.WRITEFUNCTION, self.buffer.write)
        self.curl.setopt(pycurl.POSTFIELDS, data if data is not None else b"")

        self.curl.perform()

        status = self.curl.getinfo(pycurl.RESPONSE_CODE)

        if status >= 400:
            raise RuntimeError(f"HTTP {status}: {path}")

        return self.buffer.getvalue()

    def close(self):
        self.curl.close()


def main():
    parser = argparse.ArgumentParser(
        description="NAND dump utility using persistent HTTP/2 connection"
    )

    parser.add_argument(
        "-u", "--url",
        default="http://localhost:8080",
        help="Server URL (default: http://localhost:8080)"
    )

    parser.add_argument(
        "-c", "--config",
        default="./libs/ufedmd/configs/linux-ecc-hamming-nand.json",
        help="NAND configuration JSON"
    )

    parser.add_argument(
        "-o", "--output",
        default="test_nand.bin",
        help="Output dump filename"
    )

    parser.add_argument(
        "-n", "--pages",
        type=int,
        default=101,
        help="Number of pages to read (default: 101)"
    )

    parser.add_argument(
        "-q", "--quiet",
        action="store_true",
        help="Disable progress output"
    )

    parser.add_argument(
        "--progress-interval",
        type=int,
        default=100,
        help="Print progress every N pages (default: 100)"
    )

    args = parser.parse_args()

    if args.pages <= 0:
        parser.error("--pages must be greater than zero")

    if args.progress_interval <= 0:
        parser.error("--progress-interval must be greater than zero")

    if not os.path.isfile(args.config):
        parser.error(f"Configuration file not found: {args.config}")

    client = HTTPClient(args.url)

    try:
        # Initialize device
        device = cbor2.loads(
            client.post("/query_device/0/0/0")
        )

        uuid_dev = device["uuid"]

        if not args.quiet:
            print(f"Device UUID: {uuid_dev}")

        # Load NAND configuration
        with open(args.config, "rb") as f:
            config = f.read()

        try:
            client.post(
                f"/load_mtd/0/0/0/{uuid_dev}",
                config
            )

            if not args.quiet:
                print("NAND configuration loaded.")

        except RuntimeError as e:
            if "HTTP 500" not in str(e):
                raise

            if not args.quiet:
                print("Configuration already loaded; reloading...")

            client.post(
                f"/reload_mtd/0/0/0/{uuid_dev}",
                config
            )

            if not args.quiet:
                print("NAND configuration reloaded.")

        # Get session cookie
        session = cbor2.loads(
            client.post("/query_device/0/0/0")
        )

        session_cookie = session["cookie"]

        # Read NAND pages
        total_bytes = 0
        start = time.perf_counter()

        with open(args.output, "wb") as output:
            for page in range(args.pages):
                data = client.post(
                    f"/read_page/0/0/0/"
                    f"{uuid_dev}/{session_cookie}/{page}"
                )

                output.write(data)
                total_bytes += len(data)

                if (
                    not args.quiet
                    and (page + 1) % args.progress_interval == 0
                ):
                    elapsed = time.perf_counter() - start
                    speed = total_bytes / elapsed / (1024 * 1024)

                    print(
                        f"Page {page + 1}/{args.pages} "
                        f"- {speed:.2f} MiB/s"
                    )

        elapsed = time.perf_counter() - start

        print("\nDump completed!")
        print(f"Pages:      {args.pages}")
        print(f"Size:       {total_bytes:,} bytes")
        print(f"Time:       {elapsed:.3f} seconds")
        print(f"Throughput: {total_bytes / elapsed / (1024 * 1024):.2f} MiB/s")
        print(f"Output:     {args.output}")

    finally:
        client.close()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nInterrupted.", file=sys.stderr)
        sys.exit(130)
    except Exception as e:
        print(f"Error: {e}", file=sys.stderr)
        sys.exit(1)
