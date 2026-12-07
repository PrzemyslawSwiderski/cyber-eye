#pragma once

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <unistd.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#include "h264_mod.hpp"
#include "rtp_h264_mod.hpp"

namespace h264_streamer
{
  inline constexpr const char *TAG = "H264_STREAMER";

  class Streamer
  {
  public:
    explicit Streamer(const char *camera_path)
        : camera_(camera_path) {}

    Streamer(const Streamer &) = delete;
    Streamer &operator=(const Streamer &) = delete;

    esp_err_t start()
    {
      if (running_.load() || task_)
        return ESP_ERR_INVALID_STATE;

      socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
      if (socket_ < 0)
        return log_error("Failed to create RTP socket");

      running_ = true;
      if (xTaskCreate(task_entry, "h264_stream", 8192, this, 5, &task_) != pdPASS)
      {
        running_ = false;
        close_socket();
        task_ = nullptr;
        return ESP_ERR_NO_MEM;
      }
      return ESP_OK;
    }

    esp_err_t start_stream(const sockaddr_in &destination)
    {
      if (!running_.load())
        return ESP_ERR_INVALID_STATE;
      if (destination.sin_port == 0)
        return ESP_ERR_INVALID_ARG;
      if (stream_active_.load())
        return ESP_ERR_INVALID_STATE;

      portENTER_CRITICAL(&destination_lock_);
      destination_ = destination;
      portEXIT_CRITICAL(&destination_lock_);
      stream_active_.store(true, std::memory_order_release);

      char ip[INET_ADDRSTRLEN]{};
      inet_ntop(AF_INET, &destination.sin_addr, ip, sizeof(ip));
      ESP_LOGI(TAG, "Streaming to %s:%u", ip, static_cast<unsigned>(ntohs(destination.sin_port)));
      return ESP_OK;
    }

    esp_err_t stop_stream()
    {
      if (!stream_active_.exchange(false, std::memory_order_acq_rel))
        return ESP_ERR_INVALID_STATE;
      return ESP_OK;
    }

    bool is_streaming() const
    {
      return stream_active_.load(std::memory_order_acquire);
    }

  private:
    h264_mod::H264Capture camera_;
    int socket_ = -1;
    TaskHandle_t task_ = nullptr;
    std::atomic<bool> running_{false};
    std::atomic<bool> stream_active_{false};
    sockaddr_in destination_{};
    portMUX_TYPE destination_lock_ = portMUX_INITIALIZER_UNLOCKED;

    static esp_err_t log_error(const char *message)
    {
      ESP_LOGE(TAG, "%s (errno=%d: %s)", message, errno, std::strerror(errno));
      return ESP_FAIL;
    }

    static void task_entry(void *arg)
    {
      static_cast<Streamer *>(arg)->run();
      vTaskDelete(nullptr);
    }

    void run()
    {
      rtp_h264::Packetizer packetizer;
      bool capture_ready = false;

      while (running_.load())
      {
        if (!stream_active_.load(std::memory_order_acquire))
        {
          if (capture_ready)
          {
            camera_.stop();
            capture_ready = false;
          }
          vTaskDelay(pdMS_TO_TICKS(20));
          continue;
        }

        if (!capture_ready)
        {
          const esp_err_t err = camera_.initialize();
          if (err != ESP_OK)
          {
            ESP_LOGE(TAG, "Failed to initialize H.264 capture: %s", esp_err_to_name(err));
            stream_active_ = false;
            continue;
          }
          capture_ready = true;
        }

        const uint8_t *frame = nullptr;
        size_t frame_size = 0;
        esp_err_t err = camera_.capture(&frame, &frame_size);
        if (err != ESP_OK)
        {
          ESP_LOGE(TAG, "H.264 capture failed: %s", esp_err_to_name(err));
          camera_.stop();
          capture_ready = false;
          stream_active_ = false;
          continue;
        }

        if (stream_active_.load(std::memory_order_acquire))
        {
          sockaddr_in destination{};
          portENTER_CRITICAL(&destination_lock_);
          destination = destination_;
          portEXIT_CRITICAL(&destination_lock_);

          err = packetizer.send_frame(socket_, destination, frame, frame_size,
                                      static_cast<uint64_t>(esp_timer_get_time()));
          if (err != ESP_OK)
            ESP_LOGW(TAG, "Failed to send H.264 frame: %s", esp_err_to_name(err));
        }
      }

      if (capture_ready)
        camera_.stop();
      close_socket();
      running_ = false;
      task_ = nullptr;
    }

    void close_socket()
    {
      if (socket_ >= 0)
      {
        close(socket_);
        socket_ = -1;
      }
    }
  };
}
