#!/usr/bin/env python3

import argparse
import pycurl
import cbor2
import sys
import os
import time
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
        self.curl.setopt(
            pycurl.POSTFIELDS,
            data if data is not None else b""
        )

        self.curl.perform()

        status = self.curl.getinfo(pycurl.RESPONSE_CODE)

        if status >= 400:
            raise RuntimeError(f"HTTP {status}: {path}")

        return self.buffer.getvalue()

    def close(self):
        self.curl.close()


def main():
    parser = argparse.ArgumentParser(
        description="Write a NAND image page by page"
    )

    parser.add_argument(
        "-u", "--url",
        default="http://localhost:8080"
    )

    parser.add_argument(
        "-c", "--config",
        default="./libs/ufedmd/configs/linux-ecc-hamming-512mb-nand.json"
    )

    parser.add_argument(
        "-i", "--input",
        default="./nand.bin"
    )

    parser.add_argument(
        "-s", "--page-size",
        type=int,
        required=True,
        help="NAND page size in bytes"
    )

    parser.add_argument(
        "-p", "--start-page",
        type=int,
        default=0,
        help="First NAND page to write (default: 0)"
    )

    parser.add_argument(
        "--no-load",
        action="store_true",
        help="Skip NAND configuration loading"
    )

    parser.add_argument(
        "--progress-interval",
        type=int,
        default=100,
        help="Print progress every N pages (default: 100)"
    )

    args = parser.parse_args()

    if args.page_size <= 0:
        parser.error("--page-size must be greater than zero")

    if args.start_page < 0:
        parser.error("--start-page cannot be negative")

    if args.progress_interval <= 0:
        parser.error("--progress-interval must be greater than zero")

    if not os.path.isfile(args.input):
        parser.error(f"Input file not found: {args.input}")

    file_size = os.path.getsize(args.input)

    if file_size == 0:
        parser.error("Input file is empty")

    if file_size % args.page_size != 0:
        parser.error(
            f"Input size ({file_size}) is not a multiple "
            f"of page size ({args.page_size})"
        )

    total_pages = file_size // args.page_size

    client = HTTPClient(args.url)

    try:
        # Query device
        device = cbor2.loads(
            client.post("/query_device/0/0/0")
        )

        uuid_dev = device["uuid"]
        print(f"Device UUID: {uuid_dev}")

        # Load NAND configuration
        if not args.no_load:
            with open(args.config, "rb") as f:
                config = f.read()

            print("Loading NAND configuration...")

            try:
                client.post(
                    f"/load_mtd/0/0/0/{uuid_dev}",
                    config
                )
                print("Configuration loaded.")

            except RuntimeError as e:
                if "HTTP 500" not in str(e):
                    raise

                print("Configuration already loaded; reloading...")

                client.post(
                    f"/reload_mtd/0/0/0/{uuid_dev}",
                    config
                )

                print("Configuration reloaded.")

        # Query session
        session = cbor2.loads(
            client.post("/query_device/0/0/0")
        )

        session_cookie = session["cookie"]

        print(f"Input:       {args.input}")
        print(f"File size:   {file_size:,} bytes")
        print(f"Page size:   {args.page_size:,} bytes")
        print(f"Total pages: {total_pages:,}")
        print(f"Start page:  {args.start_page}")
        print()

        # Write image page by page
        start = time.perf_counter()
        written_bytes = 0

        with open(args.input, "rb") as f:
            for i in range(total_pages):
                page_number = args.start_page + i

                page_data = f.read(args.page_size)

                client.post(
                    f"/write_page/0/0/0/"
                    f"{uuid_dev}/{session_cookie}/{page_number}",
                    page_data
                )

                written_bytes += len(page_data)

                if (
                    (i + 1) % args.progress_interval == 0
                    or i + 1 == total_pages
                ):
                    elapsed = time.perf_counter() - start
                    speed = written_bytes / elapsed / (1024 * 1024)

                    print(
                        f"\rPages: {i + 1}/{total_pages} "
                        f"({(i + 1) * 100 / total_pages:.1f}%) "
                        f"- {speed:.2f} MiB/s",
                        end="",
                        flush=True
                    )

        elapsed = time.perf_counter() - start

        print("\n\nWrite completed!")
        print(f"Pages written: {total_pages:,}")
        print(f"Bytes written: {written_bytes:,}")
        print(f"Elapsed time:  {elapsed:.3f}s")
        print(
            f"Throughput:    "
            f"{written_bytes / elapsed / (1024 * 1024):.2f} MiB/s"
        )

    finally:
        client.close()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nInterrupted.", file=sys.stderr)
        sys.exit(130)
    except Exception as e:
        print(f"\nError: {e}", file=sys.stderr)
        sys.exit(1)
