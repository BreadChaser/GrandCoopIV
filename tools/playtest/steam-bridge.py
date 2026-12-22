#!/usr/bin/env python3
"""Carries the local Steam client's IPC port (127.0.0.1:57343) into the rig's private network,
so the game's normal Steam licence check works there.

  steam-bridge.py outer SOCK   outside the namespace: unix socket -> Steam client
  steam-bridge.py inner SOCK   inside the namespace: 127.0.0.1:57343 -> unix socket
"""
import asyncio
import os
import sys

PORT = 57343


async def pump(reader, writer):
    try:
        while data := await reader.read(65536):
            writer.write(data)
            await writer.drain()
    except OSError:
        pass
    finally:
        writer.close()


async def main(side, sock):
    async def handle(reader, writer):
        try:
            r, w = await (asyncio.open_connection("127.0.0.1", PORT) if side == "outer"
                          else asyncio.open_unix_connection(sock))
        except OSError as e:
            print(f"steam-bridge {side}: {e}", flush=True)
            writer.close()
            return
        await asyncio.gather(pump(reader, w), pump(r, writer))

    if side == "outer":
        if os.path.exists(sock):
            os.unlink(sock)
        server = await asyncio.start_unix_server(handle, sock)
        os.chmod(sock, 0o600)
    else:
        server = await asyncio.start_server(handle, "127.0.0.1", PORT)
    await server.serve_forever()


asyncio.run(main(sys.argv[1], sys.argv[2]))
