// A maze cell {row, col} (D4): row 0 / col 0 at the origin corner; rows grow to +y, cols to +x.
#pragma once

namespace ondos {

struct Cell {
  int row = 0;
  int col = 0;

  friend bool operator==(Cell a, Cell b) { return a.row == b.row && a.col == b.col; }
  friend bool operator!=(Cell a, Cell b) { return !(a == b); }
};

}  // namespace ondos
