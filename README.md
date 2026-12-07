# Cyber Eye Project

This repository contains several subprojects for implementing a simple video streaming solution and experimenting with inexpensive development boards.

## Subprojects

### CyberEyeApp

An Android application that receives video streams from the other devices.

### esp32-p4

An ESP-IDF project for ESP32-P4-based boards.

### frontend

A web-based video and control client.

### http

Sample HTTP client requests for testing.

### luckfox

Linux software for the Luckfox Pico Mini board.

## Video streaming overview

The transmitter's UDP control port is always **3334**. The client can send
commands from any available UDP port; the transmitter sends the RTP stream back
to that same client IP address and source port.

```mermaid
flowchart LR
    Android["CyberEyeApp<br/>Android client"]
    Transmitter["Video transmitter"]

    Android -->|"UDP commands to transmitter port 3334<br/>from any available client port"| Transmitter
    Transmitter -->|"Capture and packetize H.264 as RTP<br/>send to the command sender's client port"| Android
    Android -->|"Receive, buffer, and decode H.264"| Video["Stable low-bandwidth video"]
```

The streaming process is:

1. Android `CyberEyeApp` sends a `start` command to the transmitter's fixed UDP
   port `3334` from any available client UDP port.
2. The selected video transmitter starts capturing video.
3. The transmitter captures H.264 frames and packetizes them using the Real-time Transport Protocol (RTP).
4. It sends each RTP packet over UDP to the client's IP address and the source
   port used for the command.
5. The Android client receives and buffers the RTP packets.
6. It decodes the H.264 frames for display on the phone.
7. Sending a `stop` command over UDP ends the stream.

## Other features overview

The Luckfox transmitter accepts plain-text commands over UDP:

| Command | Description |
| --- | --- |
| `start` | Sent to the transmitter's fixed UDP port `3334`; starts the RTP stream and sends it to the IP address and source port of the command sender. |
| `stop` | Stops the active video stream. |
| `info` | Returns the transmitter status, current time, last error, chip temperature, Wi-Fi signal strength, and available memory as JSON. |
| `reboot` | Stops the stream and reboots the transmitter. |

Unknown or empty commands return an error.
