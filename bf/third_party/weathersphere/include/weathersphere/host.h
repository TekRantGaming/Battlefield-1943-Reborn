/* SPDX-License-Identifier: LicenseRef-WeatherSphere */
/* WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE. */
/* The host: what WeatherSphere's renderer side asks of the engine it draws in (layout plan step 7). Engine-agnostic:
   no graphics API's types, textures by opaque handles the engine's own adapter gives and takes back. The engine
   implements it once (BF1943's is native-x-renderer's src/weathersphere_host.cpp, over Diligent).

   Two faces: WsHostC, a C table of function pointers (any language, the Rust core's FFI included), and ws::Host, the
   C++ interface (below, under __cplusplus), with ws::HostFromC wrapping a WsHostC table. Every call may be made from
   the render thread only, unless its line says otherwise. */
#ifndef WEATHERSPHERE_HOST_H
#define WEATHERSPHERE_HOST_H

#include <stdint.h>

#include "weathersphere_notice.h" /* the NOTICE's ID and marks (weathersphere::notice, generated from NOTICE) */

#ifdef __cplusplus
extern "C" {
#endif

/* The view: as the sky's constants take it. to_ndc: the view's 0 to 1 coordinate to NDC (uv * xy + zw); inverse and
   inverse_t: the world from clip x, y and w (world = inverse x ((x, y, w) - t), rows); forward: clip x, y and w from
   a world direction (rows); eye: the camera in the world; width and height: the view's pixels. */
typedef struct WsHostCamera {
  float eye[3];
  float inverse[3][3];
  float inverse_t[3];
  float forward[3][3];
  float to_ndc[4];
  uint32_t width, height;
} WsHostCamera;

/* The engine's textures WeatherSphere reads, by kind. A handle is the engine's own (0: none this frame); only the
   engine's adapter turns one back into a texture. */
typedef enum WsHostTexture {
  WS_HOST_TEXTURE_DEPTH = 0,        /* the view's depth */
  WS_HOST_TEXTURE_WORLD_DEPTH = 1,  /* the world's depth before a first-person layer cleared it */
  WS_HOST_TEXTURE_SCENE_COLOR = 2,  /* the view's colour */
  WS_HOST_TEXTURE_COVER = 3,        /* what is under cover from the sky (a shadow map) */
  WS_HOST_TEXTURE_TERRAIN = 4,      /* the level's heightmap */
  WS_HOST_TEXTURE_COUNT = 5
} WsHostTexture;

typedef enum WsHostLogLevel { WS_HOST_LOG_INFO = 0, WS_HOST_LOG_WARNING = 1, WS_HOST_LOG_ERROR = 2 } WsHostLogLevel;

/* The C table. Any pointer may be null: the call then answers "not known" (0, false, null) or does nothing. */
typedef struct WsHostC {
  void* user; /* passed back to every call */
  double (*seconds)(void* user);      /* the world's clock (the clouds drift with it), seconds */
  double (*wall_seconds)(void* user); /* the program's own steady clock, seconds (any thread) */
  uint64_t (*frame)(void* user);      /* the frame's number */
  int (*camera)(void* user, WsHostCamera* out);       /* 1 and the view, or 0: none known */
  int (*sea_level)(void* user, float* metres);        /* 1 and the sea's height in the world, or 0: not known */
  uint64_t (*texture)(void* user, int kind);          /* WsHostTexture: the engine's handle, 0 none */
  void (*log)(void* user, int level, const char* message); /* WsHostLogLevel; a line without its end (any thread) */
  int (*setting)(void* user, const char* name, double* value); /* 1 and a player's setting's value, or 0: none */
  const char* (*env)(void* user, const char* name);   /* an environment switch's text, or null: not set (any thread) */
  void (*section_begin)(void* user, int part);         /* a GPU time's section (the engine's numbering) */
  void (*section_end)(void* user, int part);
} WsHostC;

#ifdef __cplusplus
}  /* extern "C" */

namespace ws {

using Camera = WsHostCamera;

enum class TextureKind : int {
  kDepth = WS_HOST_TEXTURE_DEPTH,
  kWorldDepth = WS_HOST_TEXTURE_WORLD_DEPTH,
  kSceneColor = WS_HOST_TEXTURE_SCENE_COLOR,
  kCover = WS_HOST_TEXTURE_COVER,
  kTerrain = WS_HOST_TEXTURE_TERRAIN,
};

enum class LogLevel : int { kInfo = WS_HOST_LOG_INFO, kWarning = WS_HOST_LOG_WARNING, kError = WS_HOST_LOG_ERROR };

// The C++ host. Defaults answer "not known", so an engine implements what it has.
class Host {
 public:
  virtual ~Host() = default;
  virtual double Seconds() const { return 0.0; }
  virtual double WallSeconds() const { return 0.0; }
  virtual uint64_t Frame() const { return 0; }
  virtual bool GetCamera(Camera* out) const { (void)out; return false; }
  virtual bool SeaLevel(float* metres) const { (void)metres; return false; }
  virtual uint64_t Texture(TextureKind kind) const { (void)kind; return 0; }
  virtual void Log(LogLevel level, const char* message) const { (void)level, (void)message; }
  virtual bool Setting(const char* name, double* value) const { (void)name, (void)value; return false; }
  virtual const char* Env(const char* name) const { (void)name; return nullptr; }
  virtual void SectionBegin(int part) const { (void)part; }
  virtual void SectionEnd(int part) const { (void)part; }
  // A switch set, and not "0": the common reading of an environment switch.
  bool EnvOn(const char* name) const {
    const char* v = Env(name);
    return v && *v && !(v[0] == '0' && v[1] == '\0');
  }
};

// A C table as a ws::Host.
class HostFromC final : public Host {
 public:
  explicit HostFromC(const WsHostC& c) : c_(c) {}
  double Seconds() const override { return c_.seconds ? c_.seconds(c_.user) : 0.0; }
  double WallSeconds() const override { return c_.wall_seconds ? c_.wall_seconds(c_.user) : 0.0; }
  uint64_t Frame() const override { return c_.frame ? c_.frame(c_.user) : 0; }
  bool GetCamera(Camera* out) const override { return c_.camera && out && c_.camera(c_.user, out) != 0; }
  bool SeaLevel(float* metres) const override { return c_.sea_level && metres && c_.sea_level(c_.user, metres) != 0; }
  uint64_t Texture(TextureKind kind) const override { return c_.texture ? c_.texture(c_.user, int(kind)) : 0; }
  void Log(LogLevel level, const char* message) const override {
    if (c_.log && message) c_.log(c_.user, int(level), message);
  }
  bool Setting(const char* name, double* value) const override {
    return c_.setting && name && value && c_.setting(c_.user, name, value) != 0;
  }
  const char* Env(const char* name) const override { return c_.env && name ? c_.env(c_.user, name) : nullptr; }
  void SectionBegin(int part) const override {
    if (c_.section_begin) c_.section_begin(c_.user, part);
  }
  void SectionEnd(int part) const override {
    if (c_.section_end) c_.section_end(c_.user, part);
  }

 private:
  WsHostC c_;
};

// The program's host: set once by the engine before WeatherSphere draws (null: none, every answer "not known").
inline Host*& CurrentHost() {
  static Host* host = nullptr;
  return host;
}
inline void SetHost(Host* host) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("host"));  // (see NOTICE)
  CurrentHost() = host;
}
inline Host* GetHost() { return CurrentHost(); }

}  // namespace ws
#endif /* __cplusplus */

#endif /* WEATHERSPHERE_HOST_H */
