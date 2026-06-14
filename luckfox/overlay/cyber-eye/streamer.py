#!/usr/bin/env python3
"""
Streamer: runs the H264 FIFO -> RTP pipeline in a background thread,
so it can be started/stopped on demand via control commands.
"""

import logging
import threading
import time

from h264_reader import H264FifoReader, is_frame_nal
from rtp_h264 import RtpH264Packetizer, make_timestamp

logger = logging.getLogger(__name__)


class FpsCounter:
    def __init__(self, report_interval=1.0):
        self.report_interval = report_interval
        self.total_bytes = 0
        self.frame_count = 0
        self.start_time = time.time()
        self.last_report = self.start_time

        # last computed values, exposed for status queries
        self.last_fps = 0.0
        self.last_kbps = 0.0

    def update(self, nal_size, is_frame):
        self.total_bytes += nal_size
        if is_frame:
            self.frame_count += 1

    def maybe_report(self):
        now = time.time()
        elapsed = now - self.last_report
        if elapsed >= self.report_interval:
            self.last_fps = self.frame_count / elapsed if elapsed > 0 else 0
            total_elapsed = now - self.start_time
            self.last_kbps = (self.total_bytes * 8 / 1000) / total_elapsed \
                if total_elapsed > 0 else 0
            logger.info(f"FPS: {self.last_fps:.2f} | "
                        f"total_bytes: {self.total_bytes} | "
                        f"avg_bitrate: {self.last_kbps:.1f} kbps")
            self.frame_count = 0
            self.last_report = now


class Streamer:
    def __init__(self, fifo_path, dest_ip, dest_port):
        self.fifo_path = fifo_path
        self.dest_ip = dest_ip
        self.dest_port = dest_port

        self._thread = None
        self._stop_event = threading.Event()
        self._fps = FpsCounter()
        self._reader = None

    def start(self):
        if self._thread is not None and self._thread.is_alive():
            raise RuntimeError("already running")

        self._stop_event.clear()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def stop(self):
        self._stop_event.set()
        if self._reader is not None:
            self._reader.close()
        if self._thread is not None:
            self._thread.join(timeout=2)
        self._thread = None

    def is_running(self):
        return self._thread is not None and self._thread.is_alive()

    def get_stats(self):
        return {
            "dest": f"{self.dest_ip}:{self.dest_port}",
            "fps": self._fps.last_fps,
            "kbps": self._fps.last_kbps,
        }

    def _run(self):
        logger.info(f"Streamer starting, fifo={self.fifo_path}, "
                     f"dest={self.dest_ip}:{self.dest_port}")

        rtp = RtpH264Packetizer(self.dest_ip, self.dest_port)
        start_time = time.time()

        try:
            self._reader = H264FifoReader(self.fifo_path)
            with self._reader as reader:
                logger.info("Reader attached. Streaming...")
                for nal, nal_type in reader.nals():
                    if self._stop_event.is_set():
                        break

                    self._fps.update(len(nal), is_frame_nal(nal_type))

                    timestamp = make_timestamp(start_time)
                    rtp.send_nal(nal, timestamp)

                    self._fps.maybe_report()
        except Exception:
            logger.exception("Streamer error")
        finally:
            rtp.close()
            self._reader = None
            logger.info("Streamer stopped")
