#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "esp_board_manager.h"
#include "esp_board_manager_defs.h"
#include "esp_video_init.h"
#include "dev_camera.h"
#include "wifi_mod.hpp"
#include "http_server_mod.hpp"
#include "camera_mod.hpp"
#include "h264_mod.hpp"

static const char *TAG = "MAIN";

extern "C" void app_main(void)
{
  ESP_LOGI(TAG, "Starting Cyber Eye...");
  esp_log_level_set("esp_video_init", ESP_LOG_DEBUG);

  // Initialize network interface
  ESP_ERROR_CHECK(esp_netif_init());
  // Create default event loop
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  // Initialize board manager, which will automatically initialize all peripherals and devices
  ESP_ERROR_CHECK(esp_board_manager_init());

  esp_board_manager_print_board_info();
  esp_board_manager_print();

  esp_video_init_config_t video_config{};
  ESP_ERROR_CHECK(esp_video_init_with_flags(
      &video_config, ESP_VIDEO_INIT_FLAGS_JPEG_ENC | ESP_VIDEO_INIT_FLAGS_H264));

  void *camera_device_handle = nullptr;
  ESP_ERROR_CHECK(esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_CAMERA, &camera_device_handle));
  auto *camera_device = static_cast<dev_camera_handle_t *>(camera_device_handle);
  ESP_ERROR_CHECK(camera_device && camera_device->dev_path ? ESP_OK : ESP_ERR_INVALID_STATE);

  // H264 test capture block, this is just for testing the H264 capture functionality and can be removed in production code
  // {
  //   h264_mod::H264Capture h264(camera_device->dev_path);
  //   esp_err_t h264_err = h264.initialize();
  //   if (h264_err == ESP_OK)
  //   {
  //     constexpr int64_t test_duration_us = 5 * 1000 * 1000;
  //     const int64_t start_time_us = esp_timer_get_time();
  //     uint32_t frame_count = 0;
  //     size_t total_bytes = 0;

  //     while (esp_timer_get_time() - start_time_us < test_duration_us)
  //     {
  //       const uint8_t *frame = nullptr;
  //       size_t frame_size = 0;
  //       h264_err = h264.capture(&frame, &frame_size);
  //       if (h264_err != ESP_OK)
  //         break;

  //       ++frame_count;
  //       total_bytes += frame_size;
  //     }

  //     if (h264_err == ESP_OK)
  //       ESP_LOGI(TAG, "H.264 5-second test captured %u frames (%u bytes)",
  //                static_cast<unsigned>(frame_count), static_cast<unsigned>(total_bytes));
  //   }

  //   if (h264_err != ESP_OK)
  //     ESP_LOGE(TAG, "H.264 test capture failed: %s", esp_err_to_name(h264_err));
  // }

  camera_mod::JpegCapture camera(camera_device->dev_path);
  const esp_err_t camera_err = camera.initialize();
  if (camera_err != ESP_OK)
    ESP_LOGE(TAG, "Camera initialization failed; /photo will be unavailable: %s", esp_err_to_name(camera_err));

  // Initialize WiFi first
  wifi::begin();

  while (!wifi::is_connected())
  {
    // waiting for the WIFI connection
    vTaskDelay(pdMS_TO_TICKS(50));
  }

  ESP_ERROR_CHECK(http_server::start(camera_err == ESP_OK ? &camera : nullptr));

  auto ip = wifi::get_ip();

  ESP_LOGI(TAG, "Received IP address: %s", ip.c_str());

  ESP_LOGI(TAG, "Cyber Eye ready");

  while (true)
  {
    // auto tasks_output = tasks::to_table();
    // ESP_LOGI(TAG, "\n%s", tasks_output.c_str());
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}
