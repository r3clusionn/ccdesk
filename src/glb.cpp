// Every index, offset and size is checked: a broken file gives an error, not a crash.
#include "glb.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <unordered_map>

#include "util.h"

namespace mesh {
namespace {
constexpr size_t kMaxFile = 400'000'000;
constexpr size_t kMaxCorners = 30'000'000;

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

struct Mat {  // column-major 4x4
  double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};
Mat operator*(const Mat& a, const Mat& b) {
  Mat o;
  for (int c = 0; c < 4; c++)
    for (int r = 0; r < 4; r++) {
      double s = 0;
      for (int k = 0; k < 4; k++) s += a.m[k * 4 + r] * b.m[c * 4 + k];
      o.m[c * 4 + r] = s;
    }
  return o;
}

std::string from_base64(std::string_view s) {
  std::string out;
  out.reserve(s.size() / 4 * 3);
  uint32_t acc = 0;
  int bits = 0;
  for (char c : s) {
    int v = c >= 'A' && c <= 'Z'   ? c - 'A'
            : c >= 'a' && c <= 'z' ? c - 'a' + 26
            : c >= '0' && c <= '9' ? c - '0' + 52
            : c == '+'             ? 62
            : c == '/'             ? 63
                                   : -1;
    if (v < 0) continue;
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) bits -= 8, out += (char)((acc >> bits) & 0xff);
  }
  return out;
}

struct Doc {
  json j;
  std::vector<std::string> buffers;
};

const json& item(const json& j, const char* list, int64_t i) {
  if (!j.contains(list) || !j.at(list).is_array() || i < 0 || (size_t)i >= j.at(list).size())
    fail(std::string("a reference points outside \"") + list + "\"");
  return j.at(list).at((size_t)i);
}

struct View {
  const unsigned char* p = nullptr;
  size_t count = 0, stride = 0;
  int type = 0;
};

View accessor(const Doc& d, int64_t i, const char* want) {
  const json& a = item(d.j, "accessors", i);
  if (a.contains("sparse") || !a.contains("bufferView")) fail("sparse or empty accessors aren't supported");
  if (a.at("type").get<std::string>() != want) fail(std::string("an accessor isn't ") + want);
  View v;
  v.type = a.at("componentType").get<int>();
  size_t comp = v.type == 5126 || v.type == 5125 ? 4 : v.type == 5123 || v.type == 5122 ? 2 : v.type == 5121 || v.type == 5120 ? 1 : 0;
  if (!comp) fail("unknown component type");
  size_t elem = comp * (std::string_view(want) == "VEC3" ? 3 : 1);
  const json& bv = item(d.j, "bufferViews", a.at("bufferView").get<int64_t>());
  int64_t bi = bv.at("buffer").get<int64_t>();
  if (bi < 0 || (size_t)bi >= d.buffers.size()) fail("a buffer view names a buffer that isn't there");
  const std::string& buf = d.buffers[(size_t)bi];
  auto num = [](const json& o, const char* k) {
    int64_t n = o.value(k, (int64_t)0);
    if (n < 0 || n > (int64_t)kMaxFile) fail(std::string("bad ") + k);
    return (size_t)n;
  };
  size_t off = num(bv, "byteOffset"), len = num(bv, "byteLength"), aoff = num(a, "byteOffset");
  v.count = num(a, "count");
  v.stride = num(bv, "byteStride");
  if (!v.stride) v.stride = elem;
  if (off > buf.size() || len > buf.size() - off) fail("a buffer view goes past the end of the file (is it cut off?)");
  if (v.stride < elem || (v.count && (aoff > len || elem > len - aoff || (v.count - 1) > (len - aoff - elem) / v.stride)))
    fail("an accessor goes past the end of its buffer view");
  v.p = (const unsigned char*)buf.data() + off + aoff;
  return v;
}

void vec3(const View& v, size_t i, float* o) {
  memcpy(o, v.p + i * v.stride, 12);
  for (int k = 0; k < 3; k++)
    if (!std::isfinite(o[k])) fail("a coordinate isn't a number");
}

void sub(const float* a, const float* b, float* o) {
  for (int k = 0; k < 3; k++) o[k] = a[k] - b[k];
}
void cross(const float* a, const float* b, float* o) {
  o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}
float len(const float* a) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }

