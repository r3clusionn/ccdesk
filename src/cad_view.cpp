#include "gl.h"
#include "remote.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <future>
#include <set>

#include "app.h"
#include "glb.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "stb_image_write.h"

using namespace theme;
namespace fs = std::filesystem;

void wake_ui();

namespace {
constexpr float kHalfFov = 0.35f;

struct Target {
  GLuint fbo = 0, tex = 0, ms = 0, ms_color = 0, depth = 0;
  int w = 0, h = 0;
  std::string key;
};

struct Model {
  std::string path, error, src;
  double mtime = 0;
  std::shared_ptr<mesh::Model> d;
  std::future<std::shared_ptr<mesh::Model>> job;
  GLuint vao = 0, vbo = 0, ibo = 0;
  int gen = 0;
  Target target[2];
  size_t tris = 0;
  std::vector<std::string> keys;
  bool has_prev = false;
  size_t p_tris = 0;
  float p_size[3] = {0, 0, 0};
  double p_vol = 0;
  bool converting = false;
  double since = 0;
  float yaw = 0.7f, pitch = 0.45f, fit_yaw = 0.7f, fit_pitch = 0.45f, zoom = 1, pan[3] = {0, 0, 0};
  float dist = 1;
  std::set<std::string> hidden, folded;
  std::string sel, query;
  bool scroll_to_sel = false;
  bool see = false, bought = true, flip = false;
  float explode = 0, cutpos = 0.5f;
  int cut = 0;
  bool paint_on = false, paint_loaded = false;
  ImU32 paint[3] = {0, 0, 0};
};

std::map<std::string, Model> g_models;
std::string g_open;
std::string g_open_by;
std::string g_page_pick;
constexpr int64_t kMeshMax = 400'000'000;
const char* kPaints[] = {"main", "accent", "metal"};

bool ends_any(const std::string& p, std::initializer_list<const char*> ext) {
  std::string l = util::lower(p);
  for (auto e : ext)
    if (util::ends_with(l, e)) return true;
  return false;
}
bool is_step(const std::string& p) { return ends_any(p, {".step", ".stp", ".brep"}); }

GLuint g_prog = 0;
struct {
  GLint mvp, nm, off, color, cut, mode;
} U;

GLuint compile(GLenum type, const char* src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  return s;
}

void ensure_prog() {
  if (g_prog) return;
  const char* vs = GLSL_HEADER R"(layout(location=0) in vec3 pos; layout(location=1) in vec3 nrm;
uniform mat4 mvp; uniform mat3 nm; uniform vec3 off;
out vec3 vn; out vec3 wp;
void main(){ vn = nm * nrm; wp = pos + off; gl_Position = mvp * vec4(wp,1.0); })";
  // 0: lit, 1: flat (ids, lines). The inside of a cut is drawn flat.
  const char* fs = GLSL_HEADER R"(precision highp float;
in vec3 vn; in vec3 wp; uniform vec4 color; uniform vec4 cut; uniform int mode; out vec4 o;
void main(){
  if (dot(cut.xyz, wp) > cut.w) discard;
  if (mode == 1) { o = color; return; }
  if (!gl_FrontFacing && dot(cut.xyz, cut.xyz) > 0.0) { o = vec4(color.rgb*0.45, color.a); return; }
  vec3 n = normalize(gl_FrontFacing ? vn : -vn);
  float k = 0.30 + 0.55*max(dot(n, normalize(vec3(0.4,0.7,0.6))),0.0) + 0.22*max(dot(n, normalize(vec3(-0.6,-0.2,0.4))),0.0);
  float rim = pow(1.0 - clamp(abs(n.z), 0.0, 1.0), 3.0) * 0.16;
  o = vec4(color.rgb*k + rim, color.a);
})";
  g_prog = glCreateProgram();
  glAttachShader(g_prog, compile(GL_VERTEX_SHADER, vs));
  glAttachShader(g_prog, compile(GL_FRAGMENT_SHADER, fs));
  glLinkProgram(g_prog);
  U = {glGetUniformLocation(g_prog, "mvp"), glGetUniformLocation(g_prog, "nm"), glGetUniformLocation(g_prog, "off"),
       glGetUniformLocation(g_prog, "color"), glGetUniformLocation(g_prog, "cut"), glGetUniformLocation(g_prog, "mode")};
}

void upload(Model& m, std::shared_ptr<mesh::Model> d) {
  if (!d->error.empty()) {
    m.error = d->error;
    return;
  }
  if (m.d) {
    m.has_prev = true;
    m.p_tris = m.tris, m.p_vol = m.d->vol;
    for (int k = 0; k < 3; k++) m.p_size[k] = m.d->mx[k] - m.d->mn[k];
  } else if (!ends_any(m.path, {".stl", ".step", ".stp", ".brep"})) {
    m.yaw = m.fit_yaw = -2.356f, m.pitch = m.fit_pitch = 0.5f;
  }
  if (!m.vao) {
    glGenVertexArrays(1, &m.vao);
    glGenBuffers(1, &m.vbo);
    glGenBuffers(1, &m.ibo);
  }
  glBindVertexArray(m.vao);
  glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(d->verts.size() * sizeof(float)), d->verts.data(), GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(d->idx.size() * sizeof(uint32_t)), d->idx.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void*)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (void*)12);
  glBindVertexArray(0);
  m.tris = d->idx.size() / 3;
  d->verts = {}, d->idx = {};
  std::map<std::string, int> seen;
  m.keys.clear();
  for (auto& p : d->parts) {
    if (p.name.empty()) p.name = util::basename(m.path);
    if (p.group.empty()) p.group = "Parts";
    int n = ++seen[p.name];
    m.keys.push_back(n > 1 ? p.name + " #" + std::to_string(n) : p.name);
  }
  m.d = std::move(d);
  m.gen++;
  m.error.clear();
}

void parse(Model& m, const std::string& file) {
  m.src = file;
  m.job = std::async(std::launch::async, [file] {
    auto r = std::make_shared<mesh::Model>(mesh::load(file));
    wake_ui();
    return r;
  });
}

std::string cad_python() {
  for (auto e : {"bin/python", "Scripts/python.exe"})
    if (std::string p = util::home() + "/.local/share/ccdesk/cad/" + e; util::exists(p)) return p;
  return util::find_exe(plat::win ? "python" : "python3");
}

// STEP/BREP to a mesh: .glb keeps parts and colours, .stl is one shape
const char* kToMesh = R"(import sys, os
from OCP.BRepMesh import BRepMesh_IncrementalMesh
from OCP.Bnd import Bnd_Box
from OCP.BRepBndLib import BRepBndLib
p, out = sys.argv[1:3]
big = os.path.getsize(p) > 5e6
def mesh(s):
    if s.IsNull(): sys.exit('there is no shape in it')
    b = Bnd_Box(); BRepBndLib.Add_s(s, b, False); d = b.SquareExtent() ** .5
    BRepMesh_IncrementalMesh(s, d * .001 if big else min(.05, d * .001), False, .5 if big else .2, True)
