#pragma once

#include <cstdint>
#include <cstdio>

#include "esp_http_server.h"
#include "esp_log.h"
#include "camera_mod.hpp"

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

  inline esp_err_t photo_handler(httpd_req_t *req)
  {
    auto *camera = static_cast<camera_mod::JpegCapture *>(req->user_ctx);
    if (!camera)
    {
      httpd_resp_set_status(req, "503 Service Unavailable");
      httpd_resp_send(req, "Camera unavailable", HTTPD_RESP_USE_STRLEN);
      return ESP_OK;
    }

    const uint8_t *jpeg = nullptr;
    size_t jpeg_size = 0;
    esp_err_t err = camera->capture(&jpeg, &jpeg_size);
    if (err != ESP_OK)
    {
      httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Camera capture failed");
      return ESP_OK;
    }

    err = httpd_resp_set_type(req, "image/jpeg");
    if (err != ESP_OK)
      return err;
    return httpd_resp_send(req, reinterpret_cast<const char *>(jpeg),
                           static_cast<ssize_t>(jpeg_size));
  }

  inline esp_err_t video_handler(httpd_req_t *req)
  {
    auto *camera = static_cast<camera_mod::JpegCapture *>(req->user_ctx);
    if (!camera)
    {
      httpd_resp_set_status(req, "503 Service Unavailable");
      httpd_resp_send(req, "Camera unavailable", HTTPD_RESP_USE_STRLEN);
      return ESP_OK;
    }

    esp_err_t err = httpd_resp_set_type(req, "multipart/x-mixed-replace; boundary=frame");
    if (err != ESP_OK)
      return err;

    while (true)
    {
      const uint8_t *jpeg = nullptr;
      size_t jpeg_size = 0;
      err = camera->capture(&jpeg, &jpeg_size);
      if (err != ESP_OK)
      {
        ESP_LOGE(TAG, "Video frame capture failed: %s", esp_err_to_name(err));
        break;
      }

      char frame_header[64];
      int header_size = std::snprintf(frame_header, sizeof(frame_header),
                                      "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",
                                      static_cast<unsigned>(jpeg_size));
      if (header_size < 0 || static_cast<size_t>(header_size) >= sizeof(frame_header))
        return ESP_FAIL;

      err = httpd_resp_send_chunk(req, frame_header, header_size);
      if (err != ESP_OK)
        return err;
      err = httpd_resp_send_chunk(req, reinterpret_cast<const char *>(jpeg),
                                  static_cast<ssize_t>(jpeg_size));
      if (err != ESP_OK)
        return err;
      err = httpd_resp_send_chunk(req, "\r\n", 2);
      if (err != ESP_OK)
        return err;
    }

    err = httpd_resp_send_chunk(req, "--frame--\r\n", HTTPD_RESP_USE_STRLEN);
    if (err != ESP_OK)
      return err;
    return httpd_resp_send_chunk(req, nullptr, 0);
  }

  inline esp_err_t start(camera_mod::JpegCapture *camera = nullptr, uint16_t port = 80)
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

    httpd_uri_t photo_uri{};
    photo_uri.uri = "/photo";
    photo_uri.method = HTTP_GET;
    photo_uri.handler = photo_handler;
    photo_uri.user_ctx = camera;

    err = httpd_register_uri_handler(started_server, &photo_uri);
    if (err != ESP_OK)
    {
      httpd_stop(started_server);
      ESP_LOGE(TAG, "Failed to register photo endpoint: %s", esp_err_to_name(err));
      return err;
    }

    httpd_uri_t video_uri{};
    video_uri.uri = "/video";
    video_uri.method = HTTP_GET;
    video_uri.handler = video_handler;
    video_uri.user_ctx = camera;

    err = httpd_register_uri_handler(started_server, &video_uri);
    if (err != ESP_OK)
    {
      httpd_stop(started_server);
      ESP_LOGE(TAG, "Failed to register video endpoint: %s", esp_err_to_name(err));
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
