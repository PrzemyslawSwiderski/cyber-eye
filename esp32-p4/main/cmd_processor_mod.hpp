#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "h264_streamer_mod.hpp"

namespace cmd_processor
{
  inline constexpr const char *TAG = "CMD_PROCESSOR";

  class CommandProcessor
  {
  public:
    explicit CommandProcessor(h264_streamer::Streamer &streamer)
        : streamer_(streamer) {}

    static esp_err_t handle_packet(const uint8_t *data, size_t size,
                                   const sockaddr_in &sender, void *context)
    {
      if (!context)
        return ESP_ERR_INVALID_ARG;
      return static_cast<CommandProcessor *>(context)->process(data, size, sender);
    }

  private:
    h264_streamer::Streamer &streamer_;

    esp_err_t process(const uint8_t *data, size_t size, const sockaddr_in &sender)
    {
      if (!data || size == 0)
        return ESP_ERR_INVALID_ARG;

      size_t position = 0;
      while (position < size && std::isspace(static_cast<unsigned char>(data[position])))
        ++position;
      const size_t command_start = position;
      while (position < size && !std::isspace(static_cast<unsigned char>(data[position])))
        ++position;
      const size_t command_size = position - command_start;
      if (command_size == 0)
        return ESP_ERR_INVALID_ARG;
      if (command_size >= 16)
        return ESP_ERR_NOT_SUPPORTED;

      char command[16]{};
      for (size_t i = 0; i < command_size; ++i)
        command[i] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(data[command_start + i])));

      if (std::strcmp(command, "start") == 0)
        return streamer_.start_stream(sender);
      if (std::strcmp(command, "stop") == 0)
        return streamer_.stop_stream();
      if (std::strcmp(command, "reboot") == 0)
      {
        streamer_.stop_stream();
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_restart();
        return ESP_OK;
      }

      ESP_LOGW(TAG, "Unknown UDP command: %s", command);
      return ESP_ERR_NOT_SUPPORTED;
    }
  };
}