if out.endswith('.glb'):
    from OCP.STEPCAFControl import STEPCAFControl_Reader
    from OCP.TDocStd import TDocStd_Document
    from OCP.TCollection import TCollection_ExtendedString, TCollection_AsciiString
    from OCP.XCAFDoc import XCAFDoc_DocumentTool
    from OCP.TDF import TDF_LabelSequence
    from OCP.RWGltf import RWGltf_CafWriter
    from OCP.RWMesh import RWMesh_CoordinateSystem
    from OCP.TColStd import TColStd_IndexedDataMapOfStringString
    from OCP.Message import Message_ProgressRange
    from OCP.TopoDS import TopoDS_Compound
    from OCP.BRep import BRep_Builder
    doc = TDocStd_Document(TCollection_ExtendedString('XmlOcaf'))
    r = STEPCAFControl_Reader()
    r.SetNameMode(True); r.SetColorMode(True); r.SetLayerMode(True)
    if int(r.ReadFile(p)) != 1: sys.exit('not a readable STEP file')
    if not r.Transfer(doc): sys.exit('the parts could not be read')
    st = XCAFDoc_DocumentTool.ShapeTool_s(doc.Main())
    top = TDF_LabelSequence(); st.GetFreeShapes(top)
    all = TopoDS_Compound(); bb = BRep_Builder(); bb.MakeCompound(all)
    for i in range(top.Length()): bb.Add(all, st.GetShape_s(top.Value(i + 1)))
    mesh(all)
    w = RWGltf_CafWriter(TCollection_AsciiString(out + '.part.glb'), True)
    c = w.ChangeCoordinateSystemConverter()
    c.SetInputLengthUnit(0.001)
    c.SetInputCoordinateSystem(RWMesh_CoordinateSystem.RWMesh_CoordinateSystem_Zup)
    w.SetMergeFaces(True)
    if not w.Perform(doc, TColStd_IndexedDataMapOfStringString(), Message_ProgressRange()): sys.exit('the mesh could not be written')
    os.replace(out + '.part.glb', out)
else:
    from OCP.StlAPI import StlAPI_Writer
    if p.lower().endswith('.brep'):
        from OCP.BRepTools import BRepTools
        from OCP.BRep import BRep_Builder
        from OCP.TopoDS import TopoDS_Shape
        s = TopoDS_Shape(); BRepTools.Read_s(s, p, BRep_Builder())
    else:
        from OCP.STEPControl import STEPControl_Reader
        r = STEPControl_Reader()
        if int(r.ReadFile(p)) != 1: sys.exit('not a readable STEP file')
        r.TransferRoots(); s = r.OneShape()
    mesh(s)
    w = StlAPI_Writer(); w.ASCIIMode = False
    if not w.Write(s, out + '.part'): sys.exit('the mesh could not be written')
    os.replace(out + '.part', out)
)";

std::string cache_base(const std::string& path) {
  return util::home() + "/.cache/ccdesk/models/" + std::to_string(std::hash<std::string>{}(path));
}

void convert(App& app, Model& m, bool glb) {
  std::string py = cad_python(), path = m.path, out = cache_base(path) + (glb ? ".glb" : ".stl");
  if (py.empty()) {
    m.error = "STEP preview needs Python with build123d: pip install build123d";
    return;
  }
  m.converting = true, m.since = util::now();
  util::mkdirs(util::dirname(out));
  std::vector<std::string> cmd = {py, "-c", kToMesh, path, out};
  if (!plat::win) cmd.insert(cmd.begin(), {"/bin/sh", "-c", "ulimit -v 24000000; exec nice \"$@\"", "sh"});  // fail instead of filling the memory
  app.run_cmd(cmd, util::home(), [&app, path, out, glb](int code, const std::string&, const std::string& err) {
    Model& mm = g_models[path];
    mm.converting = false;
    if (code == 0) {
      parse(mm, out);
    } else if (glb) {
      util::write_file(cache_base(path) + ".noglb", "");
      convert(app, mm, false);
    } else {
      mm.error = "STEP conversion failed: " + util::ellipsize(util::trim(err), 200);
    }
  });
}

Model& model(App& app, const std::string& path) {
  Model& m = g_models[path];
  m.path = path;
  if (m.job.valid() && m.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) upload(m, m.job.get());
  double mt = util::mtime(path);
  if (mt != m.mtime && !m.converting && !m.job.valid()) {
    m.mtime = mt;
    m.error.clear();
    if (mt == 0) {
      m.error = "The file isn't there";
    } else if (!is_step(path)) {
      parse(m, path);
    } else if (util::fsize(path) > kMeshMax) {
      m.error = "Too big to show here. \"Open with…\" opens it in another program.";
    } else {
      std::string base = cache_base(path);
      bool glb = !ends_any(path, {".brep"});
      if (glb && util::mtime(base + ".glb") > mt) parse(m, base + ".glb");
      else if ((!glb || util::mtime(base + ".noglb") > mt) && util::mtime(base + ".stl") > mt) parse(m, base + ".stl");
      else convert(app, m, glb);
    }
  }
  return m;
}

bool busy(const Model& m) { return m.converting || m.job.valid(); }

void load_paint(App& app, Model& m) {
  if (m.paint_loaded || !m.d) return;
  m.paint_loaded = true;
  json j = app.store.cfg.contains("model_colors") && app.store.cfg["model_colors"].is_object()
               ? app.store.cfg["model_colors"].value(m.path, json::object()) : json::object();
  if (!j.is_object()) j = json::object();
  m.paint_on = j.contains("on") && j["on"].is_boolean() && j["on"].get<bool>();
  for (int k = 0; k < 3; k++) {
    ImU32 c = IM_COL32(150, 160, 180, 255);
    for (auto& p : m.d->parts)
      if (p.paint == kPaints[k]) {
        c = ImGui::ColorConvertFloat4ToU32(ImVec4(p.color[0], p.color[1], p.color[2], 1));
        break;
      }
    m.paint[k] = j.contains(kPaints[k]) && j[kPaints[k]].is_number_unsigned() ? rgb(j[kPaints[k]].get<unsigned>()) : c;
  }
}

void save_paint(App& app, Model& m) {
  if (!app.store.cfg.contains("model_colors") || !app.store.cfg["model_colors"].is_object()) app.store.cfg["model_colors"] = json::object();
  app.store.cfg["model_colors"][m.path] = {{"on", m.paint_on}, {"main", hex(m.paint[0])}, {"accent", hex(m.paint[1])}, {"metal", hex(m.paint[2])}};
  app.store.save();
}

void part_color(const Model& m, const mesh::Part& p, const float* own, float* out) {
  memcpy(out, own, 4 * sizeof(float));
  if (!m.paint_on) return;
  for (int k = 0; k < 3; k++)
    if (p.paint == kPaints[k]) {
      ImVec4 c = v4(m.paint[k]);
      out[0] = c.x, out[1] = c.y, out[2] = c.z;
    }
}

bool visible(const Model& m, int i) { return !m.hidden.count(m.keys[i]) && (m.bought || m.d->parts[i].printed != 0); }

void mul(const float* a, const float* b, float* o) {  // column-major 4x4
  for (int c = 0; c < 4; c++)
    for (int r = 0; r < 4; r++) {
      float s = 0;
      for (int k = 0; k < 4; k++) s += a[k * 4 + r] * b[c * 4 + k];
      o[c * 4 + r] = s;
    }
}

struct Scene {
  float mvp[16], nm[9], cut[4] = {0, 0, 0, 1e30f};
  std::vector<std::array<float, 3>> off;
};

