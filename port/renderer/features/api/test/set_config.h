// For the tests of the features that bring their own shaders: the configuration of a shader set for this PC's device. A
// session refuses a set that was made for another device, so a session with no set file is asked for its own.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../../../draw/src/session.h"

namespace bf::render::features {

// `like`: the configuration of the session the set is for (its device and scale).
inline bool config_for_device(const draw::SessionConfig& like, bf_shaders::PreparedSet& set, std::string* error) {
  std::vector<uint8_t> memory(1u << 20);
  draw::SessionConfig config = like;
  config.set_path.clear();
  draw::HostSession session;
  if (!session.create(config, {memory.data(), memory.size()}, error)) return false;
  set.SetConfig(session.maker().config_text(), session.maker().config_hash());
  return true;
}

}  // namespace bf::render::features
