#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace mesh {
struct Piece {
  int part = 0;
  uint32_t first = 0, count = 0;  // in idx
  float color[4] = {0.62f, 0.68f, 0.78f, 1};
  bool blend = false;
};

struct Part {
  std::string name, group, note, paint;
  int qty = 0;
  int printed = -1;  // -1: the file doesn't say
  float size[3] = {0, 0, 0};
  float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
  double vol = 0;  // mm^3
  bool closed = false;
  float color[4] = {0.62f, 0.68f, 0.78f, 1};
};

struct Model {  // mm, Z up
  std::vector<float> verts;  // position, normal
  std::vector<uint32_t> idx;
  std::vector<Piece> pieces;
  std::vector<Part> parts;
  float mn[3] = {0, 0, 0}, mx[3] = {0, 0, 0};
  double vol = 0;
  std::string title, about, made, error;
};

Model load(const std::string& path);  // .stl, .glb or .gltf; never throws

}  // namespace mesh