Scene scene(Model& m, int w, int h) {
  Scene s;
  const mesh::Model& d = *m.d;
  float mid[3], mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
  for (int k = 0; k < 3; k++) mid[k] = (d.mn[k] + d.mx[k]) / 2;
  for (auto& p : d.parts) {
    std::array<float, 3> o{};
    for (int k = 0; k < 3; k++) {
      o[k] = ((p.mn[k] + p.mx[k]) / 2 - mid[k]) * m.explode;
      mn[k] = std::min(mn[k], p.mn[k] + o[k]), mx[k] = std::max(mx[k], p.mx[k] + o[k]);
    }
    s.off.push_back(o);
  }
  if (m.cut) {
    int a = m.cut - 1;
    float at = mn[a] + m.cutpos * (mx[a] - mn[a]), sign = m.flip ? -1.0f : 1.0f;
    s.cut[a] = sign, s.cut[3] = sign * at;
  }
  // Z up -> Y up, then turn about Y (yaw) and tip about X (pitch)
  auto rotation = [](float yaw, float pitch, float* out) {
    float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    float R[16] = {cy, sy * sp, -sy * cp, 0, 0, cp, sp, 0, sy, -cy * sp, cy * cp, 0, 0, 0, 0, 1};
    float Z[16] = {1, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1};
    mul(R, Z, out);
  };
  float aspect = (float)w / h, ty = std::tan(kHalfFov), tx = ty * aspect;
  float F[16], dist = 1, radius = 1;
  rotation(m.fit_yaw, m.fit_pitch, F);
  auto corner = [&](const float* lo, const float* hi) {
    for (int c = 0; c < 8; c++) {
      float p[3] = {(c & 1 ? hi[0] : lo[0]) - mid[0], (c & 2 ? hi[1] : lo[1]) - mid[1], (c & 4 ? hi[2] : lo[2]) - mid[2]};
      float x = F[0] * p[0] + F[4] * p[1] + F[8] * p[2], y = F[1] * p[0] + F[5] * p[1] + F[9] * p[2],
            z = F[2] * p[0] + F[6] * p[1] + F[10] * p[2];
      dist = std::max({dist, z + std::fabs(x) / tx, z + std::fabs(y) / ty});
      radius = std::max(radius, std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]));
    }
  };
  corner(mn, mx);
  m.dist = dist = dist * 1.06f / m.zoom;
  float far_ = dist + radius * 4 + std::fabs(m.pan[0]) + std::fabs(m.pan[1]) + std::fabs(m.pan[2]);
  float nearp = std::max(dist - radius * 3, dist * 0.02f), f = 1 / ty;
  float R[16], T[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -mid[0] - m.pan[0], -mid[1] - m.pan[1], -mid[2] - m.pan[2], 1};
  float V[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, -dist, 1};
  float P[16] = {f / aspect, 0, 0, 0, 0, f, 0, 0, 0, 0, (far_ + nearp) / (nearp - far_), -1, 0, 0, 2 * far_ * nearp / (nearp - far_), 0};
  float RT[16], VR[16];
  rotation(m.yaw, m.pitch, R);
  mul(R, T, RT);
  mul(V, RT, VR);
  mul(P, VR, s.mvp);
  float N[9] = {R[0], R[1], R[2], R[4], R[5], R[6], R[8], R[9], R[10]};
  memcpy(s.nm, N, sizeof N);
  return s;
}

void attach(GLuint& fbo, GLuint& tex, GLuint& depth, int w, int h, bool own_depth) {
  if (!fbo) {
    glGenFramebuffers(1, &fbo);
    glGenTextures(1, &tex);
    if (own_depth) glGenRenderbuffers(1, &depth);
  }
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  if (own_depth) {
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
  }
}

void ensure_target(Target& t, int w, int h) {
  if (t.fbo && t.w == w && t.h == h) return;
  t.w = w, t.h = h, t.key.clear();
  GLint most = 0;
  glGetIntegerv(GL_MAX_SAMPLES, &most);
  int n = std::min(4, (int)most);
  if (n > 1) {
    if (!t.ms) glGenFramebuffers(1, &t.ms), glGenRenderbuffers(1, &t.ms_color), glGenRenderbuffers(1, &t.depth);
    glBindFramebuffer(GL_FRAMEBUFFER, t.ms);
    glBindRenderbuffer(GL_RENDERBUFFER, t.ms_color);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, n, GL_RGBA8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t.ms_color);
    glBindRenderbuffer(GL_RENDERBUFFER, t.depth);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, n, GL_DEPTH_COMPONENT24, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      glDeleteFramebuffers(1, &t.ms), glDeleteRenderbuffers(1, &t.ms_color), glDeleteRenderbuffers(1, &t.depth);
      t.ms = t.ms_color = t.depth = 0;
    }
  }
  attach(t.fbo, t.tex, t.depth, w, h, !t.ms);
}

struct GlState {
  GLint fbo, vp[4];
  GlState() {
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    glGetIntegerv(GL_VIEWPORT, vp);
  }
  ~GlState() {
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fbo);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
  }
};

void begin_draw(Model& m, const Scene& s, int w, int h, ImU32 clear) {
  glViewport(0, 0, w, h);
  ImVec4 c = v4(clear);
  glClearColor(c.x, c.y, c.z, 1);
  glDepthMask(GL_TRUE);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_BLEND);
  glUseProgram(g_prog);
  glUniformMatrix4fv(U.mvp, 1, GL_FALSE, s.mvp);
  glUniformMatrix3fv(U.nm, 1, GL_FALSE, s.nm);
  glUniform4fv(U.cut, 1, s.cut);
  glBindVertexArray(m.vao);
}

void draw_piece(const Scene& s, const mesh::Piece& pc, const float* color) {
  glUniform3fv(U.off, 1, s.off[pc.part].data());
  glUniform4fv(U.color, 1, color);
  glDrawElements(GL_TRIANGLES, (GLsizei)pc.count, GL_UNSIGNED_INT, (void*)((size_t)pc.first * sizeof(uint32_t)));
}

int selected(const Model& m) {
  for (size_t i = 0; i < m.keys.size(); i++)
    if (m.keys[i] == m.sel) return (int)i;
  return -1;
}

void render(Model& m, Target& t, int w, int h) {
  ensure_prog();
  GlState keep;
  ensure_target(t, w, h);
  int sel = selected(m);
  std::string key;
  auto add = [&](const auto& v) { key.append((const char*)&v, sizeof v); };
  for (float v : {m.yaw, m.pitch, m.fit_yaw, m.fit_pitch, m.zoom, m.pan[0], m.pan[1], m.pan[2], m.explode, m.cutpos}) add(v);
  for (int v : {m.gen, m.cut, (int)m.flip, (int)m.see, (int)m.bought, (int)m.paint_on, sel}) add(v);
  for (ImU32 v : {code_bg, text, accent, m.paint[0], m.paint[1], m.paint[2]}) add(v);
  for (auto& s : m.hidden) key += s + '\n';
  if (key == t.key) return;
  t.key = key;
  Scene s = scene(m, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, t.ms ? t.ms : t.fbo);
  begin_draw(m, s, w, h, code_bg);
  ImVec4 ac = v4(accent), bk = v4(code_bg);
  glUniform1i(U.mode, 0);
  for (int pass = 0; pass < 2; pass++) {
    if (pass) {
      glEnable(GL_BLEND);
      glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
      glDepthMask(GL_FALSE);
    }
    for (auto& pc : m.d->pieces) {
      if (!visible(m, pc.part)) continue;
      float c[4];
      part_color(m, m.d->parts[pc.part], pc.color, c);
      bool is_sel = pc.part == sel;
      if (m.see && !is_sel) c[3] = std::min(c[3], 0.15f);
      if ((c[3] < 0.999f) != (pass == 1)) continue;
      if (sel >= 0) {
        ImVec4 to = is_sel ? ac : bk;
        float k = is_sel ? 0.65f : m.see ? 0 : 0.3f;
        c[0] += (to.x - c[0]) * k, c[1] += (to.y - c[1]) * k, c[2] += (to.z - c[2]) * k;
      }
      draw_piece(s, pc, c);
    }
  }
  if (t.ms) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t.ms);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.fbo);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  }
  remote::tex_new(t.tex, w, h);
}

