#pragma once

#include <cstdint>

#include "esp_http_server.h"
#include "esp_log.h"

namespace http_server
{
  inline constexpr const char *TAG = "HTTP_SERVER";
  inline httpd_handle_t server = nullptr;

  inline esp_err_t health_handler(httpd_req_t *req)
  {
    static constexpr char response[] = "OK";
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, response, sizeof(response) - 1);
  }

  inline esp_err_t start(uint16_t port = 80)
  {
    if (server)
      return ESP_ERR_INVALID_STATE;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = port;

    httpd_handle_t started_server = nullptr;
    esp_err_t err = httpd_start(&started_server, &config);
    if (err != ESP_OK)
    {
      ESP_LOGE(TAG, "Failed to start HTTP server: %s", esp_err_to_name(err));
      return err;
    }

    httpd_uri_t health_uri{};
    health_uri.uri = "/health";
    health_uri.method = HTTP_GET;
    health_uri.handler = health_handler;

    err = httpd_register_uri_handler(started_server, &health_uri);
    if (err != ESP_OK)
    {
      httpd_stop(started_server);
      ESP_LOGE(TAG, "Failed to register health endpoint: %s", esp_err_to_name(err));
      return err;
    }

    server = started_server;
    ESP_LOGI(TAG, "HTTP endpoints started on port %u", static_cast<unsigned>(port));
    return ESP_OK;
  }

  inline esp_err_t stop()
  {
    if (!server)
      return ESP_OK;

    esp_err_t err = httpd_stop(server);
    if (err == ESP_OK)
      server = nullptr;
    else
      ESP_LOGE(TAG, "Failed to stop HTTP server: %s", esp_err_to_name(err));
    return err;
  }
}
