// vision_make_sheet: draws the printed sheet of C-T1 as an A4 PNG, as vision/fixtures/C-T1/make_sheet.py does.
//
//   vision_make_sheet [--sheet PATH] [--out PATH] [--dpi N]
//
// Defaults: vision/fixtures/C-T1/sheet.json, vision/fixtures/C-T1/sheet_a4.png, 300 dpi.
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>

#include "c_t1_sheet.h"

int main(int argc, char** argv) {
  namespace t = ondos::vision::tests;
  std::string sheet_path = ONDOS_C_T1_SHEET_FILE;
  std::string out_path = ONDOS_C_T1_SHEET_PNG;
  double dpi = t::kSheetDefaultDpi;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (i + 1 >= argc || (argument != "--sheet" && argument != "--out" && argument != "--dpi")) {
      std::cerr << "usage: vision_make_sheet [--sheet PATH] [--out PATH] [--dpi N]\n";
      return 2;
    }
    const std::string value = argv[++i];
    if (argument == "--sheet") {
      sheet_path = value;
    } else if (argument == "--out") {
      out_path = value;
    } else {
      dpi = std::strtod(value.c_str(), nullptr);
    }
  }
  try {
    const cv::Size size = t::write_sheet(t::load_sheet(sheet_path), out_path, dpi);
    std::cout << out_path << ": " << size.width << " x " << size.height << " px at " << dpi << " dpi\n";
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << "\n";
    return 1;
  }
  return 0;
}
