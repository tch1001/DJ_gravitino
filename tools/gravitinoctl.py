#!/usr/bin/env python3
"""Call the running Gravitino app through its same-user local socket."""
import argparse
import json
import os
import socket
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("method", nargs="?", default="help")
    parser.add_argument("params", nargs="?", default="{}", help="JSON object, or - to read stdin")
    parser.add_argument("--socket", default=os.environ.get("GRAVITINO_IPC_SOCKET", os.path.expanduser("~/.gravitino/ipc/control.sock")))
    parser.add_argument("--timeout", type=float, default=10)
    args = parser.parse_args()
    try:
        params = json.loads(sys.stdin.read() if args.params == "-" else args.params)
        if not isinstance(params, dict):
            raise ValueError("params must be a JSON object")
        data = json.dumps({"jsonrpc": "2.0", "id": 1, "method": args.method, "params": params}, allow_nan=False).encode() + b"\n"
        if len(data) > 1024 * 1024:
            raise ValueError("request exceeds 1 MiB")
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.settimeout(args.timeout)
            client.connect(args.socket)
            client.sendall(data)
            received = bytearray()
            while b"\n" not in received:
                block = client.recv(65536)
                if not block:
                    raise ValueError("app disconnected before replying")
                received.extend(block)
                if len(received) > 8 * 1024 * 1024:
                    raise ValueError("response exceeds 8 MiB")
        response = json.loads(received.split(b"\n", 1)[0])
        if response.get("jsonrpc") != "2.0" or response.get("id") != 1:
            raise ValueError("invalid response")
        if "error" in response:
            print(json.dumps(response["error"], indent=2), file=sys.stderr)
            return 1
        print(json.dumps(response["result"], indent=2, ensure_ascii=False))
        return 0
    except (OSError, ValueError) as exc:
        print(f"Gravitino IPC: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
