#!/usr/bin/env python3
import logging
import socket
import sys

from cmd_processor import CmdProcessor

logging.basicConfig(
    filename="/tmp/cyber-eye.log",
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(message)s",
)

logger = logging.getLogger(__name__)

FIFO = "/tmp/venc.h264"

# Control socket (UDP)
CONTROL_HOST = "0.0.0.0"
CONTROL_PORT = 3334
RECV_BUF_SIZE = 1024


def main():
    cmd_processor = CmdProcessor(FIFO)

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((CONTROL_HOST, CONTROL_PORT))
    logger.info(f"Control socket (UDP) listening on {CONTROL_HOST}:{CONTROL_PORT}")

    try:
        while True:
            data, addr = sock.recvfrom(RECV_BUF_SIZE)

            line = data.decode("utf-8", errors="replace")
            logger.info(f"Received command: {line.strip()!r} from {addr}")

            response = cmd_processor.handle(line, addr)

            cmd = line.strip().split()[0].lower() if line.strip() else ""
            
            logger.info(f"Response: {response}")
            if cmd == "info":
                sock.sendto((response + "\n").encode("utf-8"), addr)

    except KeyboardInterrupt:
        pass
    finally:
        cmd_processor.shutdown()
        sock.close()


if __name__ == "__main__":
    sys.exit(main())
