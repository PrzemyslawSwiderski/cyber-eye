#!/usr/bin/env python3
"""
CmdProcessor: handles control commands for the streaming pipeline.

Commands (plain text):
  start   - start streaming to the sender's IP and port (taken from the
            UDP packet's source address)
  stop    - stop streaming
  info    - report current status
  reboot  - reboot the device
"""

import json
import logging
import subprocess
import threading
import time

from streamer import Streamer

logger = logging.getLogger(__name__)


class CmdProcessor:
    def __init__(self, fifo_path):
        self.fifo_path = fifo_path

        self._streamer = None
        self._lock = threading.Lock()
        self._last_error = ""

    def handle(self, line, sender_addr):
        """
        Process a single command line. `sender_addr` is the (ip, port)
        tuple the command was received from (used as the RTP destination
        for "start"). Returns a response string.
        """
        line = line.strip()
        if not line:
            return "ERR empty command"

        parts = line.split()
        cmd = parts[0].lower()

        if cmd == "start":
            return self._cmd_start(sender_addr)
        elif cmd == "stop":
            return self._cmd_stop()
        elif cmd == "info":
            return self._cmd_info()
        elif cmd == "reboot":
            return self._cmd_reboot()
        else:
            return f"ERR unknown command: {cmd}"

    def _cmd_start(self, sender_addr):
        with self._lock:
            if self._streamer is not None and self._streamer.is_running():
                return "ERR already running"

            dest_ip, dest_port = sender_addr

            try:
                self._streamer = Streamer(self.fifo_path, dest_ip, dest_port)
                self._streamer.start()
            except Exception as e:
                logger.exception("Failed to start streamer")
                self._last_error = str(e)
                return f"ERR {e}"

            logger.info(f"Streaming started -> {dest_ip}:{dest_port}")
            return f"OK started -> {dest_ip}:{dest_port}"

    def _cmd_stop(self):
        with self._lock:
            if self._streamer is None or not self._streamer.is_running():
                return "ERR not running"

            self._streamer.stop()
            self._streamer = None
            logger.info("Streaming stopped")
            return "OK stopped"

    def _cmd_info(self):
        with self._lock:
            now = int(time.time())

            streaming = self._streamer is not None and self._streamer.is_running()
            status = "streaming" if streaming else "ready"

            info = {
                "time": now,
                "status": status,
                "last_error": self._last_error or "",
                "temp": self._get_chip_temp(),
                "signal": self._get_wifi_signal(),
                "free_heap": self._get_free_heap(),
            }

            return json.dumps(info)

    def _get_chip_temp(self):
        try:
            with open("/sys/class/thermal/thermal_zone0/temp", "r") as f:
                return round(int(f.read().strip()) / 1000.0, 1)
        except Exception:
            return -1.0

    def _get_wifi_signal(self):
        try:
            out = subprocess.check_output(
                ["iw", "dev", "wlan0", "link"], stderr=subprocess.DEVNULL
            ).decode()
            for line in out.splitlines():
                line = line.strip()
                if line.startswith("signal:"):
                    return int(line.split()[1])
        except Exception:
            pass
        return 0

    def _get_free_heap(self):
        try:
            with open("/proc/meminfo", "r") as f:
                for line in f:
                    if line.startswith("MemAvailable:"):
                        return int(line.split()[1]) * 1024
        except Exception:
            pass
        return 0

    def _cmd_reboot(self):
        logger.info("Reboot requested")
        try:
            self.shutdown()
            subprocess.Popen(["reboot"])
            return "OK rebooting"
        except Exception as e:
            logger.exception("Failed to reboot")
            return f"ERR {e}"

    def shutdown(self):
        with self._lock:
            if self._streamer is not None:
                self._streamer.stop()
                self._streamer = None
