#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_video_device.h"
#include "linux/videodev2.h"

namespace camera_mod
{
  inline constexpr const char *TAG = "CAMERA";

  class JpegCapture
  {
  public:
    explicit JpegCapture(const char *camera_path) : camera_path_(camera_path) {}

    ~JpegCapture()
    {
      cleanup();
      std::free(photo_buffer_);
    }

    JpegCapture(const JpegCapture &) = delete;
    JpegCapture &operator=(const JpegCapture &) = delete;

    esp_err_t initialize()
    {
      if (!camera_path_)
        return ESP_ERR_INVALID_ARG;
      if (camera_fd_ >= 0)
        return ESP_ERR_INVALID_STATE;

      camera_fd_ = open(camera_path_, O_RDWR);
      if (camera_fd_ < 0)
      {
        ESP_LOGE(TAG, "Failed to open camera device %s (errno=%d: %s)",
                 camera_path_, errno, std::strerror(errno));
        return ESP_FAIL;
      }

      esp_err_t err = configure_camera();
      if (err != ESP_OK)
        return err;

      jpeg_fd_ = open(ESP_VIDEO_JPEG_ENC_DEVICE_NAME, O_RDWR);
      if (jpeg_fd_ < 0)
        return log_error("Failed to open JPEG encoder");

      err = configure_encoder();
      if (err != ESP_OK)
        return err;

      int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if (ioctl(jpeg_fd_, VIDIOC_STREAMON, &type) != 0)
        return log_error("Failed to start JPEG capture");
      jpeg_capture_streaming_ = true;

      type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
      if (ioctl(jpeg_fd_, VIDIOC_STREAMON, &type) != 0)
        return log_error("Failed to start JPEG input");
      jpeg_output_streaming_ = true;

      type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if (ioctl(camera_fd_, VIDIOC_STREAMON, &type) != 0)
        return log_error("Failed to start camera");
      camera_streaming_ = true;

      for (int i = 0; i < 2; ++i)
      {
        struct v4l2_buffer frame{};
        frame.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        frame.memory = V4L2_MEMORY_MMAP;
        if (ioctl(camera_fd_, VIDIOC_DQBUF, &frame) != 0)
          return log_error("Failed to warm up camera");
        if (ioctl(camera_fd_, VIDIOC_QBUF, &frame) != 0)
          return log_error("Failed to requeue warm-up frame");
      }

      return ESP_OK;
    }

    esp_err_t capture(const uint8_t **data, size_t *size)
    {
      if (!data || !size)
        return ESP_ERR_INVALID_ARG;
      if (!camera_streaming_ || !jpeg_capture_streaming_ || !jpeg_output_streaming_)
        return ESP_ERR_INVALID_STATE;

      struct v4l2_buffer camera_frame{};
      camera_frame.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      camera_frame.memory = V4L2_MEMORY_MMAP;
      if (ioctl(camera_fd_, VIDIOC_DQBUF, &camera_frame) != 0)
        return log_error("Failed to dequeue camera frame");
      if (camera_frame.index >= camera_buffer_count_)
      {
        ESP_LOGE(TAG, "Camera returned invalid buffer index %u", camera_frame.index);
        return ESP_FAIL;
      }
      if ((camera_frame.flags & V4L2_BUF_FLAG_ERROR) || camera_frame.bytesused == 0)
      {
        ESP_LOGE(TAG, "Camera returned an empty frame");
        return ESP_FAIL;
      }
      if (camera_frame.bytesused > camera_buffer_lengths_[camera_frame.index])
      {
        ESP_LOGE(TAG, "Camera frame exceeds its mapped buffer");
        return ESP_FAIL;
      }

      struct v4l2_buffer jpeg_input{};
      jpeg_input.index = 0;
      jpeg_input.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
      jpeg_input.memory = V4L2_MEMORY_USERPTR;
      jpeg_input.m.userptr = reinterpret_cast<unsigned long>(camera_buffers_[camera_frame.index]);
      jpeg_input.length = camera_frame.bytesused;
      jpeg_input.bytesused = camera_frame.bytesused;
      if (ioctl(jpeg_fd_, VIDIOC_QBUF, &jpeg_input) != 0)
        return log_error("Failed to queue camera frame for JPEG encoding");

      struct v4l2_buffer jpeg_frame{};
      jpeg_frame.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      jpeg_frame.memory = V4L2_MEMORY_MMAP;
      if (ioctl(jpeg_fd_, VIDIOC_DQBUF, &jpeg_frame) != 0)
        return log_error("Failed to dequeue JPEG frame");

      if (ioctl(camera_fd_, VIDIOC_QBUF, &camera_frame) != 0)
        return log_error("Failed to requeue camera frame");
      if (ioctl(jpeg_fd_, VIDIOC_DQBUF, &jpeg_input) != 0)
        return log_error("Failed to dequeue encoded camera frame");
      if ((jpeg_frame.flags & V4L2_BUF_FLAG_ERROR) || jpeg_frame.bytesused == 0)
        return log_error("JPEG encoder returned an empty frame");
      if (jpeg_frame.bytesused > jpeg_buffer_length_)
      {
        ESP_LOGE(TAG, "JPEG frame exceeds its mapped buffer");
        return ESP_FAIL;
      }

      if (jpeg_frame.bytesused > photo_capacity_)
      {
        auto *new_buffer = static_cast<uint8_t *>(std::realloc(photo_buffer_, jpeg_frame.bytesused));
        if (!new_buffer)
        {
          ioctl(jpeg_fd_, VIDIOC_QBUF, &jpeg_frame);
          return ESP_ERR_NO_MEM;
        }
        photo_buffer_ = new_buffer;
        photo_capacity_ = jpeg_frame.bytesused;
      }

      std::memcpy(photo_buffer_, jpeg_buffer_, jpeg_frame.bytesused);
      if (ioctl(jpeg_fd_, VIDIOC_QBUF, &jpeg_frame) != 0)
        return log_error("Failed to requeue JPEG output buffer");

      *data = photo_buffer_;
      *size = jpeg_frame.bytesused;
      return ESP_OK;
    }

