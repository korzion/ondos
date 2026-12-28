// MazeReader of C · Vision (design document C.5): reads the walls and the exit of the maze plate in one frame and
// finds the matching maze file (vision/maze_reader.py).
//
// It works on the top-down image of BoardCalibrator::rectify(): the plate is black, the inner walls are white and the
// exit marker is a green square. It does not decide when to scan or what to publish: that is the scan path
// (MazeScanPath) and VisionNode.
#pragma once

#include <memory>
#include <opencv2/core.hpp>
#include <optional>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision {

// Scans the walls and the exit marker of the maze plate and compares the scan with the maze files.
class MazeReader {
 public:
  // calibrator: BoardCalibrator, or any type with its is_calibrated(), camera_height_mm(), plate_size_mm(),
  // rectified_px_per_mm() and rectify() (the tests' StubCalibrator). The reader reads the variables and the calibrator
  // at every scan(), so both must outlive it.
  template <typename Calibrator>
  MazeReader(const MazeGridConfig& grid, const VisionVariables& variables, const Calibrator& calibrator)
      : grid_(grid), variables_(variables), plate_(std::make_unique<PlateImageOf<Calibrator>>(calibrator)) {}
  ~MazeReader();
  MazeReader(MazeReader&&) noexcept;
  MazeReader& operator=(MazeReader&&) = delete;
  MazeReader(const MazeReader&) = delete;
  MazeReader& operator=(const MazeReader&) = delete;

  // The maze seen in this frame (plate level), or empty with last_failure_reason() set. The maze_id is a placeholder
  // and start_cell is empty: there is no start marker (IF-04). With a selected target the exit marker is not needed:
  // when it is not found, the exit fields give the target (its cell and the cell centre).
  std::optional<MazeGrid> scan(const cv::Mat& frame, std::optional<Cell> target_cell = std::nullopt);
  // Whether the last valid scan() found the exit marker.
  [[nodiscard]] bool is_exit_marker_found() const;

  // The maze file with the same grid, walls and exit cell as the scan, or empty. The file is returned with the scan's
  // ball_diameter_mm, which comes from the control variable (C.7).
  // ASSUMPTION (#308): a scan without the exit marker does not know the exit cell of the file. The first file with the
  // same grid and walls matches it and gets the exit fields of the scan, so unchanged walls keep the maze_id (IF-04).
  [[nodiscard]] std::optional<MazeGrid> match(const MazeGrid& scan, const std::vector<MazeGrid>& files,
                                              bool is_exit_marker_found = true) const;

  // Why the last scan() gave nothing (an edit_state reason, IF-04); empty after a valid scan.
  // ASSUMPTION (#48): an addition to C.5, so that the reason reaches vision/edit_state.
  [[nodiscard]] std::optional<msg::EditReason> last_failure_reason() const;

 private:
  // What a scan needs of the calibrator.
  class PlateImage {
   public:
    virtual ~PlateImage() = default;
    [[nodiscard]] virtual bool is_calibrated() const = 0;
    [[nodiscard]] virtual std::optional<double> camera_height_mm() const = 0;
    [[nodiscard]] virtual cv::Size2d plate_size_mm() const = 0;
    [[nodiscard]] virtual cv::Vec2d rectified_px_per_mm(cv::Size size_px) const = 0;
    [[nodiscard]] virtual cv::Mat rectify(const cv::Mat& frame, cv::Size size_px) const = 0;
  };

  template <typename Calibrator>
  class PlateImageOf final : public PlateImage {
   public:
    explicit PlateImageOf(const Calibrator& calibrator) : calibrator_(calibrator) {}
    [[nodiscard]] bool is_calibrated() const override { return calibrator_.is_calibrated(); }
    [[nodiscard]] std::optional<double> camera_height_mm() const override { return calibrator_.camera_height_mm(); }
    [[nodiscard]] cv::Size2d plate_size_mm() const override { return calibrator_.plate_size_mm(); }
    [[nodiscard]] cv::Vec2d rectified_px_per_mm(cv::Size size_px) const override {
      return calibrator_.rectified_px_per_mm(size_px);
    }
    [[nodiscard]] cv::Mat rectify(const cv::Mat& frame, cv::Size size_px) const override {
      return calibrator_.rectify(frame, size_px);
    }

   private:
    const Calibrator& calibrator_;
  };

  struct Layout;
  struct Edge;

  std::optional<MazeGrid> fail(msg::EditReason reason);
  [[nodiscard]] Layout layout() const;
  [[nodiscard]] std::optional<BoardPoint> find_exit_mm(const cv::Mat& exit_mask, const Layout& layout) const;
  [[nodiscard]] cv::Mat wall_mask(const cv::Mat& image, const cv::Mat& hsv, const cv::Mat& exit_mask,
                                  const Layout& layout) const;
  [[nodiscard]] double wall_grey_level(const cv::Mat& grey, const cv::Mat& is_floor_or_wall,
                                       const Layout& layout) const;
  [[nodiscard]] cv::Rect playing_area_px(const Layout& layout) const;
  [[nodiscard]] std::vector<std::vector<int>> read_walls(const cv::Mat& wall_mask, const Layout& layout) const;
  [[nodiscard]] Edge vertical_edge(int row, int line) const;
  [[nodiscard]] Edge horizontal_edge(int line, int col) const;
  [[nodiscard]] bool has_wall(const cv::Mat& wall_mask, const Layout& layout, const Edge& edge) const;
  [[nodiscard]] cv::Rect band_px(const Layout& layout, const Edge& edge) const;
  [[nodiscard]] std::optional<MazeGrid> build_maze(const std::vector<std::vector<int>>& walls,
                                                   std::optional<BoardPoint> exit_centre_mm,
                                                   std::optional<Cell> target_cell) const;

  MazeGridConfig grid_;
  const VisionVariables& variables_;
  std::unique_ptr<PlateImage> plate_;
  std::optional<msg::EditReason> last_failure_reason_;
  bool is_exit_marker_found_ = false;
};

// Same grid and walls; the exit cell may differ.
[[nodiscard]] bool is_same_walls(const MazeGrid& first, const MazeGrid& second);

// Same grid, walls and exit cell: the maze_id stays (IF-04 "unchanged walls keep the maze_id").
[[nodiscard]] bool is_same_layout(const MazeGrid& first, const MazeGrid& second);

}  // namespace ondos::vision