// volume only for closed surfaces
void measure(Model& m) {
  for (int k = 0; k < 3; k++) m.mn[k] = 1e30f, m.mx[k] = -1e30f;
  size_t pc = 0;
  for (size_t pi = 0; pi < m.parts.size(); pi++) {
    Part& p = m.parts[pi];
    size_t first = pc, ntri = 0;
    while (pc < m.pieces.size() && m.pieces[pc].part == (int)pi) ntri += m.pieces[pc++].count / 3;
    struct Key {
      int64_t x, y, z;
      bool operator==(const Key&) const = default;
    };
    struct Hash {
      size_t operator()(const Key& k) const { return (size_t)(k.x * 73856093 ^ k.y * 19349663 ^ k.z * 83492791); }
    };
    std::unordered_map<Key, uint32_t, Hash> weld;
    std::unordered_map<uint64_t, int> edges;
    weld.reserve(ntri);
    edges.reserve(ntri * 2);
    for (size_t c = first; c < pc; c++)
      for (uint32_t i = m.pieces[c].first; i < m.pieces[c].first + m.pieces[c].count; i++) {
        const float* v = &m.verts[(size_t)m.idx[i] * 6];
        for (int k = 0; k < 3; k++) p.mn[k] = std::min(p.mn[k], v[k]), p.mx[k] = std::max(p.mx[k], v[k]);
      }
    float mid[3] = {(p.mn[0] + p.mx[0]) / 2, (p.mn[1] + p.mx[1]) / 2, (p.mn[2] + p.mx[2]) / 2};
    double vol = 0;
    for (size_t c = first; c < pc; c++)
      for (uint32_t i = m.pieces[c].first; i + 2 < m.pieces[c].first + m.pieces[c].count; i += 3) {
        uint32_t id[3];
        float q[3][3];
        for (int n = 0; n < 3; n++) {
          const float* v = &m.verts[(size_t)m.idx[i + n] * 6];
          Key key{std::llround(v[0] * 1000.0), std::llround(v[1] * 1000.0), std::llround(v[2] * 1000.0)};
          id[n] = weld.try_emplace(key, (uint32_t)weld.size()).first->second;
          sub(v, mid, q[n]);
        }
        if (id[0] == id[1] || id[1] == id[2] || id[0] == id[2]) continue;
        float x[3];
        cross(q[1], q[2], x);
        vol += (q[0][0] * x[0] + q[0][1] * x[1] + q[0][2] * x[2]) / 6.0;
        for (int n = 0; n < 3; n++) {
          uint32_t a = id[n], b = id[(n + 1) % 3];
          edges[(uint64_t)std::min(a, b) << 32 | std::max(a, b)] += a < b ? 1 : -1;
        }
      }
    p.vol = std::fabs(vol);
    p.closed = !edges.empty() && std::all_of(edges.begin(), edges.end(), [](auto& e) { return e.second == 0; });
    for (int k = 0; k < 3; k++) {
      m.mn[k] = std::min(m.mn[k], p.mn[k]), m.mx[k] = std::max(m.mx[k], p.mx[k]);
      if (p.size[k] <= 0) p.size[k] = p.mx[k] - p.mn[k];
    }
    m.vol += p.vol;
  }
}