  private:
    static constexpr uint32_t CAMERA_BUFFER_COUNT = 2;
    const char *camera_path_;
    int camera_fd_ = -1;
    int jpeg_fd_ = -1;
    uint32_t camera_format_ = 0;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    void *camera_buffers_[CAMERA_BUFFER_COUNT] = {MAP_FAILED, MAP_FAILED};
    size_t camera_buffer_lengths_[CAMERA_BUFFER_COUNT] = {};
    uint32_t camera_buffer_count_ = 0;
    void *jpeg_buffer_ = MAP_FAILED;
    size_t jpeg_buffer_length_ = 0;
    uint8_t *photo_buffer_ = nullptr;
    size_t photo_capacity_ = 0;
    bool camera_streaming_ = false;
    bool jpeg_capture_streaming_ = false;
    bool jpeg_output_streaming_ = false;

    static esp_err_t log_error(const char *message)
    {
      ESP_LOGE(TAG, "%s (errno=%d)", message, errno);
      return ESP_FAIL;
    }

    esp_err_t configure_camera()
    {
      struct v4l2_format format{};
      format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if (ioctl(camera_fd_, VIDIOC_G_FMT, &format) != 0)
        return log_error("Failed to get camera format");                               
 
      static constexpr uint32_t jpeg_input_formats[] = {
          V4L2_PIX_FMT_RGB565,
          V4L2_PIX_FMT_UYVY,
          V4L2_PIX_FMT_RGB24,
          V4L2_PIX_FMT_GREY,
      };

      for (uint32_t index = 0;; ++index)
      {
        struct v4l2_fmtdesc description{};
        description.index = index;
        description.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        if (ioctl(camera_fd_, VIDIOC_ENUM_FMT, &description) != 0)
          break;

        for (uint32_t candidate : jpeg_input_formats)
        {
          if (description.pixelformat == candidate)
            camera_format_ = candidate;
        }
        if (camera_format_)
          break;
      }

      if (!camera_format_)
      {
        ESP_LOGE(TAG, "Camera has no format supported by the JPEG encoder");
        return ESP_ERR_NOT_SUPPORTED;
      }

      format.fmt.pix.pixelformat = camera_format_;
      if (ioctl(camera_fd_, VIDIOC_S_FMT, &format) != 0)
        return log_error("Failed to set camera format");
      width_ = format.fmt.pix.width;
      height_ = format.fmt.pix.height;

      struct v4l2_requestbuffers request{};
      request.count = CAMERA_BUFFER_COUNT;
      request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      request.memory = V4L2_MEMORY_MMAP;
      if (ioctl(camera_fd_, VIDIOC_REQBUFS, &request) != 0 || request.count < 1)
        return log_error("Failed to allocate camera buffer");

      camera_buffer_count_ = request.count < CAMERA_BUFFER_COUNT ? request.count : CAMERA_BUFFER_COUNT;
      for (uint32_t index = 0; index < camera_buffer_count_; ++index)
      {
        struct v4l2_buffer buffer{};
        buffer.index = index;
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        if (ioctl(camera_fd_, VIDIOC_QUERYBUF, &buffer) != 0)
          return log_error("Failed to query camera buffer");

        camera_buffers_[index] = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE,
                                      MAP_SHARED, camera_fd_, buffer.m.offset);
        if (camera_buffers_[index] == MAP_FAILED)
          return log_error("Failed to map camera buffer");
        camera_buffer_lengths_[index] = buffer.length;

        if (ioctl(camera_fd_, VIDIOC_QBUF, &buffer) != 0)
          return log_error("Failed to queue camera buffer");
      }
      return ESP_OK;
    }

