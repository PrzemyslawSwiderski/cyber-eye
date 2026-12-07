#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "driver/temperature_sensor.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "h264_streamer_mod.hpp"
#include "udp_client_mod.hpp"
#include "wifi_mod.hpp"

namespace cmd_processor
{
  inline constexpr const char *TAG = "CMD_PROCESSOR";

  class CommandProcessor
  {
  public:
    CommandProcessor(h264_streamer::Streamer &streamer,
                     udp_client::CommandServer &udp_server)
        : streamer_(streamer), udp_server_(udp_server)
    {
      const temperature_sensor_config_t config =
          TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
      esp_err_t err = temperature_sensor_install(&config, &temp_sensor_);
      if (err == ESP_OK)
      {
        err = temperature_sensor_enable(temp_sensor_);
        if (err != ESP_OK)
        {
          ESP_LOGW(TAG, "Failed to enable temperature sensor: %s", esp_err_to_name(err));
          const esp_err_t uninstall_err = temperature_sensor_uninstall(temp_sensor_);
          if (uninstall_err != ESP_OK)
            ESP_LOGW(TAG, "Failed to uninstall temperature sensor: %s", esp_err_to_name(uninstall_err));
          temp_sensor_ = nullptr;
        }
      }
      else
      {
        ESP_LOGW(TAG, "Failed to install temperature sensor: %s", esp_err_to_name(err));
      }
    }

    ~CommandProcessor()
    {
      if (temp_sensor_)
      {
        const esp_err_t disable_err = temperature_sensor_disable(temp_sensor_);
        if (disable_err != ESP_OK)
          ESP_LOGW(TAG, "Failed to disable temperature sensor: %s", esp_err_to_name(disable_err));

        const esp_err_t uninstall_err = temperature_sensor_uninstall(temp_sensor_);
        if (uninstall_err != ESP_OK)
          ESP_LOGW(TAG, "Failed to uninstall temperature sensor: %s", esp_err_to_name(uninstall_err));
      }
    }

    static esp_err_t handle_packet(const uint8_t *data, size_t size,
                                   const sockaddr_in &sender, void *context)
    {
      if (!context)
        return ESP_ERR_INVALID_ARG;
      return static_cast<CommandProcessor *>(context)->process(data, size, sender);
    }

  private:
    h264_streamer::Streamer &streamer_;
    udp_client::CommandServer &udp_server_;
    temperature_sensor_handle_t temp_sensor_ = nullptr;
    const char *last_error_ = "";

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
      {
        const esp_err_t err = streamer_.start_stream(sender);
        if (err != ESP_OK)
          last_error_ = esp_err_to_name(err);
        return err;
      }
      if (std::strcmp(command, "stop") == 0)
        return streamer_.stop_stream();
      if (std::strcmp(command, "info") == 0)
        return send_info(sender);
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

    esp_err_t send_info(const sockaddr_in &sender)
    {
      constexpr size_t response_capacity = 256;
      char response[response_capacity];

      float temperature = -1.0f;
      if (temp_sensor_)
      {
        const esp_err_t err = temperature_sensor_get_celsius(temp_sensor_, &temperature);
        if (err != ESP_OK)
        {
          temperature = -1.0f;
          ESP_LOGW(TAG, "Failed to read temperature sensor: %s", esp_err_to_name(err));
        }
      }

      const int8_t signal = wifi::get_signal_strength();
      const size_t free_heap = esp_get_free_heap_size();
      const char *status = streamer_.is_streaming() ? "streaming" : "ready";
      const long long uptime_us = static_cast<long long>(esp_timer_get_time());
      const double temperature_c = static_cast<double>(temperature);
      const int signal_dbm = static_cast<int>(signal);
      constexpr char info_format[] =
          "{\"time\":%lld,\"status\":\"%s\",\"last_error\":\"%s\","
          "\"temp\":%.2f,\"signal\":%d,\"free_heap\":%zu}\n";
      const int written = std::snprintf(
          response, sizeof(response), info_format,
          uptime_us, status, last_error_, temperature_c, signal_dbm, free_heap);
      if (written < 0 || static_cast<size_t>(written) >= sizeof(response))
        return ESP_FAIL;

      return udp_server_.send_to(sender, reinterpret_cast<const uint8_t *>(response),
                                 static_cast<size_t>(written));
    }
  };
}
