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
        self.curl.setopt(pycurl.TCP_NODELAY, 1)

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


def initialize_device(client, config_path, no_load):
    device = cbor2.loads(
        client.post("/query_device/0/0/0")
    )

    uuid = device["uuid"]

    print(f"Device UUID: {uuid}")

    if not no_load:
        with open(config_path, "rb") as f:
            config = f.read()

        print("Loading NAND configuration...")

        try:
            client.post(
                f"/load_mtd/0/0/0/{uuid}",
                config
            )
            print("Configuration loaded.")

        except RuntimeError as e:
            if "HTTP 500" not in str(e):
                raise

            print("Configuration already loaded; reloading...")

            client.post(
                f"/reload_mtd/0/0/0/{uuid}",
                config
            )

            print("Configuration reloaded.")

    session = cbor2.loads(
        client.post("/query_device/0/0/0")
    )

    return uuid, session["cookie"]


def main():
    parser = argparse.ArgumentParser(
        description="Read NAND eraseblocks"
    )

    parser.add_argument("-u", "--url",
                        default="http://localhost:8080")

    parser.add_argument("-c", "--config",
                        default="./libs/ufedmd/configs/linux-ecc-hamming-512mb-nand.json")

    parser.add_argument("-o", "--output",
                        default="nand_blocks.bin")

    parser.add_argument("-s", "--block-size",
                        type=int, required=True,
                        help="Eraseblock size in bytes")

    parser.add_argument("-n", "--blocks",
                        type=int, required=True,
                        help="Number of eraseblocks to read")

    parser.add_argument("-b", "--start-block",
                        type=int, default=0)

    parser.add_argument("--no-load",
                        action="store_true")

    parser.add_argument("--progress-interval",
                        type=int, default=100)

    args = parser.parse_args()

    if args.block_size <= 0 or args.blocks <= 0:
        parser.error("Block size and block count must be positive")

    if args.start_block < 0 or args.progress_interval <= 0:
        parser.error("Invalid starting block or progress interval")

    client = HTTPClient(args.url)

    try:
        uuid, cookie = initialize_device(
            client, args.config, args.no_load
        )

        total_bytes = 0
        start = time.perf_counter()

        print(f"Reading {args.blocks} eraseblocks...")
        print(f"Block size: {args.block_size:,} bytes")

        with open(args.output, "wb") as output:
            for i in range(args.blocks):
                block = args.start_block + i

                data = client.post(
                    f"/read_block/0/0/0/{uuid}/{cookie}/{block}"
                )

                if len(data) != args.block_size:
                    raise RuntimeError(
                        f"Block {block}: expected "
                        f"{args.block_size} bytes, got {len(data)}"
                    )

                output.write(data)
                total_bytes += len(data)

                if (
                    (i + 1) % args.progress_interval == 0
                    or i + 1 == args.blocks
                ):
                    elapsed = time.perf_counter() - start
                    speed = total_bytes / elapsed / (1024 * 1024)

                    print(
                        f"\rBlocks: {i + 1}/{args.blocks} "
                        f"- {speed:.2f} MiB/s",
                        end="", flush=True
                    )

        elapsed = time.perf_counter() - start

        print("\n\nRead completed!")
        print(f"Blocks:     {args.blocks:,}")
        print(f"Size:       {total_bytes:,} bytes")
        print(f"Time:       {elapsed:.3f}s")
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
        print(f"\nError: {e}", file=sys.stderr)
        sys.exit(1)
