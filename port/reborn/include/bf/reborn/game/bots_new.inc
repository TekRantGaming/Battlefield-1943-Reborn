// The bots' new parts (docs/r2d/bots.md), each with its way back. A part of Reborn's bots.cpp, in its nameless namespace.
//   BF_BOTS_OLD=all      the bots as they were
//   BF_BOTS_OLD=walk,... only the parts named as they were
bool AuditOn();  // (bots_watch.inc)

namespace fresh {
enum Part { kBoard, kWalk, kNotice, kStand, kGunner, kAim, kFly, kFlag, kDrive, kParts };
constexpr const char* kPartName[kParts] = {"board", "walk", "notice", "stand", "gunner", "aim", "fly", "flag", "drive"};
inline bool On(Part part) {
  static const std::array<bool, kParts> on = [] {
    std::array<bool, kParts> out;
    const char* v = std::getenv("BF_BOTS_OLD");
    const std::string old = std::string(",") + (v ? v : "") + ",";
    for (int i = 0; i < kParts; ++i)
      out[size_t(i)] = old.find(",all,") == std::string::npos && old.find(std::string(",") + kPartName[i] + ",") == std::string::npos;
    return out;
  }();
  return on[size_t(part)];
}
}  // namespace fresh
