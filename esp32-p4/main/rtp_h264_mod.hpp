#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esp_err.h"
#include "esp_log.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

namespace rtp_h264
{
  inline constexpr const char *TAG = "RTP_H264";
  inline constexpr size_t RTP_HEADER_SIZE = 12;
  inline constexpr size_t RTP_MAX_PAYLOAD_SIZE = 1400;
  inline constexpr size_t RTP_MAX_PACKET_SIZE = RTP_HEADER_SIZE + RTP_MAX_PAYLOAD_SIZE;
  inline constexpr uint8_t H264_PAYLOAD_TYPE = 96;
  inline constexpr uint32_t CLOCK_RATE = 90000;

  class Packetizer
  {
  public:
    explicit Packetizer(uint32_t ssrc = 0x12345678) : ssrc_(ssrc) {}

    esp_err_t send_frame(int socket_fd, const sockaddr_in &destination,
                         const uint8_t *data, size_t size, uint64_t timestamp_us)
    {
      if (socket_fd < 0 || !data || size == 0)
        return ESP_ERR_INVALID_ARG;

      const uint64_t timestamp_ticks =
          (timestamp_us / 1000000ULL) * CLOCK_RATE +
          ((timestamp_us % 1000000ULL) * CLOCK_RATE) / 1000000ULL;
      const uint32_t timestamp = static_cast<uint32_t>(timestamp_ticks);

      size_t start_index = 0;
      size_t start_code_size = 0;
      if (!find_start_code(data, size, 0, start_index, start_code_size))
        return send_nal(socket_fd, destination, data, size, timestamp, true);

      size_t nal_start = start_index + start_code_size;
      while (nal_start < size)
      {
        size_t next_start = 0;
        size_t next_start_code_size = 0;
        const bool has_next = find_start_code(data, size, nal_start + 1,
                                              next_start, next_start_code_size);
        const size_t nal_end = has_next ? next_start : size;
        if (nal_end > nal_start)
        {
          esp_err_t err = send_nal(socket_fd, destination, data + nal_start,
                                   nal_end - nal_start, timestamp, !has_next);
          if (err != ESP_OK)
            return err;
        }

        if (!has_next)
          break;
        nal_start = next_start + next_start_code_size;
      }

      return ESP_OK;
    }

  private:
    uint32_t ssrc_;
    uint16_t sequence_number_ = 0;

    static bool find_start_code(const uint8_t *data, size_t size, size_t from,
                                size_t &index, size_t &code_size)
    {
      for (size_t i = from; i < size && size - i >= 3; ++i)
      {
        if (data[i] != 0 || data[i + 1] != 0)
          continue;

        if (size - i >= 4 && data[i + 2] == 0 && data[i + 3] == 1)
        {
          index = i;
          code_size = 4;
          return true;
        }
        if (data[i + 2] == 1)
        {
          index = i;
          code_size = 3;
          return true;
        }
      }
      return false;
    }

    esp_err_t send_nal(int socket_fd, const sockaddr_in &destination,
                       const uint8_t *nal, size_t nal_size,
                       uint32_t timestamp, bool last_nal)
    {
      if (nal_size == 0)
        return ESP_OK;

      const uint8_t nal_header = nal[0];
      const uint8_t nal_type = nal_header & 0x1F;
      if (nal_type == 0 || nal_type >= 24)
        return ESP_OK;

      if (nal_size <= RTP_MAX_PAYLOAD_SIZE)
        return send_payload(socket_fd, destination, nal, nal_size, timestamp, last_nal);

      constexpr size_t FU_HEADER_SIZE = 2;
      const size_t fragment_size = RTP_MAX_PAYLOAD_SIZE - FU_HEADER_SIZE;
      const uint8_t fu_indicator = (nal_header & 0xE0) | 28;
      const uint8_t *fragment = nal + 1;
      size_t remaining = nal_size - 1;
      bool first_fragment = true;

      while (remaining > 0)
      {
        const size_t chunk_size = remaining < fragment_size ? remaining : fragment_size;
        const bool last_fragment = chunk_size == remaining;
        uint8_t packet[RTP_MAX_PACKET_SIZE];
        write_header(packet, timestamp, last_fragment && last_nal);
        packet[RTP_HEADER_SIZE] = fu_indicator;
        packet[RTP_HEADER_SIZE + 1] =
            (first_fragment ? 0x80 : 0) |
            (last_fragment ? 0x40 : 0) |
            nal_type;
        std::memcpy(packet + RTP_HEADER_SIZE + FU_HEADER_SIZE, fragment, chunk_size);

        esp_err_t err = send_packet(socket_fd, destination, packet,
                                    RTP_HEADER_SIZE + FU_HEADER_SIZE + chunk_size);
        if (err != ESP_OK)
          return err;

        fragment += chunk_size;
        remaining -= chunk_size;
        first_fragment = false;
      }
      return ESP_OK;
    }

    esp_err_t send_payload(int socket_fd, const sockaddr_in &destination,
                           const uint8_t *payload, size_t payload_size,
                           uint32_t timestamp, bool marker)
    {
      uint8_t packet[RTP_MAX_PACKET_SIZE];
      write_header(packet, timestamp, marker);
      std::memcpy(packet + RTP_HEADER_SIZE, payload, payload_size);
      return send_packet(socket_fd, destination, packet, RTP_HEADER_SIZE + payload_size);
    }

    void write_header(uint8_t *packet, uint32_t timestamp, bool marker)
    {
      packet[0] = 2 << 6;
      packet[1] = (marker ? 0x80 : 0) | H264_PAYLOAD_TYPE;
      packet[2] = static_cast<uint8_t>(sequence_number_ >> 8);
      packet[3] = static_cast<uint8_t>(sequence_number_);
      packet[4] = static_cast<uint8_t>(timestamp >> 24);
      packet[5] = static_cast<uint8_t>(timestamp >> 16);
      packet[6] = static_cast<uint8_t>(timestamp >> 8);
      packet[7] = static_cast<uint8_t>(timestamp);
      packet[8] = static_cast<uint8_t>(ssrc_ >> 24);
      packet[9] = static_cast<uint8_t>(ssrc_ >> 16);
      packet[10] = static_cast<uint8_t>(ssrc_ >> 8);
      packet[11] = static_cast<uint8_t>(ssrc_);
      ++sequence_number_;
    }

    static esp_err_t send_packet(int socket_fd, const sockaddr_in &destination,
                                 const uint8_t *packet, size_t packet_size)
    {
      const int sent = sendto(socket_fd, packet, packet_size, 0,
                              reinterpret_cast<const sockaddr *>(&destination),
                              sizeof(destination));
      if (sent == static_cast<int>(packet_size))
        return ESP_OK;

      ESP_LOGE(TAG, "Failed to send RTP packet (errno=%d: %s)", errno, std::strerror(errno));
      return ESP_FAIL;
    }
  };
}