// every part is drawn in the colour of its number; -1: none
int pick(Model& m, int w, int h, int x, int y) {
  if (x < 0 || y < 0 || x >= w || y >= h) return -1;
  ensure_prog();
  GlState keep;
  static GLuint fbo = 0, tex = 0, depth = 0;
  attach(fbo, tex, depth, w, h, true);
  Scene s = scene(m, w, h);
  begin_draw(m, s, w, h, IM_COL32(0, 0, 0, 255));
  glUniform1i(U.mode, 1);
  for (auto& pc : m.d->pieces) {
    if (!visible(m, pc.part)) continue;
    int id = pc.part + 1;
    float c[4] = {(id & 255) / 255.0f, ((id >> 8) & 255) / 255.0f, ((id >> 16) & 255) / 255.0f, 1};
    draw_piece(s, pc, c);
  }
  unsigned char px[4] = {0, 0, 0, 0};
  glReadPixels(x, h - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
  int id = px[0] | px[1] << 8 | px[2] << 16;
  return id > 0 && id <= (int)m.d->parts.size() ? id - 1 : -1;
}

void look(Model& m, float yaw, float pitch) {
  m.yaw = m.fit_yaw = yaw, m.pitch = m.fit_pitch = pitch, m.zoom = 1;
  m.pan[0] = m.pan[1] = m.pan[2] = 0;
}

void reset_view(Model& m) {
  bool one = ends_any(m.path, {".stl", ".step", ".stp", ".brep"});
  look(m, one ? 0.7f : -2.356f, one ? 0.45f : 0.5f);
}

void view3d(App& app, Model& m, float w, float h, int slot) {
  ImVec2 p0 = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##model", ImVec2(w, h), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
  auto* dl = ImGui::GetWindowDrawList();
  ImGuiIO& io = ImGui::GetIO();
  float ts = text_size();
  int iw = std::max(16, (int)w), ih = std::max(16, (int)h);
  if (m.d && m.vao) {
    load_paint(app, m);
    ImVec2 d = io.MouseDelta;
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) {
      m.yaw += d.x * 0.01f;
      m.pitch = std::clamp(m.pitch + d.y * 0.01f, -1.5708f, 1.5708f);
    } else if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(1) || ImGui::IsMouseDragging(2))) {
      float u = 2 * m.dist * std::tan(kHalfFov) / ih, cy = std::cos(m.yaw), sy = std::sin(m.yaw), cp = std::cos(m.pitch), sp = std::sin(m.pitch);
      float right[3] = {cy, -sy, 0}, up[3] = {sy * sp, cy * sp, cp};
      for (int k = 0; k < 3; k++) m.pan[k] += (up[k] * d.y - right[k] * d.x) * u;
    }
    if (ImGui::IsItemHovered()) {
      ui::raw_wheel();
      if (io.MouseWheel != 0) m.zoom = std::clamp(m.zoom * (io.MouseWheel > 0 ? 1.15f : 1 / 1.15f), 0.2f, 40.f);
      int x = (int)(io.MousePos.x - p0.x), y = (int)(io.MousePos.y - p0.y);
      if (ImGui::IsMouseDoubleClicked(0)) {
        if (int i = pick(m, iw, ih, x, y); i >= 0) {
          const mesh::Part& p = m.d->parts[i];
          for (int k = 0; k < 3; k++)
            m.pan[k] = ((p.mn[k] + p.mx[k]) / 2 - (m.d->mn[k] + m.d->mx[k]) / 2) * (1 + m.explode);
          m.sel = m.keys[i], m.scroll_to_sel = true;
        } else {
          reset_view(m);
        }
      } else if (ImGui::IsMouseReleased(0) && ImGui::IsItemDeactivated() && io.MouseDragMaxDistanceSqr[0] < 16 && io.MouseClickedLastCount[0] < 2) {
        int i = pick(m, iw, ih, x, y);
        m.sel = i >= 0 ? m.keys[i] : "", m.scroll_to_sel = true;
      }
    }
    Target& t = m.target[slot];
    render(m, t, iw, ih);
    dl->AddImageRounded((ImTextureID)(intptr_t)t.tex, p0, ImVec2(p0.x + w, p0.y + h), ImVec2(0, 1), ImVec2(1, 0), IM_COL32_WHITE, S(8));
    if (!m.error.empty()) ui::dtext(dl, ImVec2(p0.x + S(10), p0.y + ts), m.error.c_str(), F.ui, ts * 0.8f, bad, w - S(20));
    else if (busy(m)) ui::dtext(dl, ImVec2(p0.x + S(10), p0.y + ts), "Reading the new version…", F.ui, ts * 0.8f, dim, w - S(20));
  } else {
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), code_bg, S(8));
    std::string msg = m.error.empty() ? "Loading…" : m.error;
    if (m.converting) {
      int64_t mb = util::fsize(m.path) / 1000000;
      msg = "Reading the STEP file… " + std::to_string((int)(util::now() - m.since)) + " s";
      if (mb >= 10) msg += "\nIt has " + std::to_string(mb) + " MB, so this can take a minute or two. Next time it opens at once.";
    }
    dl->AddText(F.ui, ts * 0.85f, ImVec2(p0.x + S(12), p0.y + S(12)), busy(m) || m.error.empty() ? dim : bad, msg.c_str(), nullptr, w - S(24));
  }
}

