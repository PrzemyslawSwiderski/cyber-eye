#!/usr/bin/env python3
"""
Reads an H.264 Annex B elementary stream from a FIFO and yields complete NAL units.
"""

import os
import select


# NAL unit types of interest (Table 7-1, H.264 spec)
NAL_TYPE_SLICE_NON_IDR = 1
NAL_TYPE_SLICE_IDR = 5
NAL_TYPE_SPS = 7
NAL_TYPE_PPS = 8

FRAME_NAL_TYPES = (NAL_TYPE_SLICE_NON_IDR, NAL_TYPE_SLICE_IDR)

START_CODE = b"\x00\x00\x00\x01"


class H264FifoReader:
    def __init__(self, fifo_path, chunk_size=65536, select_timeout=0.05):
        self.fifo_path = fifo_path
        self.chunk_size = chunk_size
        self.select_timeout = select_timeout
        self._buf = b""
        self._fd = None
        self._stopped = False

    def open(self):
        if not os.path.exists(self.fifo_path):
            os.mkfifo(self.fifo_path)
        # open read-write to avoid blocking on open() when no writer is
        # attached yet, and to avoid EOF when the writer briefly closes
        self._fd = os.open(self.fifo_path, os.O_RDWR | os.O_NONBLOCK)
        return self

    def close(self):
        self._stopped = True

    def __enter__(self):
        return self.open()

    def __exit__(self, exc_type, exc_val, exc_tb):
        self.close()

    def nals(self):
        """
        Generator yielding (nal_bytes, nal_type) tuples.
        nal_bytes does NOT include the start code.
        Blocks (with periodic timeout) waiting for data; stops when close()
        is called from another thread.
        """
        if self._fd is None:
            self.open()

        pos = 0
        while not self._stopped:
            fd = self._fd
            if fd is None:
                break

            try:
                rlist, _, _ = select.select([fd], [], [], self.select_timeout)
            except (OSError, ValueError):
                break

            if not rlist:
                continue

            if self._fd is None:
                break

            try:
                chunk = os.read(fd, self.chunk_size)
            except (OSError, ValueError):
                break

            if not chunk:
                continue

            self._buf += chunk

            while True:
                start = self._buf.find(START_CODE, pos)
                if start == -1:
                    break
                next_start = self._buf.find(START_CODE, start + 4)
                if next_start == -1:
                    break
                nal = self._buf[start + 4:next_start]
                if nal:
                    nal_type = nal[0] & 0x1F
                    yield nal, nal_type
                pos = next_start

            if pos > 0:
                self._buf = self._buf[pos:]
                pos = 0


def is_frame_nal(nal_type):
    return nal_type in FRAME_NAL_TYPES