    esp_err_t configure_encoder()
    {
      struct v4l2_format format{};
      format.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
      format.fmt.pix.width = width_;
      format.fmt.pix.height = height_;
      format.fmt.pix.pixelformat = camera_format_;
      if (ioctl(jpeg_fd_, VIDIOC_S_FMT, &format) != 0)
        return log_error("Failed to set JPEG input format");

      struct v4l2_requestbuffers request{};
      request.count = 1;
      request.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
      request.memory = V4L2_MEMORY_USERPTR;
      if (ioctl(jpeg_fd_, VIDIOC_REQBUFS, &request) != 0 || request.count < 1)
        return log_error("Failed to allocate JPEG input buffer");

      format = {};
      format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      format.fmt.pix.width = width_;
      format.fmt.pix.height = height_;
      format.fmt.pix.pixelformat = V4L2_PIX_FMT_JPEG;
      if (ioctl(jpeg_fd_, VIDIOC_S_FMT, &format) != 0)
        return log_error("Failed to set JPEG output format");

      request = {};
      request.count = 1;
      request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      request.memory = V4L2_MEMORY_MMAP;
      if (ioctl(jpeg_fd_, VIDIOC_REQBUFS, &request) != 0 || request.count < 1)
        return log_error("Failed to allocate JPEG output buffer");

      struct v4l2_buffer buffer{};
      buffer.index = 0;
      buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      buffer.memory = V4L2_MEMORY_MMAP;
      if (ioctl(jpeg_fd_, VIDIOC_QUERYBUF, &buffer) != 0)
        return log_error("Failed to query JPEG output buffer");

      jpeg_buffer_ = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE,
                          MAP_SHARED, jpeg_fd_, buffer.m.offset);
      if (jpeg_buffer_ == MAP_FAILED)
        return log_error("Failed to map JPEG output buffer");
      jpeg_buffer_length_ = buffer.length;

      if (ioctl(jpeg_fd_, VIDIOC_QBUF, &buffer) != 0)
        return log_error("Failed to queue JPEG output buffer");
      return ESP_OK;
    }

    void cleanup()
    {
      if (camera_streaming_)
      {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(camera_fd_, VIDIOC_STREAMOFF, &type);
      }
      if (jpeg_output_streaming_)
      {
        int type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        ioctl(jpeg_fd_, VIDIOC_STREAMOFF, &type);
      }
      if (jpeg_capture_streaming_)
      {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(jpeg_fd_, VIDIOC_STREAMOFF, &type);
      }
      for (uint32_t index = 0; index < CAMERA_BUFFER_COUNT; ++index)
      {
        if (camera_buffers_[index] != MAP_FAILED)
          munmap(camera_buffers_[index], camera_buffer_lengths_[index]);
      }
      if (jpeg_buffer_ != MAP_FAILED)
        munmap(jpeg_buffer_, jpeg_buffer_length_);
      if (camera_fd_ >= 0)
        close(camera_fd_);
      if (jpeg_fd_ >= 0)
        close(jpeg_fd_);
    }
  };
}