void save_picture(App& app, Model& m) {
  Target& t = m.target[0];
  if (!m.d || !t.fbo) return;
  std::vector<unsigned char> px((size_t)t.w * t.h * 4), flip(px.size());
  {
    GlState keep;
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glReadPixels(0, 0, t.w, t.h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  }
  size_t row = (size_t)t.w * 4;
  for (int y = 0; y < t.h; y++) memcpy(&flip[(size_t)y * row], &px[(size_t)(t.h - 1 - y) * row], row);
  std::string png;
  stbi_write_png_to_func([](void* u, void* d, int n) { ((std::string*)u)->append((const char*)d, (size_t)n); }, &png, t.w, t.h, 4, flip.data(), (int)row);
  std::string dir = util::home() + "/Pictures/ccdesk", name = util::basename(m.path);
  util::mkdirs(dir);
  std::string out = dir + "/" + name.substr(0, name.rfind('.')) + "-" + util::fmt_date(util::now(), "%Y%m%d-%H%M%S") + ".png";
  if (util::write_file(out, png)) app.toast("Picture saved: " + util::tilde(out), ok);
  else app.toast("Couldn't save " + util::tilde(out), bad);
}

void ask_about(App& app, const std::string& path) {
  Session* s = app.cur();
  if (!s) return;
  std::string q = "Look at the CAD model " + path + " (inspect, measure and render it with the build123d tools) and tell me "
                  "about any problems: fit, wall thickness, printability, interference.";
  Composer& c = app.composers[s];
  if (c.text.find(q) == std::string::npos) c.text += (util::trim(c.text).empty() ? "" : "\n") + q;
  c.focus = true, app.view = View::Chat;
}

struct Entry {
  std::string file, name, about, update;
  std::vector<std::string> sources;
  int from = 0;
};

std::string in_project(const std::string& dir, const std::string& p) {
  if (p.empty()) return "";
  std::string e = util::expand(p);
  return plat::is_abs(e) || dir.empty() ? e : dir + "/" + e;
}

const std::vector<Entry>& pinned(const std::string& project, std::string& error) {
  static std::string at, err;
  static double mt = -1;
  static std::vector<Entry> v;
  std::string f = project + "/.ccdesk/models.json";
  double now_mt = project.empty() ? 0 : util::mtime(f);
  if (f != at || now_mt != mt) {
    at = f, mt = now_mt, v.clear(), err.clear();
    if (mt > 0) {
      try {
        auto j = util::read_json(f);
        if (!j) err = ".ccdesk/models.json isn't readable JSON";
        else
          for (auto& m : j->at("models")) {
            Entry e;
            e.file = in_project(project, m.at("file").get<std::string>());
            e.name = m.value("name", util::basename(e.file));
            e.about = m.value("about", std::string());
            e.update = m.value("update", std::string());
            if (m.contains("sources"))
              for (auto& s : m.at("sources")) e.sources.push_back(in_project(project, s.get<std::string>()));
            v.push_back(std::move(e));
          }
      } catch (const std::exception&) {
        err = ".ccdesk/models.json needs {\"models\": [{\"name\", \"file\", …}]}";
      }
    }
  }
  error = err;
  return v;
}

bool wild(const char* pat, const char* s) {
  if (!*pat) return !*s;
  if (*pat == '*') return wild(pat + 1, s) || (*s && wild(pat, s + 1));
  return *s && (*pat == '?' || *pat == *s) && wild(pat + 1, s + 1);
}

bool newer_sources(const Entry& e) {
  static std::map<std::string, std::pair<double, bool>> cache;
  auto& [at, result] = cache[e.file];
  if (util::now() - at < 2) return result;
  at = util::now(), result = false;
  double made = util::mtime(e.file);
  if (made <= 0) return false;
  for (auto& s : e.sources) {
    std::string last = util::basename(s), dir = util::dirname(s);
    if (last.find_first_of("*?") == std::string::npos) result |= util::mtime(s) > made;
    else
      for (auto& f : util::list_dir(dir))
        if (wild(last.c_str(), f.c_str())) result |= util::mtime(dir + "/" + f) > made;
  }
  return result;
}

struct Update {
  Job* job = nullptr;
  double since = 0;
  bool running = false;
  std::string error;
};
std::map<std::string, Update> g_updates;

std::string last_line(const std::string& out) {
  std::string t = util::trim(out);
  size_t at = t.rfind('\n');
  return util::ellipsize(at == std::string::npos ? t : t.substr(at + 1), 300);
}

void start_update(App& app, const Entry& e, const std::string& project) {
  Update& u = g_updates[e.file];
  if (u.running) return;
  u = {nullptr, util::now(), true, ""};
  std::vector<std::string> cmd = plat::win ? std::vector<std::string>{"cmd", "/c", e.update + " 2>&1"}
                                           : std::vector<std::string>{"/bin/sh", "-c", "exec nice /bin/sh -c \"$1\" 2>&1", "sh", e.update};
  size_t before = app.jobs.size();
  std::string file = e.file;
  app.run_cmd(cmd, project, [&app, file](int code, const std::string& out, const std::string& err) {
    Update& v = g_updates[file];
    v.running = false, v.job = nullptr;
    if (code != 0) {
      v.error = "Update failed (exit " + std::to_string(code) + "): " + last_line(out.empty() ? err : out);
      app.toast("The model update failed", bad);
    } else {
      app.toast("Model updated", ok);
    }
  });
  if (app.jobs.size() > before) u.job = app.jobs.back().get();
}

std::vector<std::string> walk_models(const std::string& cwd) {
  std::vector<std::pair<double, std::string>> found;
  std::error_code ec;
  int seen = 0;
  for (auto it = fs::recursive_directory_iterator(cwd, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::recursive_directory_iterator() && ++seen < 60000; it.increment(ec)) {
    std::string name = it->path().filename().string();
    if (it->is_directory(ec)) {
      if (it.depth() >= 4 || name.empty() || name[0] == '.' || name == "node_modules" || name == "build" || name == "venv" || name == "__pycache__")
        it.disable_recursion_pending();
      continue;
    }
    if (ends_any(name, {".glb", ".gltf", ".step", ".stp", ".stl", ".brep"}))
      found.push_back({util::mtime(it->path().generic_string()), it->path().generic_string()});
  }
  std::sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first > b.first; });
  std::vector<std::string> out;
  for (size_t i = 0; i < found.size() && i < 40; i++) out.push_back(found[i].second);
  return out;
}

void next_to(float w) {
  if (ImGui::GetItemRectMax().x + S(6) + w < ImGui::GetCurrentWindow()->WorkRect.Max.x + 1) ImGui::SameLine(0, S(6));
}
void next_button(const char* label) { next_to(ui::text_w(label) + ImGui::GetStyle().FramePadding.x * 2); }

void wrapped(const std::string& s, ImFont* f, float size, ImU32 col) {
  ImGui::PushFont(f, size);
  ImGui::PushStyleColor(ImGuiCol_Text, col);
  ImGui::PushTextWrapPos(0);
  ImGui::TextUnformatted(s.c_str());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

bool tree_row(const char* label, const char* count, int eye, bool sel, bool group, bool folded, ImU32 dot, bool& eye_clicked, bool* only) {
  float ts = text_size(), h = ts * 1.75f, w = ImGui::GetContentRegionAvail().x, bw = ts * 1.6f;
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  float cy = p.y + h / 2;
  ImGui::SetNextItemAllowOverlap();
  bool click = ImGui::InvisibleButton("row", ImVec2(w, h));
  bool hov = ImGui::IsMouseHoveringRect(p, ImVec2(p.x + w, p.y + h)) && ImGui::IsWindowHovered();
  if (sel || hov) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), sel ? accent_soft : hover, S(6));
  float x = p.x + S(6);
  if (group) {
    ui::dtext(dl, ImVec2(x, cy), folded ? IC_CHEV_RIGHT : IC_CHEV_DOWN, F.ui, ts * 0.75f, dim);
    x += ts;
  } else {
    x += ts;
    dl->AddCircleFilled(ImVec2(x, cy), ts * 0.26f, eye ? dot : alpha(dot, 0.3f));
    dl->AddCircle(ImVec2(x, cy), ts * 0.26f, alpha(text, 0.3f));
    x += ts * 0.7f;
  }
  float right = p.x + w - bw - (only ? bw : 0);
  float cw = count ? ui::text_w(count, F.ui, ts * 0.76f) + S(8) : 0;
  ImFont* f = group ? F.semi : F.ui;
  ui::dtext(dl, ImVec2(x, cy), label, f, ts * 0.85f, eye ? text : faint, right - x - cw - S(4));
  if (count) ui::dtext(dl, ImVec2(right - cw, cy), count, F.ui, ts * 0.76f, faint);
  auto button = [&](const char* id, float at, const char* icon, ImU32 col, const char* tip) {
    ImGui::SetCursorScreenPos(ImVec2(at, p.y));
    bool b = ImGui::InvisibleButton(id, ImVec2(bw, h));
    bool bh = ImGui::IsItemHovered();
    if (bh) ui::tooltip(tip), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float iw = ui::text_w(icon, F.ui, ts * 0.8f);
    ui::dtext(dl, ImVec2(at + (bw - iw) / 2, cy), icon, F.ui, ts * 0.8f, bh ? text : col);
    return b;
  };
  if (only) *only = button("only", p.x + w - bw * 2, IC_TARGET, hov ? dim : alpha(faint, 0.5f), "Show only this group");
  eye_clicked = button("eye", p.x + w - bw, eye ? IC_EYE : IC_EYE_SLASH, eye == 1 ? (hov ? dim : alpha(faint, 0.7f)) : eye ? warn : faint, eye ? "Hide" : "Show");
  ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
  ImGui::Dummy(ImVec2(0, 0));
  return click;
}

