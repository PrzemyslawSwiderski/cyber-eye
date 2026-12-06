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

namespace h264_mod
{
  inline constexpr const char *TAG = "H264";

  class H264Capture
  {
  public:
    explicit H264Capture(const char *camera_path) : camera_path_(camera_path) {}

    ~H264Capture()
    {
      cleanup();
      std::free(frame_buffer_);
    }

    H264Capture(const H264Capture &) = delete;
    H264Capture &operator=(const H264Capture &) = delete;

    void stop()
    {
      cleanup();
    }

    esp_err_t initialize()
    {
      if (!camera_path_)
        return ESP_ERR_INVALID_ARG;
      if (camera_fd_ >= 0 || encoder_fd_ >= 0)
        return ESP_ERR_INVALID_STATE;

      camera_fd_ = open(camera_path_, O_RDWR);
      if (camera_fd_ < 0)
        return fail("Failed to open camera");

      esp_err_t err = configure_camera();
      if (err != ESP_OK)
        return fail(err);

      encoder_fd_ = open(ESP_VIDEO_H264_DEVICE_NAME, O_RDWR);
      if (encoder_fd_ < 0)
        return fail("Failed to open H.264 encoder");

      err = configure_encoder();
      if (err != ESP_OK)
        return fail(err);

      int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if (ioctl(encoder_fd_, VIDIOC_STREAMON, &type) != 0)
        return fail("Failed to start H.264 output");
      encoder_capture_streaming_ = true;

      type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
      if (ioctl(encoder_fd_, VIDIOC_STREAMON, &type) != 0)
        return fail("Failed to start H.264 input");
      encoder_output_streaming_ = true;

      type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if (ioctl(camera_fd_, VIDIOC_STREAMON, &type) != 0)
        return fail("Failed to start camera");
      camera_streaming_ = true;

      return ESP_OK;
    }

    esp_err_t capture(const uint8_t **data, size_t *size)
    {
      if (!data || !size)
        return ESP_ERR_INVALID_ARG;
      if (!camera_streaming_ || !encoder_capture_streaming_ || !encoder_output_streaming_)
        return ESP_ERR_INVALID_STATE;

      struct v4l2_buffer camera_frame{};
      camera_frame.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      camera_frame.memory = V4L2_MEMORY_MMAP;
      if (ioctl(camera_fd_, VIDIOC_DQBUF, &camera_frame) != 0)
        return log_error("Failed to dequeue camera frame");
      if (camera_frame.index >= camera_buffer_count_ ||
          (camera_frame.flags & V4L2_BUF_FLAG_ERROR) ||
          camera_frame.bytesused == 0 ||
          camera_frame.bytesused > camera_buffer_lengths_[camera_frame.index])
      {
        ioctl(camera_fd_, VIDIOC_QBUF, &camera_frame);
        ESP_LOGE(TAG, "Camera returned an invalid frame");
        return ESP_FAIL;
      }

      struct v4l2_buffer encoder_input{};
      encoder_input.index = 0;
      encoder_input.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
      encoder_input.memory = V4L2_MEMORY_USERPTR;
      encoder_input.m.userptr = reinterpret_cast<unsigned long>(camera_buffers_[camera_frame.index]);
      encoder_input.length = camera_frame.bytesused;
      encoder_input.bytesused = camera_frame.bytesused;
      if (ioctl(encoder_fd_, VIDIOC_QBUF, &encoder_input) != 0)
      {
        ioctl(camera_fd_, VIDIOC_QBUF, &camera_frame);
        return log_error("Failed to queue camera frame for H.264 encoding");
      }

      struct v4l2_buffer encoded_frame{};
      encoded_frame.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      encoded_frame.memory = V4L2_MEMORY_MMAP;
      if (ioctl(encoder_fd_, VIDIOC_DQBUF, &encoded_frame) != 0)
      {
        ioctl(camera_fd_, VIDIOC_QBUF, &camera_frame);
        return log_error("Failed to dequeue H.264 frame");
      }

      struct v4l2_buffer completed_input{};
      completed_input.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
      completed_input.memory = V4L2_MEMORY_USERPTR;
      const bool input_dequeued = ioctl(encoder_fd_, VIDIOC_DQBUF, &completed_input) == 0;
      const int input_errno = errno;

      if (ioctl(camera_fd_, VIDIOC_QBUF, &camera_frame) != 0)
      {
        ioctl(encoder_fd_, VIDIOC_QBUF, &encoded_frame);
        return log_error("Failed to requeue camera frame");
      }
      if (!input_dequeued)
      {
        ioctl(encoder_fd_, VIDIOC_QBUF, &encoded_frame);
        errno = input_errno;
        return log_error("Failed to dequeue encoded camera input");
      }
      if (encoded_frame.index >= H264_BUFFER_COUNT ||
          (encoded_frame.flags & V4L2_BUF_FLAG_ERROR) ||
          encoded_frame.bytesused == 0 ||
          encoded_frame.bytesused > encoder_buffer_length_)
      {
        ioctl(encoder_fd_, VIDIOC_QBUF, &encoded_frame);
        ESP_LOGE(TAG, "H.264 encoder returned an invalid frame");
        return ESP_FAIL;
      }

      if (encoded_frame.bytesused > frame_capacity_)
      {
        auto *new_buffer = static_cast<uint8_t *>(std::realloc(frame_buffer_, encoded_frame.bytesused));
        if (!new_buffer)
        {
          ioctl(encoder_fd_, VIDIOC_QBUF, &encoded_frame);
          return ESP_ERR_NO_MEM;
        }
        frame_buffer_ = new_buffer;
        frame_capacity_ = encoded_frame.bytesused;
      }

      std::memcpy(frame_buffer_, encoder_buffer_, encoded_frame.bytesused);
      if (ioctl(encoder_fd_, VIDIOC_QBUF, &encoded_frame) != 0)
        return log_error("Failed to requeue H.264 output buffer");

      *data = frame_buffer_;
      *size = encoded_frame.bytesused;
      return ESP_OK;
    }

