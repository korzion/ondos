// Unit tests of CameraPanel's image (#332): the E-T9 log, decoding and the texture. Its subscription while open is
// tested in closable_panel_test.cpp.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <stdexcept>
#include <vector>

#include "app/camera_panel.h"
#include "app/test_log.h"
#include "cs_app_test_support.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr int kImageWidth = 64;  // a small stand-in for the 640 px camera image
constexpr int kImageHeight = 48;

std::vector<std::uint8_t> test_jpeg(int width, int height) {
  const cv::Mat image(height, width, CV_8UC3, cv::Scalar(10, 120, 240));
  std::vector<std::uint8_t> jpeg;
  cv::imencode(".jpg", image, jpeg);
  return jpeg;
}

// Remembers what the panel uploaded, as the OpenGL texture would show it.
class FakeTexture final : public CameraTexture {
 public:
  void upload(const std::uint8_t* rgba, int width, int height) override {
    ++uploads;
    last_width = width;
    last_height = height;
    first_pixel = {rgba[0], rgba[1], rgba[2], rgba[3]};
  }
  [[nodiscard]] ImTextureID id() const override { return static_cast<ImTextureID>(1); }

  int uploads = 0;
  int last_width = 0;
  int last_height = 0;
  std::vector<std::uint8_t> first_pixel;
};

class CameraImageTest : public CsAppTest {
 protected:
  CameraImageTest() {
    auto texture = std::make_unique<FakeTexture>();
    texture_ = texture.get();
    camera_ = std::make_unique<CameraPanel>(app_bus_, TestLog(log_file_.path()), std::move(texture));
  }

  // Decodes as draw() does, without an ImGui frame.
  void show() {
    ImGui::CreateContext();
    ImGui::GetIO().DisplaySize = ImVec2{800.0F, 600.0F};
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    ImGui::NewFrame();
    ImGui::Begin("Camera");
    camera_->draw();
    ImGui::End();
    ImGui::EndFrame();
    ImGui::DestroyContext();
  }

  TemporaryFile log_file_{"camera_log.jsonl"};
  FakeTexture* texture_ = nullptr;
  std::unique_ptr<CameraPanel> camera_;
};

TEST_F(CameraImageTest, EveryImageIsLoggedWithItsSize) {
  camera_->on_open();
  const std::vector<std::uint8_t> jpeg = test_jpeg(kImageWidth, kImageHeight);
  vision_.publish_jpeg(topics::kVisionImage, jpeg);
  vision_.publish_jpeg(topics::kVisionImage, jpeg);
  run_for(loop_, kSettle);
  const std::vector<Json> lines = log_file_.json_lines();
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[0].at("bytes").get<std::size_t>(), jpeg.size());
  EXPECT_GT(lines[1].at("t_s").get<double>(), 0.0);
}

TEST_F(CameraImageTest, OnlyTheNewestImageIsDecodedOnceAndShown) {
  camera_->on_image(test_jpeg(kImageWidth, kImageHeight));
  camera_->on_image(test_jpeg(kImageWidth * 2, kImageHeight * 2));
  show();
  show();  // no new image: nothing to upload
  EXPECT_EQ(texture_->uploads, 1);
  EXPECT_EQ(texture_->last_width, kImageWidth * 2);
  EXPECT_EQ(texture_->last_height, kImageHeight * 2);
  ASSERT_TRUE(camera_->image_size().has_value());
  EXPECT_FLOAT_EQ(camera_->image_size()->x, static_cast<float>(kImageWidth * 2));
  // OpenCV's blue, green, red become red, green, blue, alpha for the texture.
  ASSERT_EQ(texture_->first_pixel.size(), 4U);
  EXPECT_GT(texture_->first_pixel[0], texture_->first_pixel[2]);
  EXPECT_EQ(texture_->first_pixel[3], 255);
}

TEST_F(CameraImageTest, ABrokenImageKeepsTheLastGoodOne) {
  camera_->on_image(test_jpeg(kImageWidth, kImageHeight));
  show();
  camera_->on_image(std::vector<std::uint8_t>{0x01, 0x02, 0x03});
  show();
  EXPECT_TRUE(camera_->is_last_image_broken());
  EXPECT_EQ(texture_->uploads, 1);
  ASSERT_TRUE(camera_->image_size().has_value());
  EXPECT_FLOAT_EQ(camera_->image_size()->x, static_cast<float>(kImageWidth));
  camera_->on_image(std::vector<std::uint8_t>{});
  show();
  EXPECT_TRUE(camera_->is_last_image_broken());
}

// A small JPEG whose frame header (SOF0) says 40000 x 40000 pixels: OpenCV throws for over 2^30 pixels.
std::vector<std::uint8_t> jpeg_with_huge_header() {
  constexpr std::uint8_t kMarker = 0xFF;
  constexpr std::uint8_t kStartOfFrame = 0xC0;
  constexpr std::size_t kHeightOffset = 5;  // marker (2), length (2), precision (1), then height (2) and width (2)
  constexpr std::uint8_t kSizeHigh = 0x9C;  // 40000 = 0x9C40
  constexpr std::uint8_t kSizeLow = 0x40;
  std::vector<std::uint8_t> jpeg = test_jpeg(kImageWidth, kImageHeight);
  for (std::size_t i = 0; i + kHeightOffset + 4 <= jpeg.size(); ++i) {
    if (jpeg[i] == kMarker && jpeg[i + 1] == kStartOfFrame) {
      jpeg[i + kHeightOffset] = kSizeHigh;
      jpeg[i + kHeightOffset + 1] = kSizeLow;
      jpeg[i + kHeightOffset + 2] = kSizeHigh;
      jpeg[i + kHeightOffset + 3] = kSizeLow;
      return jpeg;
    }
  }
  throw std::runtime_error("the test JPEG has no SOF0 header");
}

TEST_F(CameraImageTest, AnImageOpenCvWillNotReadIsBrokenAndDoesNotStopTheApp) {
  camera_->on_image(test_jpeg(kImageWidth, kImageHeight));
  show();
  camera_->on_image(jpeg_with_huge_header());
  EXPECT_NO_THROW(show());
  EXPECT_TRUE(camera_->is_last_image_broken());
  EXPECT_EQ(texture_->uploads, 1);
  ASSERT_TRUE(camera_->image_size().has_value());
  EXPECT_FLOAT_EQ(camera_->image_size()->x, static_cast<float>(kImageWidth));
}

TEST_F(CameraImageTest, TheLastImageStaysWhenThePanelCloses) {
  camera_->on_open();
  vision_.publish_jpeg(topics::kVisionImage, test_jpeg(kImageWidth, kImageHeight));
  run_for(loop_, kSettle);
  camera_->on_close();
  show();
  EXPECT_EQ(texture_->uploads, 1);
  EXPECT_EQ(camera_->image_count(), 1U);
}

}  // namespace
}  // namespace ondos::control_station