void parts_tree(Model& m, float height) {
  const mesh::Model& d = *m.d;
  float ts = text_size();
  int off = 0;
  for (size_t i = 0; i < d.parts.size(); i++) off += !visible(m, (int)i);
  ui::search_box("modelq", "Search parts", &m.query);
  std::string head = std::to_string(d.parts.size()) + (d.parts.size() == 1 ? " part" : " parts") + (off ? " · " + std::to_string(off) + " hidden" : "");
  ImGui::AlignTextToFramePadding();
  ui::text(head.c_str(), F.medium, ts * 0.82f, dim);
  next_button("Show all");
  if (ui::ghost_button("Show all")) m.hidden.clear(), m.bought = true;
  int sel = selected(m);
  if (sel >= 0) {
    next_button("Only this");
    if (ui::ghost_button("Only this")) {
      m.hidden.clear();
      for (size_t i = 0; i < m.keys.size(); i++)
        if ((int)i != sel) m.hidden.insert(m.keys[i]);
    }
  }
  std::vector<std::string> groups;
  std::map<std::string, std::vector<int>> in;
  for (size_t i = 0; i < d.parts.size(); i++) {
    auto& v = in[d.parts[i].group];
    if (v.empty()) groups.push_back(d.parts[i].group);
    v.push_back((int)i);
  }
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##tree", ImVec2(0, height), ImGuiChildFlags_None);
  ui::vscroll_only();
  if (m.scroll_to_sel && sel >= 0) m.folded.erase(d.parts[sel].group);
  int gi = 0;
  for (auto& g : groups) {
    ImGui::PushID(gi++);
    std::vector<int> shown;
    for (int i : in[g])
      if (m.query.empty() || util::icontains(d.parts[i].name, m.query) || util::icontains(g, m.query)) shown.push_back(i);
    if (shown.empty()) {
      ImGui::PopID();
      continue;
    }
    int on = 0;
    for (int i : in[g]) on += visible(m, i);
    bool folded = m.query.empty() && m.folded.count(g), eye = false, only = false;
    std::string count = std::to_string(in[g].size());
    if (tree_row(g.c_str(), count.c_str(), on == (int)in[g].size() ? 1 : on ? 2 : 0, false, true, folded, 0, eye, &only)) {
      if (folded) m.folded.erase(g);
      else m.folded.insert(g);
    }
    if (eye)
      for (int i : in[g]) {
        if (on) m.hidden.insert(m.keys[i]);
        else m.hidden.erase(m.keys[i]);
      }
    if (only) {
      m.hidden.clear();
      for (size_t i = 0; i < d.parts.size(); i++)
        if (d.parts[i].group != g) m.hidden.insert(m.keys[i]);
    }
    if (!folded)
      for (int i : shown) {
        ImGui::PushID(i);
        if (m.scroll_to_sel && i == sel) ImGui::SetScrollHereY(0.4f), m.scroll_to_sel = false;
        if (!ImGui::IsRectVisible(ImVec2(1, ts * 1.75f))) {
          ImGui::Dummy(ImVec2(1, ts * 1.75f));
          ImGui::PopID();
          continue;
        }
        float c[4];
        part_color(m, d.parts[i], d.parts[i].color, c);
        bool vis = visible(m, i), e = false;
        if (tree_row(d.parts[i].name.c_str(), nullptr, vis ? 1 : 0, i == sel, false, false,
                     ImGui::ColorConvertFloat4ToU32(ImVec4(c[0], c[1], c[2], 1)), e, nullptr))
          m.sel = i == sel ? "" : m.keys[i];
        if (e) {
          if (vis) m.hidden.insert(m.keys[i]);
          else m.hidden.erase(m.keys[i]), m.bought |= d.parts[i].printed == 0;
        }
        ImGui::PopID();
      }
    ImGui::PopID();
  }
  if (sel < 0) m.scroll_to_sel = false;
  ImGui::EndChild();
  ImGui::PopStyleVar();
}

void selected_card(Model& m, int i) {
  const mesh::Part& p = m.d->parts[i];
  float ts = text_size();
  ui::box_begin("##sel", ImGui::GetContentRegionAvail().x);
  float c[4];
  part_color(m, p, p.color, c);
  ImVec2 q = ImGui::GetCursorScreenPos();
  float sw = ts * 0.9f;
  ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(q.x, q.y + ts * 0.1f), ImVec2(q.x + sw, q.y + ts * 0.1f + sw),
                                            ImGui::ColorConvertFloat4ToU32(ImVec4(c[0], c[1], c[2], 1)), S(3));
  ImGui::GetWindowDrawList()->AddRect(ImVec2(q.x, q.y + ts * 0.1f), ImVec2(q.x + sw, q.y + ts * 0.1f + sw), alpha(text, 0.3f), S(3));
  ImGui::Indent(sw + S(8));
  wrapped(p.name, F.semi, ts * 0.95f, text);
  ImGui::Unindent(sw + S(8));
  std::string line = p.group;
  if (p.printed >= 0) line += p.printed ? " · printed" : " · bought";
  if (p.qty > 0) line += " · quantity " + std::to_string(p.qty);
  wrapped(line, F.ui, ts * 0.82f, dim);
  char buf[120];
  snprintf(buf, sizeof buf, "%.1f × %.1f × %.1f mm", p.size[0], p.size[1], p.size[2]);
  wrapped(buf, F.ui, ts * 0.82f, dim);
  if (p.closed) {
    snprintf(buf, sizeof buf, "volume %.1f cm³", p.vol / 1000.0);
    wrapped(buf, F.ui, ts * 0.82f, dim);
  }
  if (!p.note.empty()) {
    std::string note = p.note;
    ImGui::PushFont(F.ui, ts * 0.85f);
    float w = ImGui::GetContentRegionAvail().x;
    float nh = ImGui::CalcTextSize(note.c_str(), nullptr, false, w - ImGui::GetStyle().ScrollbarSize).y + S(6);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, S(2)));
    ImGui::InputTextMultiline("##note", &note, ImVec2(w, nh), ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_NoHorizontalScroll);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }
  ui::box_end();
}

void view_options(Model& m) {
  const mesh::Model& d = *m.d;
  float ts = text_size();
  ui::heading("View", ui::tint(5), IC_SLIDERS);
  ui::check("See-through", &m.see);
  bool printed = false;
  for (auto& p : d.parts) printed |= p.printed == 1;
  if (printed) {
    next_to(ui::text_w("Bought parts", F.ui, ts * 0.92f) + ts * 2.6f);
    ui::check("Bought parts", &m.bought);
  }
  float lw = ui::text_w("Explode  ", F.ui, ts * 0.85f);
  if (d.parts.size() > 1) {
    ImGui::AlignTextToFramePadding();
    ui::text("Explode", F.ui, ts * 0.85f, dim);
    ImGui::SameLine(lw);
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##explode", &m.explode, 0, 1, "%.2f");
  }
  ImGui::AlignTextToFramePadding();
  ui::text("Cut", F.ui, ts * 0.85f, dim);
  ImGui::SameLine(lw);
  const char* axes[] = {"Off", "X", "Y", "Z"};
  ui::segmented("cut", &m.cut, axes, 4, ImGui::GetContentRegionAvail().x);
  if (m.cut) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + lw);
    ImGui::SetNextItemWidth(-ui::text_w("Flip", F.ui, ts * 0.92f) - ts * 3.2f);
    ImGui::SliderFloat("##cutpos", &m.cutpos, 0, 1, "");
    ImGui::SameLine();
    ui::check("Flip", &m.flip);
  }
}