  private:
    static constexpr uint32_t CAMERA_BUFFER_COUNT = 2;
    static constexpr uint32_t H264_BUFFER_COUNT = 1;
    const char *camera_path_;
    int camera_fd_ = -1;
    int encoder_fd_ = -1;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    void *camera_buffers_[CAMERA_BUFFER_COUNT] = {MAP_FAILED, MAP_FAILED};
    size_t camera_buffer_lengths_[CAMERA_BUFFER_COUNT] = {};
    uint32_t camera_buffer_count_ = 0;
    void *encoder_buffer_ = MAP_FAILED;
    size_t encoder_buffer_length_ = 0;
    uint8_t *frame_buffer_ = nullptr;
    size_t frame_capacity_ = 0;
    bool camera_streaming_ = false;
    bool encoder_capture_streaming_ = false;
    bool encoder_output_streaming_ = false;

    static esp_err_t log_error(const char *message)
    {
      ESP_LOGE(TAG, "%s (errno=%d: %s)", message, errno, std::strerror(errno));
      return ESP_FAIL;
    }

    esp_err_t fail(const char *message)
    {
      esp_err_t err = log_error(message);
      cleanup();
      return err;
    }

    esp_err_t fail(esp_err_t err)
    {
      cleanup();
      return err;
    }

