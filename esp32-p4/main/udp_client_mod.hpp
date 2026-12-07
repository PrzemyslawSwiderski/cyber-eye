#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unistd.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

namespace udp_client
{
  inline constexpr const char *TAG = "UDP_CLIENT";
  inline constexpr uint16_t CONTROL_PORT = 3334;

  using PacketHandler = esp_err_t (*)(const uint8_t *data, size_t size,
                                      const sockaddr_in &sender, void *context);

  class CommandServer
  {
  public:
    CommandServer() = default;
    CommandServer(const CommandServer &) = delete;
    CommandServer &operator=(const CommandServer &) = delete;

    esp_err_t start(uint16_t port, PacketHandler handler, void *context)
    {
      if (port == 0 || !handler)
        return ESP_ERR_INVALID_ARG;
      if (task_ || running_)
        return ESP_ERR_INVALID_STATE;

      socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
      if (socket_ < 0)
        return log_error("Failed to create UDP socket");

      sockaddr_in address{};
      address.sin_family = AF_INET;
      address.sin_addr.s_addr = htonl(INADDR_ANY);
      address.sin_port = htons(port);
      if (bind(socket_, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0)
      {
        esp_err_t err = log_error("Failed to bind UDP socket");
        close_socket();
        return err;
      }

      handler_ = handler;
      context_ = context;
      running_ = true;
      if (xTaskCreate(task_entry, "udp_commands", 4096, this, 5, &task_) != pdPASS)
      {
        running_ = false;
        close_socket();
        task_ = nullptr;
        return ESP_ERR_NO_MEM;
      }

      ESP_LOGI(TAG, "UDP command listener started on port %u", static_cast<unsigned>(port));
      return ESP_OK;
    }

    esp_err_t send_to(const sockaddr_in &destination, const uint8_t *data, size_t size)
    {
      if (socket_ < 0)
        return ESP_ERR_INVALID_STATE;
      if (!data || size == 0 || destination.sin_port == 0)
        return ESP_ERR_INVALID_ARG;

      const int sent = sendto(socket_, data, size, 0,
                              reinterpret_cast<const sockaddr *>(&destination),
                              sizeof(destination));
      if (sent < 0)
        return log_error("Failed to send UDP response");
      if (static_cast<size_t>(sent) != size)
      {
        ESP_LOGE(TAG, "UDP response sent partially (%d of %u bytes)", sent,
                 static_cast<unsigned>(size));
        return ESP_FAIL;
      }
      return ESP_OK;
    }

  private:
    int socket_ = -1;
    TaskHandle_t task_ = nullptr;
    bool running_ = false;
    PacketHandler handler_ = nullptr;
    void *context_ = nullptr;

    static esp_err_t log_error(const char *message)
    {
      ESP_LOGE(TAG, "%s (errno=%d: %s)", message, errno, std::strerror(errno));
      return ESP_FAIL;
    }

    static void task_entry(void *arg)
    {
      static_cast<CommandServer *>(arg)->run();
      vTaskDelete(nullptr);
    }

    void run()
    {
      uint8_t packet[256];
      while (running_)
      {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(socket_, &read_fds);
        timeval timeout{};
        timeout.tv_usec = 100000;

        const int ready = select(socket_ + 1, &read_fds, nullptr, nullptr, &timeout);
        if (ready < 0)
        {
          if (errno == EINTR)
            continue;
          log_error("UDP socket select failed");
          break;
        }
        if (ready == 0 || !FD_ISSET(socket_, &read_fds))
          continue;

        sockaddr_in sender{};
        socklen_t sender_size = sizeof(sender);
        const int received = recvfrom(socket_, packet, sizeof(packet), 0,
                                      reinterpret_cast<sockaddr *>(&sender), &sender_size);
        if (received < 0)
        {
          log_error("Failed to receive UDP packet");
          continue;
        }

        const esp_err_t err = handler_(packet, static_cast<size_t>(received), sender, context_);
        if (err != ESP_OK)
          ESP_LOGW(TAG, "UDP packet handler failed: %s", esp_err_to_name(err));
      }

      running_ = false;
      close_socket();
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