void team_colours(App& app, Model& m) {
  bool any = false;
  for (auto& p : m.d->parts) any |= p.paint == "main" || p.paint == "accent" || p.paint == "metal";
  if (!any) return;
  ui::heading("Team colours", ui::tint(2), IC_PALETTE);
  if (ui::check("Use my colours", &m.paint_on)) save_paint(app, m);
  const char* names[] = {"Main", "Accent", "Chassis metal"};
  for (int k = 0; k < 3; k++) {
    ImVec4 c = v4(m.paint[k]);
    ImGui::PushID(k);
    if (ImGui::ColorEdit3(names[k], &c.x, ImGuiColorEditFlags_NoInputs)) m.paint[k] = ImGui::ColorConvertFloat4ToU32(c), m.paint_on = true;
    if (ImGui::IsItemDeactivatedAfterEdit()) save_paint(app, m);
    ImGui::PopID();
  }
}

}  // namespace

bool App::is_model_file(const std::string& p) { return ends_any(p, {".glb", ".gltf", ".stl", ".step", ".stp", ".brep"}); }

void App::open_model(const std::string& path) { g_open = path, g_open_by.clear(); }

void App::open_model_page(const std::string& path) {
  g_page_pick = path;
  view = View::Models;
}

std::vector<std::string> App::project_models(const std::string& cwd) {
  struct C {
    double at = -100;
    std::vector<std::string> files;
    std::future<std::vector<std::string>> job;
  };
  static std::map<std::string, C> cache;
  if (cwd.empty() || cwd == util::home() || cwd == "/") return {};
  auto& c = cache[cwd];
  if (c.job.valid() && c.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) c.files = c.job.get();
  if (!c.job.valid() && util::now() - c.at > 30) {
    c.at = util::now();
    c.job = std::async(std::launch::async, [cwd] {
      auto r = walk_models(cwd);
      wake_ui();
      return r;
    });
  }
  return c.files;
}

void App::draw_model(const std::string& path, float w, float h) {
  float ts = text_size();
  Model& m = model(*this, path);
  ImVec2 p0 = ImGui::GetCursorScreenPos();
  view3d(*this, m, w, h, 1);
  if (!m.d) return;
  auto* dl = ImGui::GetWindowDrawList();
  float size[3];
  for (int k = 0; k < 3; k++) size[k] = m.d->mx[k] - m.d->mn[k];
  char info[200];
  snprintf(info, sizeof info, "%s triangles  ·  %.1f × %.1f × %.1f  ·  %.1f cm³", util::fmt_tokens((double)m.tris).c_str(), size[0],
           size[1], size[2], m.d->vol / 1000.0);
  ui::dtext(dl, ImVec2(p0.x + S(8), p0.y + h - ts * 0.9f), info, F.ui, ts * 0.75f, faint, w - S(16));
  if (m.has_prev && (m.p_tris != m.tris || std::fabs(m.p_vol - m.d->vol) > 0.5 || m.p_size[0] != size[0] || m.p_size[1] != size[1] || m.p_size[2] != size[2])) {
    char ch[220];
    snprintf(ch, sizeof ch, "Changed since last version:  size %+.1f × %+.1f × %+.1f  ·  volume %+.2f cm³ (%+.1f%%)  ·  %+d triangles",
             size[0] - m.p_size[0], size[1] - m.p_size[1], size[2] - m.p_size[2], (m.d->vol - m.p_vol) / 1000.0,
             m.p_vol > 0 ? (m.d->vol - m.p_vol) / m.p_vol * 100.0 : 0.0, (int)m.tris - (int)m.p_tris);
    ui::dtext(dl, ImVec2(p0.x + S(8), p0.y + h - ts * 2.1f), ch, F.ui, ts * 0.75f, accent, w - S(16));
  }
}