void load_stl(const std::string& data, Model& m) {
  auto push = [&](const float* n, const float* a, const float* b, const float* c) {
    float nn[3] = {n[0], n[1], n[2]};
    if (nn[0] == 0 && nn[1] == 0 && nn[2] == 0) {
      float u[3], w[3];
      sub(b, a, u), sub(c, a, w), cross(u, w, nn);
      if (float l = len(nn); l > 0)
        for (float& x : nn) x /= l;
    }
    for (const float* p : {a, b, c}) {
      for (int k = 0; k < 3; k++)
        if (!std::isfinite(p[k])) fail("a coordinate isn't a number");
      m.idx.push_back((uint32_t)m.idx.size());
      m.verts.insert(m.verts.end(), {p[0], p[1], p[2], nn[0], nn[1], nn[2]});
    }
  };
  bool binary = false;
  if (data.size() >= 84) {
    uint32_t n;
    memcpy(&n, data.data() + 80, 4);
    if (84 + (size_t)n * 50 == data.size()) {
      if ((size_t)n * 3 > kMaxCorners) fail("too many triangles to show here");
      binary = true;
      m.verts.reserve((size_t)n * 18);
      for (uint32_t i = 0; i < n; i++) {
        float t[12];
        memcpy(t, data.data() + 84 + (size_t)i * 50, 48);
        push(t, t + 3, t + 6, t + 9);
      }
    }
  }
  if (!binary) {
    float n[3] = {0, 0, 0}, p[3][3];
    int k = 0;
    size_t pos = 0;
    while (pos < data.size() && m.idx.size() < kMaxCorners) {
      size_t e = data.find('\n', pos);
      if (e == std::string::npos) e = data.size();
      std::string l = util::trim(std::string_view(data).substr(pos, e - pos));
      pos = e + 1;
      if (l.starts_with("facet normal")) {
        sscanf(l.c_str() + 12, "%f %f %f", &n[0], &n[1], &n[2]);
        k = 0;
      } else if (l.starts_with("vertex") && k < 3) {
        if (sscanf(l.c_str() + 6, "%f %f %f", &p[k][0], &p[k][1], &p[k][2]) != 3) continue;
        if (++k == 3) push(n, p[0], p[1], p[2]);
      }
    }
  }
  if (m.idx.empty()) fail("no triangles found");
  m.parts.emplace_back();
  m.pieces.push_back({0, 0, (uint32_t)m.idx.size()});
}

void open_gltf(const std::string& path, const std::string& data, Doc& d) {
  std::string bin;
  bool glb = data.size() >= 4 && data.compare(0, 4, "glTF") == 0;
  if (glb) {
    auto u32 = [&](size_t at) {
      uint32_t v;
      memcpy(&v, data.data() + at, 4);
      return v;
    };
    if (data.size() < 20) fail("the file is cut off");
    if (u32(4) != 2) fail("only glTF 2.0 can be read");
    size_t total = u32(8);
    if (total > data.size()) fail("the file is cut off: " + std::to_string(data.size()) + " of " + std::to_string(total) + " bytes");
    bool have = false;
    for (size_t at = 12; at + 8 <= total;) {
      size_t n = u32(at);
      uint32_t type = u32(at + 4);
      if (n > total - at - 8) fail("a chunk goes past the end of the file");
      if (type == 0x4E4F534A && !have) d.j = json::parse(data.begin() + (long)at + 8, data.begin() + (long)(at + 8 + n)), have = true;
      else if (type == 0x004E4942 && bin.empty()) bin = data.substr(at + 8, n);
      at += 8 + ((n + 3) & ~(size_t)3);
    }
    if (!have) fail("there is no JSON in it");
  } else {
    d.j = json::parse(data);
  }
  if (!d.j.is_object() || !d.j.contains("asset")) fail("this isn't a glTF file");
  if (d.j.contains("extensionsRequired"))
    for (auto& e : d.j.at("extensionsRequired")) {
      std::string n = e.get<std::string>();
      if (!n.starts_with("KHR_materials") && n != "KHR_texture_transform") fail("it needs " + n + " (compressed models can't be read)");
    }
  if (!d.j.contains("buffers")) return;
  size_t total = 0;
  for (auto& b : d.j.at("buffers")) {
    std::string uri = b.value("uri", std::string()), got;
    if (uri.empty()) {
      if (!glb) fail("a buffer has no data");
      got = std::move(bin);
    } else if (uri.starts_with("data:")) {
      size_t at = uri.find(";base64,");
      if (at == std::string::npos) fail("an embedded buffer isn't base64");
      got = from_base64(std::string_view(uri).substr(at + 8));
    } else {  // a file next to it, nothing further away
      std::string name = util::replace_all(uri, "%20", " ");
      if (name.find("..") != std::string::npos || name.find(':') != std::string::npos || name[0] == '/' || name[0] == '\\')
        fail("a buffer is outside the model's folder");
      std::string f = util::dirname(path) + "/" + name;
      if (util::fsize(f) > (int64_t)kMaxFile) fail("too big to show here");
      auto s = util::read_file(f);
      if (!s) fail("can't open " + name);
      got = std::move(*s);
    }
    if (got.size() < (size_t)std::max<int64_t>(0, b.value("byteLength", (int64_t)0))) fail("a buffer is shorter than the file says (is it cut off?)");
    if ((total += got.size()) > kMaxFile * 2) fail("too big to show here");
    d.buffers.push_back(std::move(got));
  }
}