    esp_err_t configure_camera()
    {
      struct v4l2_format format{};
      format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if (ioctl(camera_fd_, VIDIOC_G_FMT, &format) != 0)
        return log_error("Failed to get camera format");

      format.fmt.pix.pixelformat = V4L2_PIX_FMT_YUV420;
      format.fmt.pix.field = V4L2_FIELD_ANY;
      if (ioctl(camera_fd_, VIDIOC_S_FMT, &format) != 0)
        return log_error("Camera does not support YUV420");
      if (format.fmt.pix.pixelformat != V4L2_PIX_FMT_YUV420)
      {
        ESP_LOGE(TAG, "Camera did not accept YUV420 format");
        return ESP_ERR_NOT_SUPPORTED;
      }
      width_ = format.fmt.pix.width;
      height_ = format.fmt.pix.height;

      struct v4l2_requestbuffers request{};
      request.count = CAMERA_BUFFER_COUNT;
      request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      request.memory = V4L2_MEMORY_MMAP;
      if (ioctl(camera_fd_, VIDIOC_REQBUFS, &request) != 0 || request.count < 1)
        return log_error("Failed to allocate camera buffers");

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
      format.fmt.pix.pixelformat = V4L2_PIX_FMT_YUV420;
      if (ioctl(encoder_fd_, VIDIOC_S_FMT, &format) != 0)
        return log_error("Failed to set H.264 input format");

      struct v4l2_requestbuffers request{};
      request.count = 1;
      request.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
      request.memory = V4L2_MEMORY_USERPTR;
      if (ioctl(encoder_fd_, VIDIOC_REQBUFS, &request) != 0 || request.count < 1)
        return log_error("Failed to allocate H.264 input buffer");

      format = {};
      format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      format.fmt.pix.width = width_;
      format.fmt.pix.height = height_;
      format.fmt.pix.pixelformat = V4L2_PIX_FMT_H264;
      if (ioctl(encoder_fd_, VIDIOC_S_FMT, &format) != 0)
        return log_error("Failed to set H.264 output format");

      request = {};
      request.count = H264_BUFFER_COUNT;
      request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      request.memory = V4L2_MEMORY_MMAP;
      if (ioctl(encoder_fd_, VIDIOC_REQBUFS, &request) != 0 || request.count < H264_BUFFER_COUNT)
        return log_error("Failed to allocate H.264 output buffer");

      struct v4l2_buffer buffer{};
      buffer.index = 0;
      buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      buffer.memory = V4L2_MEMORY_MMAP;
      if (ioctl(encoder_fd_, VIDIOC_QUERYBUF, &buffer) != 0)
        return log_error("Failed to query H.264 output buffer");

      encoder_buffer_ = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE,
                             MAP_SHARED, encoder_fd_, buffer.m.offset);
      if (encoder_buffer_ == MAP_FAILED)
        return log_error("Failed to map H.264 output buffer");
      encoder_buffer_length_ = buffer.length;

      if (ioctl(encoder_fd_, VIDIOC_QBUF, &buffer) != 0)
        return log_error("Failed to queue H.264 output buffer");
      return ESP_OK;
    }

    void cleanup()
    {
      if (camera_streaming_)
      {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(camera_fd_, VIDIOC_STREAMOFF, &type);
        camera_streaming_ = false;
      }
      if (encoder_output_streaming_)
      {
        int type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        ioctl(encoder_fd_, VIDIOC_STREAMOFF, &type);
        encoder_output_streaming_ = false;
      }
      if (encoder_capture_streaming_)
      {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(encoder_fd_, VIDIOC_STREAMOFF, &type);
        encoder_capture_streaming_ = false;
      }
      for (uint32_t index = 0; index < CAMERA_BUFFER_COUNT; ++index)
      {
        if (camera_buffers_[index] != MAP_FAILED)
        {
          munmap(camera_buffers_[index], camera_buffer_lengths_[index]);
          camera_buffers_[index] = MAP_FAILED;
          camera_buffer_lengths_[index] = 0;
        }
      }
      camera_buffer_count_ = 0;
      if (encoder_buffer_ != MAP_FAILED)
      {
        munmap(encoder_buffer_, encoder_buffer_length_);
        encoder_buffer_ = MAP_FAILED;
        encoder_buffer_length_ = 0;
      }
      if (camera_fd_ >= 0)
      {
        close(camera_fd_);
        camera_fd_ = -1;
      }
      if (encoder_fd_ >= 0)
      {
        close(encoder_fd_);
        encoder_fd_ = -1;
      }
    }
  };
}