void App::draw_model_window() {
  if (g_open.empty()) return;
  bool open = true;
  if (!g_open_by.empty() && (!cur() || cur()->id != g_open_by)) {
    if (!find(g_open_by)) g_open.clear();
    return;
  }
  ImVec2 vs = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowSize(ImVec2(vs.x * 0.6f, vs.y * 0.7f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  if (ImGui::Begin((std::string(IC_CUBE "  ") + util::basename(g_open) + "###model").c_str(), &open,
                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                       (g_open_by.empty() ? 0 : ImGuiWindowFlags_NoFocusOnAppearing))) {
    float ts = text_size();
    ui::text("Model", F.semi, ts * 0.9f);
    ui::info("Drag to turn it, right-drag to move it, scroll to zoom, double-click empty space to reset.");
    Session* s = cur();
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    next_button(IC_PENCIL "  Ask Claude about this model");
    if (s && s->alive && ui::ghost_button(IC_PENCIL "  Ask Claude about this model")) ask_about(*this, g_open);
    next_button(IC_CUBE "  Open the 3D page");
    bool page = ui::ghost_button(IC_CUBE "  Open the 3D page");
    next_button(IC_EXTERNAL "  Open with…");
    if (ui::ghost_button(IC_EXTERNAL "  Open with…")) util::open_url(g_open);
    ImGui::PopItemFlag();
    ImVec2 a = ImGui::GetContentRegionAvail();
    draw_model(g_open, a.x, a.y);
    if (page) open_model_page(g_open), open = false;
  }
  ImGui::End();
  if (!open) g_open.clear();
}

void App::draw_models(float W, float H) {
  float ts = text_size(), pad = S(16);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, S(12)));
  ImGui::BeginChild("##models", ImVec2(W, H), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  Session* s = cur();
  std::string proj = s ? s->cwd : project;

  std::string list_error;
  std::vector<Entry> list = pinned(proj, list_error);
  auto have = [&](const std::string& f) { return std::any_of(list.begin(), list.end(), [&](const Entry& e) { return e.file == f; }); };
  if (s)
    for (auto it = s->artifacts.rbegin(); it != s->artifacts.rend(); ++it)
      if (it->kind == "model" && !have(it->path) && util::exists(it->path)) list.push_back({it->path, util::basename(it->path), "", "", {}, 2});
  for (auto& f : project_models(proj))
    if (!have(f)) list.push_back({f, util::basename(f), "", "", {}, 1});

  static std::map<std::string, std::string> chosen;
  std::string& file = chosen[proj];
  if (!g_page_pick.empty()) file = g_page_pick, g_page_pick.clear();
  if (file.empty() && !list.empty()) file = list[0].file;
  if (!file.empty() && !have(file)) list.push_back({file, util::basename(file), "", "", {}, 1});
  if (file.empty()) {
    ui::empty(IC_CUBE, "No 3D models here yet",
              "GLB, STEP and STL files of this project show here. Ask Claude to export one, or list your main model in .ccdesk/models.json.", ui::tint(8));
    if (!list_error.empty()) wrapped(list_error, F.ui, ts * 0.85f, bad);
    ImGui::EndChild();
    return;
  }
  const Entry e = *std::find_if(list.begin(), list.end(), [&](const Entry& x) { return x.file == file; });
  Model& m = model(*this, file);
  if (m.d) load_paint(*this, m);
  bool stale = !e.sources.empty() && newer_sources(e);
  Update* up = g_updates.count(e.file) ? &g_updates[e.file] : nullptr;

  ImGui::SetNextItemWidth(std::min(S(270), ImGui::GetContentRegionAvail().x));
  if (ImGui::BeginCombo("##pick", e.name.c_str(), ImGuiComboFlags_HeightLargest)) {
    const char* from[] = {"Listed in this project", "Found in this project", "Made in this chat"};
    for (int g : {0, 2, 1}) {
      bool first = true;
      for (size_t i = 0; i < list.size(); i++) {
        if (list[i].from != g) continue;
        if (first) ui::text(from[g], F.semi, ts * 0.78f, faint), first = false;
        ImGui::PushID((int)i);
        if (ImGui::Selectable(list[i].name.c_str(), list[i].file == file)) file = list[i].file;
        if (ImGui::IsItemHovered()) ui::tooltip((util::tilde(list[i].file) + (list[i].about.empty() ? "" : "\n" + list[i].about)).c_str());
        ImGui::PopID();
      }
    }
    ImGui::EndCombo();
  }
  if (ImGui::IsItemHovered()) ui::tooltip(util::tilde(file).c_str());
  struct Side {
    const char* name;
    float yaw, pitch;
  };
  const float pi = 3.14159265f;
  for (Side v : {Side{"Iso", -0.75f * pi, 0.5f}, {"Front", pi, 0}, {"Back", 0, 0}, {"Left", pi / 2, 0}, {"Right", -pi / 2, 0}, {"Top", 0, 1.5708f}}) {
    next_button(v.name);
    if (ui::ghost_button(v.name)) look(m, v.yaw, v.pitch);
  }
  next_button("Fit");
  if (ui::ghost_button("Fit")) look(m, m.yaw, m.pitch);

  const char *lu = IC_REFRESH "  Update", *la = IC_PENCIL "  Ask Claude", *lo = IC_EXTERNAL "  Open with…", *ls = IC_CAMERA "  Save picture";
  {
    float fp = ImGui::GetStyle().FramePadding.x * 2, sp = S(6), tw = 0;
    for (const char* l : {e.update.empty() ? nullptr : lu, s ? la : nullptr, lo, ls})
      if (l) tw += ui::text_w(l) + fp + sp;
    float right = ImGui::GetCurrentWindow()->WorkRect.Max.x;
    if (ImGui::GetItemRectMax().x + sp * 3 + tw < right) {
      ImGui::SameLine();
      ImGui::SetCursorScreenPos(ImVec2(right - tw + sp, ImGui::GetCursorScreenPos().y));
    }
  }
  if (!e.update.empty()) {
    bool running = up && up->running;
    if (ui::button(lu, ImVec2(0, 0), stale, !running)) start_update(*this, e, proj), up = &g_updates[e.file];
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ui::tooltip(("Runs, in " + util::tilde(proj) + ":\n" + e.update).c_str());
    next_button(s ? la : lo);
  }
  if (s) {
    if (ui::ghost_button(la)) ask_about(*this, file);
    next_button(lo);
  }
  if (ui::ghost_button(lo)) util::open_url(file);
  next_button(ls);
  if (ui::ghost_button(ls)) save_picture(*this, m);

  ImVec2 a = ImGui::GetContentRegionAvail();
  bool side = a.x >= S(720);
  float iw = side ? std::clamp(a.x * 0.3f, S(270), S(330)) : a.x;
  float vw = side ? a.x - iw - S(10) : a.x;
  float vh = side ? a.y : std::max(S(200), a.y * 0.55f);
  view3d(*this, m, std::max(S(100), vw), std::max(S(100), vh), 0);
  if (side) ImGui::SameLine(0, S(10));
  ImGui::BeginChild("##insp", ImVec2(iw, side ? a.y : std::max(S(120), a.y - vh - ImGui::GetStyle().ItemSpacing.y)), ImGuiChildFlags_None);
  ui::vscroll_only();
  std::string title = m.d && !m.d->title.empty() ? m.d->title : e.name;
  wrapped(title, F.semi, ts * 1.1f, text);
  if (m.d && !m.d->made.empty()) wrapped("Made " + m.d->made, F.ui, ts * 0.78f, faint);
  if (!e.about.empty()) wrapped(e.about, F.ui, ts * 0.84f, dim);
  if (m.d && !m.d->about.empty() && m.d->about != e.about) wrapped(m.d->about, F.ui, ts * 0.84f, dim);
  if (!list_error.empty()) wrapped(list_error, F.ui, ts * 0.82f, bad);
  if (up && up->running) {
    ui::spinner(ts * 0.4f, accent);
    ImGui::SameLine();
    ui::textf(F.medium, ts * 0.85f, text, "Updating… %d s", (int)(util::now() - up->since));
    if (up->job) wrapped(last_line(up->job->out), F.mono, ts * 0.72f, faint);
  } else {
    if (stale) wrapped(IC_WARN "  The CAD changed after this view was made", F.medium, ts * 0.85f, warn);
    if (up && !up->error.empty()) wrapped(up->error, F.ui, ts * 0.82f, bad);
  }
  if (m.d) {
    ImGui::Dummy(ImVec2(0, S(4)));
    if (m.d->parts.size() > 1) parts_tree(m, std::clamp(ImGui::GetWindowHeight() * 0.42f, S(150), S(440)));
    int sel = selected(m);
    if (sel >= 0) selected_card(m, sel);
    view_options(m);
    team_colours(*this, m);
    ImGui::Dummy(ImVec2(0, S(4)));
    char info[160];
    snprintf(info, sizeof info, "%s triangles · %.0f × %.0f × %.0f mm", util::fmt_tokens((double)m.tris).c_str(), m.d->mx[0] - m.d->mn[0],
             m.d->mx[1] - m.d->mn[1], m.d->mx[2] - m.d->mn[2]);
    wrapped(info, F.ui, ts * 0.76f, faint);
    wrapped("Drag to turn, right-drag to move, scroll to zoom. Click a part to read about it.", F.ui, ts * 0.76f, faint);
  }
  ImGui::EndChild();
  ImGui::EndChild();
}

void App::cad_autoview_pump() {
  if (!store.cfg.value("cad_autoview", true)) return;
  static std::map<std::string, size_t> seen;
  static const std::string tmp = plat::norm(plat::temp_dir()) + "/";
  Session* s = cur();
  if (!s || s->hist_) return;
  // skip the history of a session seen for the first time
  auto [it, fresh] = seen.try_emplace(s->id, s->tools.size());
  size_t& n = it->second;
  if (fresh) return;
  if (n > s->tools.size()) n = s->tools.size();
  while (n < s->tools.size()) {
    auto& t = s->tools[n];
    if (!t.has_result && s->busy) break;  // wait for it to finish (an interrupted tool never gets a result)
    n++;
    if (t.is_error) continue;
    std::string hay = t.input.dump() + "\n" + t.result.substr(0, 8000);
    std::string last;
    for (auto& p : util::path_tokens(hay, {".glb", ".gltf", ".stl", ".step", ".stp"}))
      if (plat::is_abs(p) && t.t_start > 0 && util::mtime(p) >= t.t_start - 1 && !plat::norm(p).starts_with(tmp) &&
          (!is_step(p) || util::fsize(p) < 20'000'000))
        last = p;
    if (!last.empty()) {
      if (!is_step(last) || g_open.empty()) g_open = last, g_open_by = s->id;
    }
  }
}