Mat local_matrix(const json& n) {
  Mat r;
  auto arr = [&](const char* k, size_t len, double* out) {
    if (!n.contains(k)) return false;
    const json& a = n.at(k);
    if (!a.is_array() || a.size() != len) fail(std::string("bad node ") + k);
    for (size_t i = 0; i < len; i++) out[i] = a[i].get<double>();
    return true;
  };
  if (arr("matrix", 16, r.m)) return r;
  double t[3] = {0, 0, 0}, q[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};
  arr("translation", 3, t), arr("rotation", 4, q), arr("scale", 3, s);
  double x = q[0], y = q[1], z = q[2], w = q[3];
  double R[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 2 * (x * y - z * w), 1 - 2 * (x * x + z * z),
                 2 * (y * z + x * w),     2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)};
  for (int c = 0; c < 3; c++) {
    for (int k = 0; k < 3; k++) r.m[c * 4 + k] = R[c * 3 + k] * s[c];
    r.m[12 + c] = t[c];
  }
  return r;
}

std::string str_at(const json& o, const char* k) { return o.is_object() && o.contains(k) && o.at(k).is_string() ? o.at(k).get<std::string>() : ""; }

void load_gltf(const std::string& path, const std::string& data, Model& m) {
  Doc d;
  open_gltf(path, data, d);
  const json& asset = d.j.at("asset");
  json ax = asset.is_object() ? asset.value("extras", json::object()) : json::object();
  m.title = str_at(ax, "title"), m.about = str_at(ax, "about"), m.made = str_at(ax, "made");
  Mat root;
  double unit = str_at(ax, "unit") == "mm" ? 1 : 1000;
  root.m[0] = root.m[5] = root.m[10] = unit;
  if (str_at(ax, "up") != "Z") {  // glTF is Y up: (x, y, z) -> (x, -z, y)
    Mat yz;
    yz.m[5] = 0, yz.m[6] = 1, yz.m[9] = -1, yz.m[10] = 0;
    root = root * yz;
  }
  // trimesh writes sRGB colours; the standard says linear
  bool srgb = str_at(asset, "generator").find("trimesh") != std::string::npos;

  if (!d.j.contains("nodes")) fail("there are no nodes in it");
  const json& nodes = d.j.at("nodes");
  size_t nn = nodes.size();
  std::vector<int> roots;
  if (d.j.contains("scenes")) {
    const json& sc = item(d.j, "scenes", d.j.value("scene", (int64_t)0));
    if (sc.contains("nodes"))
      for (auto& i : sc.at("nodes")) roots.push_back(i.get<int>());
  } else {
    std::vector<bool> child(nn);
    for (auto& n : nodes)
      if (n.contains("children"))
        for (auto& c : n.at("children"))
          if (size_t i = c.get<size_t>(); i < nn) child[i] = true;
    for (size_t i = 0; i < nn; i++)
      if (!child[i]) roots.push_back((int)i);
  }

  struct Buf {
    Part part;
    std::vector<std::pair<Piece, std::vector<uint32_t>>> pieces;
  };
  std::vector<Buf> bufs;
  std::map<std::string, size_t> labelled;
  struct Todo {
    int node;
    Mat at;
    std::string parent;
  };
  std::vector<Todo> todo;
  for (auto it = roots.rbegin(); it != roots.rend(); ++it) todo.push_back({*it, root, ""});
  std::vector<bool> seen(nn);
  size_t corners = 0, indices = 0;
  while (!todo.empty()) {
    Todo t = std::move(todo.back());
    todo.pop_back();
    const json& n = item(d.j, "nodes", t.node);
    if (seen[(size_t)t.node]) fail("the node tree goes in a circle");
    seen[(size_t)t.node] = true;
    Mat at = t.at * local_matrix(n);
    std::string name = str_at(n, "name");
    if (n.contains("children")) {
      const json& ch = n.at("children");
      for (size_t i = ch.size(); i-- > 0;) todo.push_back({ch.at(i).get<int>(), at, name});
    }
    if (!n.contains("mesh")) continue;
    const json& me = item(d.j, "meshes", n.at("mesh").get<int64_t>());
    json x = n.value("extras", json::object());
    if (!x.is_object()) x = json::object();
    std::string label = str_at(x, "label");
    size_t pi = bufs.size();
    if (!label.empty()) {
      auto [it, fresh] = labelled.try_emplace(label, pi);
      pi = it->second;
    }
    if (pi == bufs.size()) {
      Part p;
      p.name = !label.empty() ? label : !name.empty() ? name : str_at(me, "name");
      if (p.name.empty()) p.name = "part " + std::to_string(pi + 1);
      p.group = str_at(x, "group");
      if (p.group.empty()) p.group = !t.parent.empty() ? t.parent : "Parts";
      p.note = str_at(x, "note"), p.paint = str_at(x, "paint");
      if (x.contains("qty") && x.at("qty").is_number_integer()) p.qty = x.at("qty").get<int>();
      if (x.contains("printed") && x.at("printed").is_boolean()) p.printed = x.at("printed").get<bool>() ? 1 : 0;
      if (x.contains("size") && x.at("size").is_array() && x.at("size").size() == 3)
        for (int k = 0; k < 3; k++) p.size[k] = x.at("size")[k].get<float>();
      bufs.push_back({std::move(p), {}});
    }

    // mirrored placements turn triangles inside out
    const double* a = at.m;
    double det = a[0] * (a[5] * a[10] - a[9] * a[6]) - a[4] * (a[1] * a[10] - a[9] * a[2]) + a[8] * (a[1] * a[6] - a[5] * a[2]);
    // cofactor matrix, so uneven scales stay right
    double cof[9] = {a[5] * a[10] - a[6] * a[9], a[6] * a[8] - a[4] * a[10], a[4] * a[9] - a[5] * a[8],
                     a[2] * a[9] - a[1] * a[10], a[0] * a[10] - a[2] * a[8], a[1] * a[8] - a[0] * a[9],
                     a[1] * a[6] - a[2] * a[5],  a[2] * a[4] - a[0] * a[6],  a[0] * a[5] - a[1] * a[4]};
    for (auto& pr : me.at("primitives")) {
      if (pr.value("mode", 4) != 4) continue;
      const json& attr = pr.at("attributes");
      View pos = accessor(d, attr.at("POSITION").get<int64_t>(), "VEC3");
      if (pos.type != 5126) fail("positions must be floats");
      View nrm, ind;
      if (attr.contains("NORMAL")) nrm = accessor(d, attr.at("NORMAL").get<int64_t>(), "VEC3");
      if (nrm.p && (nrm.type != 5126 || nrm.count < pos.count)) nrm = {};
      if (pr.contains("indices")) {
        ind = accessor(d, pr.at("indices").get<int64_t>(), "SCALAR");
        if (ind.type != 5121 && ind.type != 5123 && ind.type != 5125) fail("indices must be unsigned integers");
      }
      size_t count = ind.p ? ind.count : pos.count;
      count -= count % 3;
      if ((corners += pos.count) > kMaxCorners || (indices += count) > kMaxCorners) fail("too many triangles to show here");

      Piece pc;
      pc.part = (int)pi;
      if (pr.contains("material")) {
        const json& mat = item(d.j, "materials", pr.at("material").get<int64_t>());
        if (mat.contains("pbrMetallicRoughness") && mat.at("pbrMetallicRoughness").contains("baseColorFactor")) {
          const json& c = mat.at("pbrMetallicRoughness").at("baseColorFactor");
          for (int k = 0; k < 4; k++) pc.color[k] = std::clamp(c.at((size_t)k).get<float>(), 0.0f, 1.0f);
          if (!srgb)
            for (int k = 0; k < 3; k++)
              pc.color[k] = pc.color[k] <= 0.0031308f ? pc.color[k] * 12.92f : 1.055f * std::pow(pc.color[k], 1 / 2.4f) - 0.055f;
        }
        pc.blend = str_at(mat, "alphaMode") == "BLEND" && pc.color[3] < 0.999f;
      }
      if (!pc.blend) pc.color[3] = 1;
      Buf& b = bufs[pi];
      size_t q = 0;
      while (q < b.pieces.size() && (memcmp(b.pieces[q].first.color, pc.color, sizeof pc.color) || b.pieces[q].first.blend != pc.blend)) q++;
      if (q == b.pieces.size()) b.pieces.push_back({pc, {}});
      auto& out = b.pieces[q].second;

      uint32_t base = (uint32_t)(m.verts.size() / 6);
      for (size_t i = 0; i < pos.count; i++) {
        float v[3], vn[3] = {0, 0, 0}, w[3], wn[3];
        vec3(pos, i, v);
        if (nrm.p) vec3(nrm, i, vn);
        for (int r = 0; r < 3; r++) {
          w[r] = (float)(a[r] * v[0] + a[4 + r] * v[1] + a[8 + r] * v[2] + a[12 + r]);
          wn[r] = (float)((cof[r * 3] * vn[0] + cof[r * 3 + 1] * vn[1] + cof[r * 3 + 2] * vn[2]) * (det < 0 ? -1 : 1));
        }
        if (float l = len(wn); l > 0)
          for (float& k : wn) k /= l;
        m.verts.insert(m.verts.end(), {w[0], w[1], w[2], wn[0], wn[1], wn[2]});
      }
      size_t start = out.size();
      for (size_t i = 0; i < count; i++) {
        uint32_t k = (uint32_t)i;
        if (ind.p) {
          k = 0;
          memcpy(&k, ind.p + i * ind.stride, ind.type == 5125 ? 4 : ind.type == 5123 ? 2 : 1);
          if (k >= pos.count) fail("an index points past the last vertex");
        }
        out.push_back(base + k);
      }
      if (det < 0)
        for (size_t i = start; i + 2 < out.size(); i += 3) std::swap(out[i + 1], out[i + 2]);
      if (!nrm.p) {
        for (size_t i = start; i + 2 < out.size(); i += 3) {
          float *p[3] = {&m.verts[(size_t)out[i] * 6], &m.verts[(size_t)out[i + 1] * 6], &m.verts[(size_t)out[i + 2] * 6]};
          float u[3], w[3], f[3];
          sub(p[1], p[0], u), sub(p[2], p[0], w), cross(u, w, f);
          float fl = len(f);
          if (fl <= 0) continue;
          for (int c = 0; c < 3; c++) {
            sub(p[(c + 1) % 3], p[c], u), sub(p[(c + 2) % 3], p[c], w);
            float ul = len(u), wl = len(w);
            if (ul <= 0 || wl <= 0) continue;
            float ang = std::acos(std::clamp((u[0] * w[0] + u[1] * w[1] + u[2] * w[2]) / (ul * wl), -1.0f, 1.0f));
            for (int k = 0; k < 3; k++) p[c][3 + k] += f[k] / fl * ang;
          }
        }
        for (size_t i = base; i < m.verts.size() / 6; i++) {
          float* n3 = &m.verts[i * 6 + 3];
          if (float l = len(n3); l > 0)
            for (int k = 0; k < 3; k++) n3[k] /= l;
        }
      }
    }
  }
  m.idx.reserve(indices);
  for (auto& b : bufs) {
    size_t before = m.idx.size();
    for (auto& [pc, v] : b.pieces) {
      if (v.empty()) continue;
      pc.part = (int)m.parts.size(), pc.first = (uint32_t)m.idx.size(), pc.count = (uint32_t)v.size();
      if (m.idx.size() == before) memcpy(b.part.color, pc.color, sizeof pc.color);
      m.idx.insert(m.idx.end(), v.begin(), v.end());
      m.pieces.push_back(pc);
      v = {};
    }
    if (m.idx.size() > before) m.parts.push_back(std::move(b.part));
  }
  if (m.idx.empty()) fail("no triangles found");
}

}  // namespace

Model load(const std::string& path) {
  Model m;
  try {
    if (util::fsize(path) > (int64_t)kMaxFile)
      fail("Too big to show here (" + std::to_string(util::fsize(path) / 1000000) + " MB). \"Open with…\" opens it in another program.");
    auto data = util::read_file(path);
    if (!data) fail("can't open");
    std::string l = util::lower(path);
    if (util::ends_with(l, ".stl")) load_stl(*data, m);
    else load_gltf(path, *data, m);
    measure(m);
  } catch (const std::exception& e) {
    std::string why = e.what();
    if (why.starts_with("[json")) why = "the JSON in it is broken";
    m = Model();
    m.error = why;
  }
  return m;
}

}  // namespace mesh
