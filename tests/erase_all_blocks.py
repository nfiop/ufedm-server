#!/usr/bin/env python3

import argparse
import pycurl
import cbor2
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

    def post(self, path, data=b""):
        self.buffer.seek(0)
        self.buffer.truncate(0)

        self.curl.setopt(pycurl.URL, self.base_url + path)
        self.curl.setopt(pycurl.POST, 1)
        self.curl.setopt(pycurl.POSTFIELDS, data)
        self.curl.setopt(pycurl.WRITEFUNCTION, self.buffer.write)

        self.curl.perform()

        status = self.curl.getinfo(pycurl.RESPONSE_CODE)

        if status >= 400:
            raise RuntimeError(f"HTTP {status}: {path}")

        return self.buffer.getvalue()

    def close(self):
        self.curl.close()


def main():
    parser = argparse.ArgumentParser(
        description="Erase all NAND blocks"
    )

    parser.add_argument(
        "-u", "--url",
        default="http://localhost:8080",
        help="Server URL"
    )

    parser.add_argument(
        "-c", "--config",
        default="./libs/ufedmd/configs/linux-ecc-hamming-512mb-nand.json",
        help="Configuration to load, if there isn't one already"
    )

    args = parser.parse_args()

    client = HTTPClient(args.url)

    try:
        # Query device
        device = cbor2.loads(
            client.post("/query_device/0/0/0")
        )

        uuid_dev = device["uuid"]

        print(f"Device UUID: {uuid_dev}")

        # Only the owner of the device can erase it. It doesn't matter which
        # configuration is loaded.
        if device["owned"]:
            cookie = device["cookie"]
        else:
            print("Loading NAND configuration...")
            with open(args.config, "rb") as f:
                cookie = cbor2.loads(
                    client.post(f"/load_mtd/0/0/0/{uuid_dev}", f.read())
                )["cookie"]

        print("Requesting erase of all NAND blocks...")

        # Erase all blocks
        response = client.post(
            f"/erase_all_blocks/0/0/0/{uuid_dev}/{cookie}"
        )

        print("Erase request completed.")

        # Display CBOR response if available
        try:
            result = cbor2.loads(response)
            print("Server response:")
            print(result)
        except Exception:
            if response:
                print(f"Raw response: {response.hex()}")
            else:
                print("Empty response.")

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
