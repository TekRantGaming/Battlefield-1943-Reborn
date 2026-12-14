// Capture the Flag: the carrier's own holding pose (the user, 12 Dec 2026: "I would prefer to make new animations for
// this game mode", first and third person; 14 Dec: another game's flag pose as a reference). Our own clips over the
// arm bones of the soldier's skeleton; the game keeps the legs, the spine and the rest.
//
// The soldier's skeleton (Characters/Skeletons/ske01, a Granny model in levels-common) has 147 bones, named in its
// file in the order the game's skeleton update places them (to be confirmed in a run, BF_DEV_CTF_BONES): 0
// grannyRootBone, 1 Hips, 7 Spine, 10-13 Spine1-4, 14/15 Left/RightShoulder, 16/17 Left/RightArm, 18/19 ArmRoll, 20/21
// ForeArm, 22/23 ForeArmRoll, 24/25 Left/RightHand, 26 Neck, 28 Head, the fingers from 90, the weapon's joints
// (jntWpn_*), 145 cameraBase, 146 cameraJoint. The file is EA's: read in our scratch space, never in git.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include <cmath>
#include <mutex>

#include <fmt/format.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#if defined(BF_INTERNAL_TOOLS)
#include <rex/cvar.h>
#include <native_x_renderer/native_x_renderer.h>
#endif

#include "comms.h"
#include "ctf.h"

#if defined(BF_INTERNAL_TOOLS)
// The pause menu's flag hold sliders (an internal build's only): the eleven values, comma separated; empty: the
// built in ones (kHoldDefault).
REXCVAR_DEFINE_STRING(bf_ctf_hold, "", "BF1943", "CTF: the first person flag hold's tuning (the pause menu's sliders)");
#endif

namespace bf1943 {
extern std::atomic<float> g_view_fov, g_weapon_fov_deg;  // fov.cpp: the world's (radians) and the arms' (degrees)
}

namespace bf1943::ctf {
namespace {

constexpr uint32_t kSoldierBones = 147;

uint32_t Load32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
float BeF(const uint8_t* p) {
  const uint32_t u = Load32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

#if defined(BF_DEV_TOOLS)
const char* const kNames[kSoldierBones] = {
    "grannyRootBone", "Hips", "LeftUpLeg", "RightUpLeg", "RightLeg", "LeftLeg", "kitJoint2", "Spine", "jntWpn_0",
    "jntWpn_1", "Spine1", "Spine2", "Spine3", "Spine4", "LeftShoulder", "RightShoulder", "LeftArm", "RightArm",
    "LeftArmRoll", "RightArmRoll", "LeftForeArm", "RightForeArm", "LeftForeArmRoll", "RightForeArmRoll", "LeftHand",
    "RightHand", "Neck", "Neck1", "Head", "Eyes", "LeftEye", "RightEye", "RightFoot", "LeftFoot", "jntWpn_7",
    "jntWpn_8", "jntWpn_9", "jntWpn_10", "jntWpn_11", "jntWpn_12", "jntWpnwpnJnt_16", "jntWpn_3", "jntWpn_2",
    "jntWpn_4", "jntWpn_5", "jntWpn_6", "Jaw", "FJ_LipUpperMiddle", "FJ_LipUpperLeft", "FJ_LipUpperRight",
    "FJ_LipLeftCorner", "FJ_LipRightCorner", "FJ_L_BrowInner", "FJ_L_BrowOuter", "FJ_R_BrowInner", "FJ_R_BrowOuter",
    "FJ_R_NoseWing", "FJ_L_NoseWing", "FJ_R_Temple", "FJ_R_Ear", "FJ_L_Temple", "FJ_L_Ear", "FJ_R_CheekUpper",
    "FJ_L_CheekUpper", "FJ_L_CheekLower", "FJ_R_CheekLower", "FJ_L_NoseSide", "FJ_R_NoseSide", "FJ_L_MouthUpper",
    "FJ_R_MouthUpper", "kitJoint13", "kitJoint12", "kitJoint6", "kitJoint5", "kitJoint4", "kitJoint8", "kitJoint9",
    "kitJoint10", "kitJoint11", "kitJoint16", "kitJoint15", "kitJoint14", "kitJoint17", "kitJoint19", "kitJoint18",
    "RightToeBase", "LeftToeBase", "kitJoint7", "jntWpn_17", "jntWpn_13", "RightHandThumb1", "LeftHandThumb1",
    "FJ_LipLowerLeft", "FJ_LipLowerMiddle", "FJ_LipLowerRight", "FJ_Chin", "FJ_Tongue", "RightHandMiddle1",
    "LeftHandMiddle1", "RightHandIndex1", "LeftHandIndex1", "LeftHandRing1", "RightHandRing1", "LeftHandThumb2",
    "RightHandThumb2", "LeftHandPinky1", "RightHandPinky1", "LeftHandIndex2", "RightHandIndex2", "LeftHandMiddle2",
    "RightHandMiddle2", "LeftHandRing2", "RightHandRing2", "jntWpn_18", "jntWpnwpnJnt_14", "RightHandPinky2",
    "LeftHandPinky2", "jntWpn_Flash", "LeftHandThumb3", "RightHandThumb3", "LeftHandIndex3", "RightHandIndex3",
    "LeftHandMiddle3", "RightHandMiddle3", "RightLowerLid", "RightUpperLid", "LeftUpperLid", "LeftLowerLid",
    "LeftHandRing3", "RightHandRing3", "jntWpn_19", "jntWpn_15", "RightHandPinky3", "LeftHandPinky3", "PhysJnt_Hips",
    "PhysJnt_LeftUpLeg", "PhysJnt_RightUpLeg", "PhysJnt_RightLeg", "PhysJnt_LeftLeg", "PhysJnt_Torso",
    "PhysJnt_LeftArm", "PhysJnt_RightArm", "PhysJnt_LeftForeArm", "PhysJnt_RightForeArm", "PhysJnt_Head",
    "cameraBase", "cameraJoint"};

// BF_DEV_CTF_BONES=1: every 3 s, each soldier skeleton's bones near the camera, in the camera's axes (right, up,
// forward, metres), to tie the names to the bones the game places: the right hand at the gun's grip, the camera
// joint at the eye.
void DevBones(const uint8_t* base, uint32_t first, uint32_t count) {
  static const bool on = std::getenv("BF_DEV_CTF_BONES") != nullptr;
  if (!on || count != kSoldierBones) return;
  float cam[3], right[3], back[3];
  if (!comms::Camera(cam, right, back)) return;
  static std::atomic<int64_t> next{0};
  const int64_t now = std::chrono::steady_clock::now().time_since_epoch() / std::chrono::milliseconds(1);
  auto pos = [&](uint32_t i, float out[3]) {
    for (int c = 0; c < 3; ++c) out[c] = BeF(base + first + i * 64 + 48 + c * 4);
  };
  float eye[3];
  pos(146, eye);
  const float dx = eye[0] - cam[0], dy = eye[1] - cam[1], dz = eye[2] - cam[2];
  if (dx * dx + dy * dy + dz * dz > 4.0f) return;  // the local soldier's own (its camera joint within 2 m of the eye)
  int64_t due = next.load();
  if (now < due || !next.compare_exchange_strong(due, now + 3000)) return;
  const float up[3] = {right[1] * back[2] - right[2] * back[1], right[2] * back[0] - right[0] * back[2],
                       right[0] * back[1] - right[1] * back[0]};
  std::string line;
  for (uint32_t i = 0; i < count; ++i) {
    float p[3];
    pos(i, p);
    const float v[3] = {p[0] - cam[0], p[1] - cam[1], p[2] - cam[2]};
    const float r = v[0] * right[0] + v[1] * right[1] + v[2] * right[2];
    const float u = v[0] * up[0] + v[1] * up[1] + v[2] * up[2];
    const float f = -(v[0] * back[0] + v[1] * back[1] + v[2] * back[2]);
    line += fmt::format(" {}:{}({:.2f},{:.2f},{:.2f})", i, kNames[i], r, u, f);
  }
  REXLOG_INFO("BF ctf pose: the local skeleton {:08X}, bones against the camera (right, up, forward):{}", first, line);
}
#endif

void Store32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
void StoreF(uint8_t* p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  Store32(p, u);
}

// The skeleton being placed on this thread, while it is one we pose (its bone transforms from t_first).
thread_local uint32_t t_first = 0, t_count = 0;
thread_local bool t_posed = false;

// Our values handed to the game in place of its own: in guest memory of ours, used in turn.
constexpr uint32_t kSlots = 8192, kSlotSize = 64;
std::atomic<uint32_t> g_scratch{0}, g_slot{0};
std::mutex g_alloc;
uint32_t Slot() {
  uint32_t s = g_scratch.load(std::memory_order_acquire);
  if (!s) {
    std::lock_guard lock(g_alloc);
    s = g_scratch.load();
    if (!s) {
      const uint32_t at = REX_KERNEL_MEMORY()->SystemHeapAlloc(kSlots * kSlotSize + 64);
      s = at ? (at + 63) & ~63u : 0;
      g_scratch.store(s, std::memory_order_release);
    }
  }
  if (!s) return 0;
  return s + (g_slot.fetch_add(1, std::memory_order_relaxed) % kSlots) * kSlotSize;
}

struct Quat {
  float x = 0, y = 0, z = 0, w = 1;
};
Quat Mul(const Quat& a, const Quat& b) {  // a then b's turn in a's frame (a * b)
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Quat AxisAngle(int axis, float degrees) {
  const float h = degrees * 3.14159265f / 360.0f;
  Quat q;
  (&q.x)[axis] = std::sin(h), q.w = std::cos(h);
  return q;
}

#if defined(BF_DEV_TOOLS)
// BF_DEV_CTF_POSE=<bone>:<x|y|z>:<degrees>[,...] (tests): those bones of the local soldier's skeleton turned about
// their own axis, to learn each bone's frame. Which composer placed each bone is logged once.
struct DevTurn {
  uint32_t bone;
  Quat q;
  float lift = 0;  // <bone>:p:<metres>: its local position moved that far along y instead (the gun put away)
};
const std::vector<DevTurn>& DevTurns() {
  static const std::vector<DevTurn> turns = [] {
    std::vector<DevTurn> v;
    const char* e = std::getenv("BF_DEV_CTF_POSE");
    if (!e) return v;
    std::string s = e;
    for (size_t at = 0; at < s.size();) {
      size_t comma = s.find(',', at);
      if (comma == std::string::npos) comma = s.size();
      const std::string part = s.substr(at, comma - at);
      at = comma + 1;
      unsigned bone = 0;
      char axis = 'x';
      float deg = 0;
      if (std::sscanf(part.c_str(), "%u:%c:%f", &bone, &axis, &deg) == 3 && bone < kSoldierBones)
        v.push_back(axis == 'p' ? DevTurn{bone, Quat{}, deg}
                                : DevTurn{bone, AxisAngle(axis == 'y' ? 1 : axis == 'z' ? 2 : 0, deg), 0});
    }
    return v;
  }();
  return turns;
}
std::atomic<uint32_t> g_dev_composers[kSoldierBones];  // bit 0: position and rotation, 1 and 2: the matrix ones
std::atomic<int> g_dev_skeletons{0};
#endif

// The bone's index in the skeleton we pose, or -1.
int BoneIndex(uint32_t bone) {
  if (!t_posed || bone < t_first) return -1;
  const uint32_t i = (bone - t_first) / 64;
  return i < t_count && (bone - t_first) % 64 == 0 ? int(i) : -1;
}

bool TurnOf(int i, Quat& q, float& lift) {
#if defined(BF_DEV_TOOLS)
  for (const DevTurn& t : DevTurns())
    if (int(t.bone) == i) return q = t.q, lift = t.lift, true;
#endif
  (void)i, (void)q, (void)lift;
  return false;
}


// ---- The holding pose ----
//
// Each arm bone keeps the game's own twist and is swung to aim where we want it (an aim, as a two-bone IK solves it):
// the upper arm at the elbow, the forearm at the hand's target, the hand so that its grip (the line from the little
// finger's knuckle to the index finger's, which in the game's grip of a gun runs up its pistol grip) lies along the
// pole. The bones are placed one after the other, each after its parent (sub_826E2220: r5 the parent's transform),
// so each swing is worked out in the world from the parent's transform as the game placed it, and handed back as the
// bone's local rotation: the game's own rule, world = A(q) then the parent (rows; fitted exactly in run ctfpose4).
//
// The targets (the user's reference pictures, 12 Dec 2026; the reference pose for the flag's clips):
//   - first person: the right hand low on the right of the view, the pole nearly upright, leaning a little
//     right and back, the cloth above the view; the left arm down out of the view;
//   - third person: the right fist before the chest, the pole upright and leaning back over the shoulder,
//     the cloth above the head; the left arm hanging at his side.
// The gun is put away by moving the weapon's two root joints (jntWpn_0 and _1, under the spine) 40 m under him
// (run ctfpose4: the whole gun went, the hands stayed).

struct V3 {
  float x = 0, y = 0, z = 0;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Len(V3 a) { return std::sqrt(Dot(a, a)); }
V3 Norm(V3 a) {
  const float l = Len(a);
  return l > 1e-6f ? a * (1.0f / l) : V3{0, 1, 0};
}
struct M3 {
  V3 r[3];  // rows
};
V3 RowMul(V3 v, const M3& m) { return m.r[0] * v.x + m.r[1] * v.y + m.r[2] * v.z; }  // v then m
M3 Mul(const M3& a, const M3& b) { return {RowMul(a.r[0], b), RowMul(a.r[1], b), RowMul(a.r[2], b)}; }
bool Inverse(const M3& m, M3& o) {
  const V3 c0 = Cross(m.r[1], m.r[2]), c1 = Cross(m.r[2], m.r[0]), c2 = Cross(m.r[0], m.r[1]);
  const float det = Dot(m.r[0], c0);
  if (std::abs(det) < 1e-9f) return false;
  const float k = 1.0f / det;  // the inverse's columns are c0, c1, c2 over det
  o.r[0] = {c0.x * k, c1.x * k, c2.x * k};
  o.r[1] = {c0.y * k, c1.y * k, c2.y * k};
  o.r[2] = {c0.z * k, c1.z * k, c2.z * k};
  return true;
}
M3 LoadM3(const uint8_t* base, uint32_t at) {
  M3 m;
  for (int r = 0; r < 3; ++r)
    m.r[r] = {BeF(base + at + r * 16), BeF(base + at + r * 16 + 4), BeF(base + at + r * 16 + 8)};
  return m;
}
V3 LoadV3(const uint8_t* base, uint32_t at) { return {BeF(base + at), BeF(base + at + 4), BeF(base + at + 8)}; }
// The game's rule (verified): a quaternion's matrix, rows.
M3 FromQuat(const Quat& q) {
  const float x = q.x, y = q.y, z = q.z, w = q.w;
  return {{{1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
           {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
           {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)}}};
}
Quat ToQuat(const M3& a) {  // FromQuat's inverse (a has no scale)
  // a is the transpose of the usual (column) rotation matrix M: M[i][j] = a[j][i].
  const float m00 = a.r[0].x, m11 = a.r[1].y, m22 = a.r[2].z;
  const float m01 = a.r[1].x, m10 = a.r[0].y, m02 = a.r[2].x, m20 = a.r[0].z, m12 = a.r[2].y, m21 = a.r[1].z;
  Quat q;
  const float tr = m00 + m11 + m22;
  if (tr > 0) {
    const float s = std::sqrt(tr + 1.0f) * 2;
    q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
  } else if (m00 > m11 && m00 > m22) {
    const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2;
    q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
  } else if (m11 > m22) {
    const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2;
    q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
  } else {
    const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2;
    q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
  }
  return q;
}
M3 Orthonormal(const M3& m) {  // m's rotation alone (its rows made unit and square)
  M3 o;
  o.r[0] = Norm(m.r[0]);
  o.r[2] = Norm(Cross(o.r[0], m.r[1]));
  o.r[1] = Cross(o.r[2], o.r[0]);
  if (Dot(o.r[2], m.r[2]) < 0) o.r[2] = o.r[2] * -1.0f, o.r[1] = o.r[1] * -1.0f;
  return o;
}
// The turn taking direction a to b (both unit), as a row matrix (v then it).
M3 Swing(V3 a, V3 b) {
  const V3 axis = Cross(a, b);
  const float c = Dot(a, b), s = Len(axis);
  if (s < 1e-6f) return {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
  const V3 k = axis * (1.0f / s);
  // Rodrigues, as rows: v' = v c + (k x v) s + k (k.v)(1 - c)
  auto turn = [&](V3 v) { return v * c + Cross(k, v) * s + k * (Dot(k, v) * (1 - c)); };
  return {{turn({1, 0, 0}), turn({0, 1, 0}), turn({0, 0, 1})}};
}
Quat Nlerp(Quat a, Quat b, float t) {
  if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) b = {-b.x, -b.y, -b.z, -b.w};
  Quat q{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
  const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return l > 1e-6f ? Quat{q.x / l, q.y / l, q.z / l, q.w / l} : a;
}

constexpr int kRightArm = 17, kRightForeArm = 21, kRightHand = 25, kLeftArm = 16, kLeftForeArm = 20, kLeftHand = 24;
// The twist bones between them (each turns only about its own bone's line): arm, roll, forearm, roll, hand.
constexpr int kRightArmRoll = 19, kRightForeArmRoll = 23, kLeftArmRoll = 18, kLeftForeArmRoll = 22;
constexpr int kSpine4 = 13, kWeaponRoot0 = 8, kWeaponRoot1 = 9, kRightIndex1 = 99, kRightPinky1 = 106;
// The left hand's knuckles: in first person it holds the pole below the right (the user, 14 Dec 2026, of the
// reference: "Left hand is also around the flag, lower just partially off screen").
constexpr int kLeftIndex1 = 100, kLeftPinky1 = 105;
// The grip, from the user's reference grip (14 Dec 2026: "match the hand grip shape and finger positions", frame 13;
// "we're using a pose which our own animations will drive"): fitted in Blender to the game's own resting hand
// (BF_DEV_CTF_SKELDUMP; the scene and the fit are kept out of git), matching each finger segment's direction in a frame
// built from the hand's wrist and knuckles, so the two skeletons' bone axes don't matter. Each joint turns about its own
// z (the curl, negative toward the palm), then its new y (sideways), then its new x (along the finger: at the knuckles,
// where our fingers' bones lie turned from the reference's); past the knuckle they are hinges, within 2 degrees. The
// pause menu's curl sliders add to the fingers' z, by joint.
struct FingerTurn {
  int bone;
  int joint;   // 0 the knuckle, 1 the middle joint, 2 the last joint: kHoldCurl1 + joint is added (not the thumb's)
  bool left;   // the left hand's (first person only)
  bool thumb;
  float z, y, x;  // degrees
};
constexpr FingerTurn kFingerTurn[] = {
    {99, 0, false, false, -31.5f, 4.6f, 3.4f}, {108, 1, false, false, -41.3f, -0.1f, 0.5f}, {121, 2, false, false, -2.9f, 0.9f, 0.0f},  // right index
    {97, 0, false, false, -21.0f, 16.6f, -33.5f}, {110, 1, false, false, -13.3f, -0.2f, -0.8f}, {123, 2, false, false, -5.4f, -1.3f, 0.0f},  // right middle
    {102, 0, false, false, -27.5f, 10.3f, -32.0f}, {112, 1, false, false, 16.0f, 0.1f, -0.7f}, {129, 2, false, false, -23.7f, -0.9f, 0.0f},  // right ring
    {106, 0, false, false, -17.3f, 6.4f, -22.3f}, {115, 1, false, false, -2.9f, 0.4f, -1.3f}, {132, 2, false, false, -9.6f, -1.6f, 0.0f},  // right little
    {90, 0, false, true, 18.9f, 5.4f, -10.8f}, {104, 1, false, true, -19.1f, 18.0f, -11.7f}, {119, 2, false, true, -66.7f, -12.5f, 0.0f},  // right thumb
    {100, 0, true, false, -57.0f, -2.4f, 19.6f}, {107, 1, true, false, -69.3f, 0.2f, 0.1f}, {120, 2, true, false, -30.9f, 0.1f, 0.0f},  // left index
    {98, 0, true, false, -72.3f, 0.9f, 16.8f}, {109, 1, true, false, -30.3f, 0.3f, -0.3f}, {122, 2, true, false, -7.1f, -0.4f, 0.0f},  // left middle
    {101, 0, true, false, -77.4f, 6.9f, 17.5f}, {111, 1, true, false, 5.5f, 0.6f, -0.3f}, {128, 2, true, false, -6.2f, -0.4f, 0.0f},  // left ring
    {105, 0, true, false, -55.8f, 5.5f, 19.1f}, {116, 1, true, false, 3.1f, 0.0f, 0.3f}, {133, 2, true, false, -28.8f, 0.4f, 0.0f},  // left little
    {91, 0, true, true, -17.7f, -18.5f, 46.1f}, {103, 1, true, true, -20.6f, 4.8f, 3.2f}, {118, 2, true, true, -96.6f, 3.5f, 0.0f}};  // left thumb
// Where the pole's line runs through each closed hand, in the hand's own axes (the same fit): placed so the four
// fingers lie on a 2.5 cm pole, beside the knuckles.
constexpr float kRightGrip[3] = {0.0286f, -0.0109f, 0.0614f}, kLeftGrip[3] = {0.0261f, -0.0110f, -0.0573f};
// First person: each hand's axes (rows) in the pole's frame: the pole, then across it (the eye's forward crossed with
// the pole), then the third (the same fit). Its index finger up the pole, the right's knuckles toward the eye.
constexpr float kRightTurn[3][3] = {{0.8976f, -0.3305f, -0.2916f}, {0.3943f, 0.3068f, 0.8662f}, {-0.1968f, -0.8925f, 0.4057f}};
constexpr float kLeftTurn[3][3] = {{0.9082f, 0.4095f, -0.0865f}, {0.3615f, -0.6633f, 0.6552f}, {0.2109f, -0.6263f, -0.7505f}};
// First person: the left hand's joint off the right's, besides down the pole (kHoldLeftBelow): across it, in the
// same frame (m).
constexpr float kLeftAcross[2] = {-0.0898f, -0.0212f};

// The hold's values: the first person hand and pole (in the eye's frame), and the grip, for both views.
enum HoldValue {
  kHoldHandRight, kHoldHandUp, kHoldHandForward,  // the right hand's joint from the eye (m)
  kHoldLeanRight, kHoldLeanForward,               // the pole's direction: up, plus this much right and forward
  kHoldRoll,                                      // the hand turned about the pole (degrees)
  kHoldLeftBelow,  // first person: the left hand this far down the pole from the right (m)
  kHoldAlong,     // the pole's foot this far below the fist (m)
  kHoldCurl1, kHoldCurl2, kHoldCurl3,  // more curl at each joint, over kFingerTurn's (degrees about its own z)
  kHoldCount
};
// The reference grip's places (the same fit), our hand at its size and place on screen: the reference's view is
// about 70 degrees across (its pole lay on frame 13's at that) and our arms' 43.5 high, and the fist 0.44 m from the
// eye matched frame 13's size (run ctfreach1: at 0.34 m it came out 1.3 times as big). The pole leans 44 degrees right of up, square to the view.
constexpr float kHoldDefault[kHoldCount] = {0.118f, -0.087f, 0.416f, 0.964f, 0.014f, 0.0f, 0.246f, 1.29f, 0, 0, 0};
std::mutex g_hold_mutex;
float g_hold[kHoldCount];
bool g_hold_read = false;
void HoldNow(float out[kHoldCount]) {
  std::lock_guard lock(g_hold_mutex);
  if (!g_hold_read) {
    g_hold_read = true;
    std::memcpy(g_hold, kHoldDefault, sizeof(g_hold));
#if defined(BF_INTERNAL_TOOLS)
    const std::string text = REXCVAR_GET(bf_ctf_hold);
    float v[kHoldCount];
    const char* at = text.c_str();
    int n = 0;
    for (; n < kHoldCount && *at; ++n) {
      char* end = nullptr;
      v[n] = std::strtof(at, &end);
      if (end == at) break;
      at = *end == ',' ? end + 1 : end;
    }
    if (n == kHoldCount) std::memcpy(g_hold, v, sizeof(g_hold));
#endif
  }
  std::memcpy(out, g_hold, sizeof(g_hold));
#if defined(BF_DEV_TOOLS)
  // BF_DEV_CTF_HOLDS=<11 values>|<11 values>|... (tests: grips side by side in one run): each held 8 s in turn from the
  // first pose, the last kept. (Not ';', which the test scripts' environment lists split on: run ctfgrip1.)
  static const std::vector<std::array<float, kHoldCount>> holds = [] {
    std::vector<std::array<float, kHoldCount>> list;
    const char* e = std::getenv("BF_DEV_CTF_HOLDS");
    for (const char* at = e; at && *at;) {
      std::array<float, kHoldCount> v{};
      int n = 0;
      for (; n < kHoldCount; ++n) {
        char* end = nullptr;
        v[n] = std::strtof(at, &end);
        if (end == at) break;
        at = *end == ',' ? end + 1 : end;
      }
      if (n == kHoldCount) list.push_back(v);
      while (*at && *at != '|') ++at;
      if (*at == '|') ++at;
    }
    return list;
  }();
  if (!holds.empty()) {
    static const auto start = std::chrono::steady_clock::now();
    const size_t i = std::min<size_t>(holds.size() - 1, size_t((std::chrono::steady_clock::now() - start) /
                                                               std::chrono::seconds(8)));
    static size_t said = size_t(-1);
    if (i != said) {
      said = i;
      REXLOG_INFO("BF ctf pose: test (BF_DEV_CTF_HOLDS): grip {} of {}", i + 1, holds.size());
    }
    std::memcpy(out, holds[i].data(), sizeof(g_hold));
  }
#endif
}
std::atomic<int64_t> g_first_person_posed_at{0};  // the local carrier's first person pose, last posed

// What the composition learnt of the skeleton (the same for every soldier: ske01): each arm bone's child offset
// (its aim along its own axes) and the right hand's grip line in its own axes.
struct Learnt {
  std::mutex mutex;
  V3 child[kSoldierBones];  // a bone's local position (as its parent's child)
  bool have[kSoldierBones] = {};
  V3 grip{0, 0, 1};  // the right hand's grip line, in the hand's axes
  bool have_grip = false;
  V3 grip_left{0, 0, 1};  // the left hand's
  bool have_grip_left = false;
  // First person: the left hand's target moved so its fist closes on the pole (in the eye's axes: right, up, forward),
  // learnt frame by frame from where the fist came out.
  V3 left_fix{};
};
Learnt g_learnt;

// The skeleton being placed (on this thread).
struct Posing {
  int mode = 0;     // 1 first person (the local carrier), 2 third person (a carrier seen)
  float weight = 0;  // how far in our pose (0 to 1, eased)
  V3 origin, right, up, fwd;  // the frame its targets are in
  V3 elbow[2], hand[2];       // the targets: [0] right, [1] left
  V3 pole;                    // the pole's direction
  V3 root;                    // the skeleton's root (the soldier's place)
  float hold[kHoldCount];     // the hold's values (HoldNow)
  M3 game_world[kSoldierBones];  // the game's own world turn of the bones we swing (for their children's)
};
thread_local Posing t_pose;

// Each skeleton's weight, eased in and out (by its first bone's address).
struct Ease {
  float weight = 0;
  std::chrono::steady_clock::time_point at{};
};
std::mutex g_ease_mutex;
std::unordered_map<uint32_t, Ease> g_ease;

// The carriers seen (on foot), refreshed at most every 30 ms from the HUD's view.
struct Carriers {
  std::mutex mutex;
  std::chrono::steady_clock::time_point at{};
  int n = 0;
  V3 pos[2];
  bool local = false;
  bool on = false;  // the host plays Capture the Flag (its view, as the HUD has it)
};
Carriers g_carriers;

// The held poles worked out, for ctf_world.cpp (the pole in the fist).
struct Held {
  V3 root, foot, axis;
  std::chrono::steady_clock::time_point at{};
  bool have = false;
  // First person: the foot and direction in the camera's axes (right, up, back) as the hand was posed, so the pole is
  // rebuilt from the camera of the moment it is drawn and rides with the view as the arms do.
  bool first_person = false;
  V3 view_foot, view_axis;
};
std::mutex g_held_mutex;
Held g_held[4];  // the last few skeletons posed, in turn
int g_held_next = 0;

void RefreshCarriers() {
  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard lock(g_carriers.mutex);
    if (now - g_carriers.at < std::chrono::milliseconds(30)) return;
    g_carriers.at = now;
  }
  const View v = Current();
  int n = 0;
  V3 pos[2];
  bool local = false;
  if (v.on)
    for (const Flag& f : v.flags) {
      if (f.state != kCarried || f.carrier_seated) continue;
      if (comms::IsMe(f.carrier_name)) {
        local = true;
        continue;
      }
      pos[n++] = {f.pos[0], f.pos[1], f.pos[2]};
    }
  std::lock_guard lock(g_carriers.mutex);
  g_carriers.n = n, g_carriers.local = local, g_carriers.on = v.on;
  for (int i = 0; i < n; ++i) g_carriers.pos[i] = pos[i];
}

// The targets in the skeleton's frame (metres along right, up, forward from its origin).
void SetTargets(Posing& p, uint8_t* base, uint32_t first) {
  HoldNow(p.hold);
  auto at = [&](V3 o, float r, float u, float f) { return o + p.right * r + p.up * u + p.fwd * f; };
  if (p.mode == 1) {  // first person: from the eye
    p.hand[0] = at(p.origin, p.hold[kHoldHandRight], p.hold[kHoldHandUp], p.hold[kHoldHandForward]);  // kHoldDefault
    p.elbow[0] = at(p.origin, 0.45f, -0.70f, 0.0f);  // a hint: which way the elbow bends
    p.pole = Norm(p.up + p.right * p.hold[kHoldLeanRight] + p.fwd * p.hold[kHoldLeanForward]);
    // The left hand on the pole below the right, closed on it (Learnt::left_fix).
    V3 fix;
    {
      std::lock_guard lock(g_learnt.mutex);
      fix = g_learnt.left_fix;
    }
    const V3 across = Norm(Cross(p.fwd, p.pole)), third = Cross(p.pole, across);  // the pole's frame (kRightTurn)
    p.hand[1] = p.hand[0] - p.pole * p.hold[kHoldLeftBelow] + across * kLeftAcross[0] + third * kLeftAcross[1] +
                p.right * fix.x + p.up * fix.y + p.fwd * fix.z;
    p.elbow[1] = at(p.origin, -0.10f, -0.80f, 0.10f);
  } else {  // third person: from the chest
    const V3 chest = LoadV3(base, first + kSpine4 * 64 + 48);
    p.hand[0] = at(chest, 0.12f, -0.02f, 0.30f);
    p.elbow[0] = at(chest, 0.60f, -0.80f, -0.10f);
    p.hand[1] = at(chest, -0.26f, -0.55f, 0.04f);  // hanging at his side
    p.elbow[1] = at(chest, -0.30f, -0.40f, -0.60f);
    p.pole = Norm(p.up - p.fwd * 0.36f + p.right * 0.08f);
  }
}

// A bone's swing: the game's local rotation q under parent P (its transform's turn, rows), aimed so that its local
// axis `aim` points along `to` (world). Returns the new local rotation; game_world gets the game's own world turn.
Quat Aimed(const Quat& q, const M3& parent, V3 aim, V3 to, M3* game_world) {
  const M3 world = Mul(FromQuat(q), parent);
  if (game_world) *game_world = world;
  const M3 swing = Swing(Norm(RowMul(aim, world)), Norm(to));
  M3 inv;
  if (!Inverse(parent, inv)) return q;
  return ToQuat(Orthonormal(Mul(Mul(world, swing), inv)));
}

// The elbow of a two-bone chain from shoulder s to target t (lengths a, b), bent toward the hint.
V3 Elbow(V3 s, V3 t, float a, float b, V3 hint) {
  V3 d = t - s;
  float len = std::clamp(Len(d), std::abs(a - b) + 1e-3f, a + b - 1e-3f);
  const V3 u = Norm(d);
  const float along = (a * a - b * b + len * len) / (2 * len);
  const float h = std::sqrt(std::max(0.0f, a * a - along * along));
  V3 v = hint - s;
  v = Norm(v - u * Dot(v, u));
  return s + u * along + v * h;
}

thread_local V3 t_elbow[2];  // the elbows worked out at each upper arm, for its forearm

}  // namespace

void SkeletonBegin(uint8_t* base, uint32_t first_bone, uint32_t count, uint32_t root) {
  t_posed = false, t_pose.mode = 0;
  if (!first_bone || count != kSoldierBones || !root) return;
#if defined(BF_DEV_TOOLS)
  const bool dev = !DevTurns().empty() || std::getenv("BF_DEV_CTF_BONES");
#else
  const bool dev = false;
#endif
  RefreshCarriers();
  bool on;
  {
    std::lock_guard lock(g_carriers.mutex);
    on = g_carriers.on;
  }
  if (!dev && !on) return;
  t_first = first_bone, t_count = count, t_posed = true;  // (its composition is learnt from)
  const V3 root_pos = LoadV3(base, root + 48);
  int mode = 0;
  V3 cam, right, back;
  const bool have_cam = comms::Camera(&cam.x, &right.x, &back.x);
  if (on) {
    std::lock_guard lock(g_carriers.mutex);
    // The local carrier on foot: his first person skeleton (its root within 2.5 m of the eye).
    if (g_carriers.local && OnFoot() && have_cam && Len(root_pos - cam) < 2.5f) mode = 1;
    for (int i = 0; i < g_carriers.n && !mode; ++i) {
      const V3 d = root_pos - g_carriers.pos[i];
      if (d.x * d.x + d.z * d.z < 1.3f * 1.3f && std::abs(d.y) < 2.5f) mode = 2;
    }
  }
  // Eased in over 0.25 s, out over 0.2.
  float weight = 0;
  {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard lock(g_ease_mutex);
    Ease& e = g_ease[first_bone];
    const float dt = e.at == std::chrono::steady_clock::time_point{}
                         ? 0.0f
                         : std::min(0.1f, std::chrono::duration<float>(now - e.at).count());
    e.at = now;
    const bool was = e.weight > 0;
    e.weight = mode ? std::min(1.0f, e.weight + dt / 0.25f) : std::max(0.0f, e.weight - dt / 0.2f);
    weight = e.weight;
    if (was != (mode != 0))
      REXLOG_INFO("BF ctf pose: skeleton {:08X} {} ({})", first_bone, mode ? "posed: holding the flag" : "let go",
                  mode == 1 ? "the local carrier, first person" : mode == 2 ? "a carrier seen" : "no carrier");
    if (g_ease.size() > 256) g_ease.clear();  // (skeletons come and go)
  }
  if (!mode && weight <= 0) return;
  Posing& p = t_pose;
  p.mode = mode ? mode : 2, p.weight = weight, p.root = root_pos;
  if (p.mode == 1) {
    p.origin = cam, p.right = Norm(right), p.fwd = Norm(back * -1.0f), p.up = Norm(Cross(back, right));
  } else {
    const M3 r = Orthonormal(LoadM3(base, root));  // rows right, up, forward (Frostbite's)
    p.origin = root_pos, p.right = r.r[0], p.up = {0, 1, 0}, p.fwd = Norm(Cross(r.r[0], p.up) * -1.0f);
    if (Dot(p.fwd, r.r[2]) < 0) p.fwd = p.fwd * -1.0f;
  }
  SetTargets(p, base, first_bone);
}

bool PoseBone(uint8_t* base, uint32_t bone, uint32_t& position, uint32_t& rotation, uint32_t parent_at) {
  const int i = BoneIndex(bone);
  if (i < 0 || !rotation || !position) return false;
#if defined(BF_DEV_TOOLS)
  g_dev_composers[i].fetch_or(1, std::memory_order_relaxed);
  {
    Quat turn;
    float lift = 0;
    if (TurnOf(i, turn, lift)) {
      const uint32_t slot = Slot();
      if (!slot) return false;
      if (lift != 0) {
        std::memcpy(base + slot, base + position, 16);
        StoreF(base + slot + 4, BeF(base + position + 4) + lift);
        position = slot;
        return true;
      }
      Quat q{BeF(base + rotation), BeF(base + rotation + 4), BeF(base + rotation + 8), BeF(base + rotation + 12)};
      q = Mul(q, turn);
      StoreF(base + slot, q.x), StoreF(base + slot + 4, q.y), StoreF(base + slot + 8, q.z), StoreF(base + slot + 12, q.w);
      rotation = slot;
      return true;
    }
  }
#endif
  // Learn the arm bones' offsets (the same in every soldier).
  if (i == kRightForeArm || i == kRightHand || i == kLeftForeArm || i == kLeftHand || i == kRightArmRoll ||
      i == kRightForeArmRoll || i == kLeftArmRoll || i == kLeftForeArmRoll) {
    std::lock_guard lock(g_learnt.mutex);
    if (!g_learnt.have[i]) g_learnt.child[i] = LoadV3(base, position), g_learnt.have[i] = true;
  }
  Posing& p = t_pose;
  if (!p.mode || p.weight <= 0) return false;
  // The gun put away once the pose is half in.
  if ((i == kWeaponRoot0 || i == kWeaponRoot1) && p.weight >= 0.5f) {
    const uint32_t slot = Slot();
    if (!slot) return false;
    std::memcpy(base + slot, base + position, 16);
    StoreF(base + slot + 4, BeF(base + position + 4) - 40.0f);
    position = slot;
    return true;
  }
  // The right hand closed round the pole (the user, 14 Dec 2026: "make the hands model actually holding the flag pole
  // model"): each finger's three joints bent about their own z, toward the palm (-z: run ctffing1, where -70 folded
  // the ring and little fingers back over the palm and +70 bent the others away), loosely, about a pole a few
  // centimetres thick; eased in with the pose.
  for (const FingerTurn& c : kFingerTurn) {
    if (c.bone != i) continue;
    if (c.left && p.mode != 1) return false;
    const uint32_t slot = Slot();
    if (!slot) return false;
    Quat q{BeF(base + rotation), BeF(base + rotation + 4), BeF(base + rotation + 8), BeF(base + rotation + 12)};
    const float curl = c.z + (c.thumb ? 0.0f : p.hold[kHoldCurl1 + c.joint]);
    q = Mul(Mul(Mul(q, AxisAngle(2, curl * p.weight)), AxisAngle(1, c.y * p.weight)), AxisAngle(0, c.x * p.weight));
    StoreF(base + slot, q.x), StoreF(base + slot + 4, q.y), StoreF(base + slot + 8, q.z), StoreF(base + slot + 12, q.w);
    rotation = slot;
    return true;
  }
  const bool right_side = i == kRightArm || i == kRightForeArm || i == kRightHand;
  const bool left_side = i == kLeftArm || i == kLeftForeArm || i == kLeftHand;
  if (!right_side && !left_side) return false;
  const int side = right_side ? 0 : 1;
  const int fore = right_side ? kRightForeArm : kLeftForeArm, hand = right_side ? kRightHand : kLeftHand;
  const int arm_roll = right_side ? kRightArmRoll : kLeftArmRoll, fore_roll = right_side ? kRightForeArmRoll : kLeftForeArmRoll;
  V3 fore_off, hand_off, grip;
  bool have_grip;
  {
    std::lock_guard lock(g_learnt.mutex);
    if (!g_learnt.have[fore] || !g_learnt.have[hand] || !g_learnt.have[arm_roll] || !g_learnt.have[fore_roll])
      return false;
    // Each segment through its twist bone, which lies on its line (run ctffing6: with the twist bone's offset alone
    // the arm counted half its length, so it reached out straight for any target past 0.28 m).
    fore_off = g_learnt.child[arm_roll] + g_learnt.child[fore];
    hand_off = g_learnt.child[fore_roll] + g_learnt.child[hand];
    grip = g_learnt.grip, have_grip = g_learnt.have_grip;
  }
  if (!parent_at) return false;  // the parent's transform, as the composer was given it (r5)
  const M3 parent_full = LoadM3(base, parent_at);
  const V3 parent_pos = LoadV3(base, parent_at + 48);
  const Quat q{BeF(base + rotation), BeF(base + rotation + 4), BeF(base + rotation + 8), BeF(base + rotation + 12)};
  const V3 here = RowMul(LoadV3(base, position), parent_full) + parent_pos;  // the bone's own joint
  Quat ours;
  if (i == kRightArm || i == kLeftArm) {
    // Lengths in the world (the parent's scale in them).
    const M3 world_g = Mul(FromQuat(q), parent_full);
    const float a = Len(RowMul(fore_off, world_g));
    const float b = Len(RowMul(hand_off, world_g));
    t_elbow[side] = Elbow(here, p.hand[side], a, b, p.elbow[side]);
    ours = Aimed(q, parent_full, Norm(fore_off), t_elbow[side] - here, nullptr);
  } else if (i == fore) {
    ours = Aimed(q, parent_full, Norm(hand_off), p.hand[side] - here, nullptr);
  } else if (p.mode == 1) {  // the hand, first person: turned as the reference's in the pole's frame
    const V3 across = Norm(Cross(p.fwd, p.pole)), third = Cross(p.pole, across);
    const float(&t)[3][3] = right_side ? kRightTurn : kLeftTurn;
    M3 world;
    for (int r = 0; r < 3; ++r) world.r[r] = p.pole * t[r][0] + across * t[r][1] + third * t[r][2];
    if (right_side && p.hold[kHoldRoll] != 0) {  // turned about the pole (the knuckles toward the eye or away)
      const float h = p.hold[kHoldRoll] * 3.14159265f / 360.0f, sn = std::sin(h);
      world = Mul(world, FromQuat(Quat{p.pole.x * sn, p.pole.y * sn, p.pole.z * sn, std::cos(h)}));
    }
    M3 inv;
    if (!Inverse(parent_full, inv)) return false;
    ours = ToQuat(Orthonormal(Mul(world, inv)));
  } else {  // the hand, third person
    if (right_side) {
      if (!have_grip) return false;
      ours = Aimed(q, parent_full, grip, p.pole, nullptr);
      if (p.hold[kHoldRoll] != 0) {  // turned about the pole (the knuckles toward the eye or away)
        const float h = p.hold[kHoldRoll] * 3.14159265f / 360.0f, sn = std::sin(h);
        const M3 turn = FromQuat(Quat{p.pole.x * sn, p.pole.y * sn, p.pole.z * sn, std::cos(h)});
        M3 inv;
        if (Inverse(parent_full, inv))
          ours = ToQuat(Orthonormal(Mul(Mul(Mul(FromQuat(ours), parent_full), turn), inv)));
      }
    } else {
      ours = Aimed(q, parent_full, {1, 0, 0}, p.hand[1] - p.elbow[1] + p.up * -0.5f, nullptr);  // hanging on
    }
  }
  if (p.weight < 1.0f) ours = Nlerp(q, ours, p.weight);
  const uint32_t slot = Slot();
  if (!slot) return false;
  StoreF(base + slot, ours.x), StoreF(base + slot + 4, ours.y), StoreF(base + slot + 8, ours.z);
  StoreF(base + slot + 12, ours.w);
  rotation = slot;
  return true;
}

#if defined(BF_DEV_TOOLS)
// BF_DEV_CTF_BONES: one bone's composition, logged once (the right forearm and arm): its local position and rotation,
// its parent's transform and the transform the game made of them, to learn how its quaternions turn into matrices.
void DevComposed(uint8_t* base, uint32_t bone, const float pos[4], const float rot[4], const float parent[16]) {
  const int i = BoneIndex(bone);
  if ((i != 21 && i != 17 && i != 25) || !std::getenv("BF_DEV_CTF_BONES")) return;
  static std::atomic<int> said[kSoldierBones];
  if (said[i].fetch_add(1) != 100) return;
  std::string out;
  for (int k = 0; k < 16; ++k) out += fmt::format(" {:.5f}", BeF(base + bone + k * 4));
  std::string par;
  for (int k = 0; k < 16; ++k) par += fmt::format(" {:.5f}", parent[k]);
  REXLOG_INFO("BF ctf pose: composed {} pos {:.5f} {:.5f} {:.5f} {:.5f} rot {:.5f} {:.5f} {:.5f} {:.5f} parent{} "
              "out{}", kNames[i], pos[0], pos[1], pos[2], pos[3], rot[0], rot[1], rot[2], rot[3], par, out);
}
#endif

uint32_t PoseMatrix(uint8_t* base, uint32_t bone, uint32_t local) {
  const int i = BoneIndex(bone);
  if (i < 0 || !local) return 0;
#if defined(BF_DEV_TOOLS)
  g_dev_composers[i].fetch_or(2, std::memory_order_relaxed);
#endif
  Quat turn;
  float lift = 0;
  if (!TurnOf(i, turn, lift) || lift != 0) return 0;
  const uint32_t slot = Slot();
  if (!slot) return 0;
  // The turn's matrix (rows), then the bone's own local transform: a turn in the bone's own frame.
  const float x = turn.x, y = turn.y, z = turn.z, w = turn.w;
  const float r[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
                         {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
                         {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)}};
  std::memcpy(base + slot, base + local, 64);
  for (int row = 0; row < 3; ++row)
    for (int c = 0; c < 3; ++c) {
      float v = 0;
      for (int k = 0; k < 3; ++k) v += r[row][k] * BeF(base + local + k * 16 + c * 4);
      StoreF(base + slot + row * 16 + c * 4, v);
    }
  return slot;
}

// The camera's axes now (right, up, back), and its place.
bool CameraAxes(V3& cam, V3& right, V3& up, V3& back) {
  if (!comms::Camera(&cam.x, &right.x, &back.x)) return false;
  up = Cross(back, right);
  return true;
}

// First person: the arms are drawn in the camera's space with the weapon's field of view, the pole in the world with
// the world's (wider): a pole put exactly in the fist showed beside it and half as thick (runs ctffing3 to 9; the user,
// 14 Dec 2026: "The pole doesn't even sit in the same space as the hands", "The hand models are on the camera space,
// and the pole is in the world"). Stretched across the view by the ratio of the two (about the camera, its depth
// kept), every point of the pole drawn with the world's projection lands where the arms' would put it, at the same
// depth (the near range's depth is shared by both: the fingers in front of the pole hide it and those behind are hidden).
float ArmsStretch() {
  const float world = g_view_fov.load(std::memory_order_relaxed);  // radians
  const float arms = g_weapon_fov_deg.load(std::memory_order_relaxed) * 3.14159265f / 180.0f;
  if (!(world > 0.1f && world < 3.0f && arms > 0.1f && arms < 3.0f)) return 1.0f;
  const float k = std::tan(world * 0.5f) / std::tan(arms * 0.5f);
#if defined(BF_DEV_TOOLS)
  {
    static std::chrono::steady_clock::time_point said{};
    const auto now = std::chrono::steady_clock::now();
    if (std::getenv("BF_DEV_CTF_BONES") && now - said > std::chrono::seconds(3)) {
      said = now;
      REXLOG_INFO("BF ctf pose: the world drawn at {:.1f} degrees, the arms at {:.1f}: the pole stretched by {:.3f}",
                  world * 180.0f / 3.14159265f, arms * 180.0f / 3.14159265f, k);
    }
  }
#endif
  return k;
}

bool HeldPole(const float near[3], float foot[3], float axis[3], bool* first_person) {
  const auto now = std::chrono::steady_clock::now();
  const V3 at{near[0], near[1], near[2]};
  std::lock_guard lock(g_held_mutex);
  const Held* best = nullptr;
  float best_d = 1.6f;
  for (const Held& h : g_held) {
    if (!h.have || now - h.at > std::chrono::milliseconds(300)) continue;
    const V3 d = h.root - at;
    const float dist = std::sqrt(d.x * d.x + d.z * d.z);
    if (dist < best_d) best = &h, best_d = dist;
  }
  if (!best) return false;
  V3 f = best->foot, a = best->axis;
  bool fp = false;
  V3 cam, right, up, back;
  if (best->first_person && CameraAxes(cam, right, up, back)) {  // rebuilt from the camera of now
    f = cam + right * best->view_foot.x + up * best->view_foot.y + back * best->view_foot.z;
    a = Norm(right * best->view_axis.x + up * best->view_axis.y + back * best->view_axis.z);
    fp = true;
  }
  foot[0] = f.x, foot[1] = f.y, foot[2] = f.z;
  axis[0] = a.x, axis[1] = a.y, axis[2] = a.z;
  if (first_person) *first_person = fp;
  return true;
}

// The first person pole's matrix (rows: its axes, then its place) stretched into the arms' projection (ArmsStretch).
// `whole`: its axes too (the pole); else only its place (the cloth hung from its top keeps its own shape).
void InArmsView(float m[16], bool whole) {
  const float k = ArmsStretch();
  V3 cam, right, up, back;
  if (k == 1.0f || !CameraAxes(cam, right, up, back)) return;
  auto spread = [&](V3 v) { return v + right * (Dot(v, right) * (k - 1)) + up * (Dot(v, up) * (k - 1)); };
  if (whole)
    for (int r = 0; r < 3; ++r) {
      const V3 v = spread({m[r * 4], m[r * 4 + 1], m[r * 4 + 2]});
      m[r * 4] = v.x, m[r * 4 + 1] = v.y, m[r * 4 + 2] = v.z;
    }
  const V3 at = cam + spread(V3{m[12], m[13], m[14]} - cam);
  m[12] = at.x, m[13] = at.y, m[14] = at.z;
}

void PublishHeld(const float pole[16], const float flag[16]) { native_x_renderer::SetHeldFlagMatrices(pole, flag); }

#if defined(BF_DEV_TOOLS)
// BF_DEV_CTF_BONES: a point in the camera's axes (right, up, forward), each label once every 3 s.
void DevNote(const char* what, const float at[3]) {
  static const bool on = std::getenv("BF_DEV_CTF_BONES") != nullptr;
  if (!on) return;
  static std::mutex m;
  static std::unordered_map<std::string, std::chrono::steady_clock::time_point> last;
  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard lock(m);
    auto& t = last[what];
    if (now - t < std::chrono::seconds(3)) return;
    t = now;
  }
  V3 cam, right, back;
  if (!comms::Camera(&cam.x, &right.x, &back.x)) return;
  const V3 up = Cross(back, right), d = V3{at[0], at[1], at[2]} - cam;
  REXLOG_INFO("BF ctf pose: {} at right {:.3f}, up {:.3f}, forward {:.3f} of the camera", what, Dot(d, right), Dot(d, up),
              -Dot(d, back));
}
#endif

void SkeletonPosed(uint8_t* base, uint32_t first_bone, uint32_t count) {
  const bool was = t_posed;
  t_posed = false;
  if (!first_bone || !count) return;
  if (was && count == kSoldierBones) {
    // The right hand's grip line in its own axes: from the little finger's knuckle to the index finger's.
    for (int side = 0; side < 2; ++side) {
      const M3 hand = LoadM3(base, first_bone + (side ? kLeftHand : kRightHand) * 64);
      const V3 index = LoadV3(base, first_bone + (side ? kLeftIndex1 : kRightIndex1) * 64 + 48);
      const V3 pinky = LoadV3(base, first_bone + (side ? kLeftPinky1 : kRightPinky1) * 64 + 48);
      M3 inv;
      if (Len(index - pinky) > 0.01f && Inverse(hand, inv)) {
        const V3 grip = Norm(RowMul(index - pinky, inv));
        std::lock_guard lock(g_learnt.mutex);
        bool& have = side ? g_learnt.have_grip_left : g_learnt.have_grip;
        if (!have) {
          (side ? g_learnt.grip_left : g_learnt.grip) = grip, have = true;
          REXLOG_INFO("BF ctf pose: the {} hand's grip line {:.3f} {:.3f} {:.3f} in its own axes",
                      side ? "left" : "right", grip.x, grip.y, grip.z);
        }
      }
    }
    // The pole in the fist (ctf_world.cpp HeldPole), gripped about a third of the way up: through the middle of the
    // closed fingers (kFingerTurn), averaged over the four.
    const Posing& p = t_pose;
    if (p.mode && p.weight >= 0.5f) {
      // The pole's line through the closed fist: the fitted point in the hand's own axes (kRightGrip).
      const V3 fist = RowMul(V3{kRightGrip[0], kRightGrip[1], kRightGrip[2]}, LoadM3(base, first_bone + kRightHand * 64)) +
                      LoadV3(base, first_bone + kRightHand * 64 + 48);
#if defined(BF_DEV_TOOLS)
      if (p.mode == 1) {
        DevNote("the fist", &fist.x);
        const V3 hand_at = LoadV3(base, first_bone + kRightHand * 64 + 48);
        DevNote("the right hand", &hand_at.x);
      }
#endif
      // First person: the left fist pulled onto the pole's line, a little each frame (its target moved by what it missed).
      if (p.mode == 1 && p.weight >= 0.99f) {
        const V3 left = RowMul(V3{kLeftGrip[0], kLeftGrip[1], kLeftGrip[2]}, LoadM3(base, first_bone + kLeftHand * 64)) +
                        LoadV3(base, first_bone + kLeftHand * 64 + 48);
        const V3 on = fist + p.pole * Dot(left - fist, p.pole);
        const V3 miss = on - left;
        std::lock_guard lock(g_learnt.mutex);
        V3& fix = g_learnt.left_fix;
        fix = fix + V3{Dot(miss, p.right), Dot(miss, p.up), Dot(miss, p.fwd)} * 0.3f;
        const float most = 0.25f;
        if (Len(fix) > most) fix = Norm(fix) * most;
#if defined(BF_DEV_TOOLS)
        DevNote("the left fist", &left.x);
        if (std::getenv("BF_DEV_CTF_BONES")) {
          static std::chrono::steady_clock::time_point said{};
          if (std::chrono::steady_clock::now() - said > std::chrono::seconds(3)) {
            said = std::chrono::steady_clock::now();
            REXLOG_INFO("BF ctf pose: the left fist {:.3f} m off the pole, its target moved {:.3f} {:.3f} {:.3f}", Len(miss),
                        fix.x, fix.y, fix.z);
          }
        }
#endif
      }
#if defined(BF_DEV_TOOLS)
      // BF_DEV_CTF_SKELDUMP=<folder> (posing the grip in Blender): every 4 s of the first person pose, the whole
      // skeleton in the camera's axes (right, up, back: Blender's camera space), each bone's place and axes (rows),
      // and the pole, the fist and the hold, to skel_<n>.txt (up to 30).
      if (p.mode == 1 && p.weight >= 0.99f) {
        static const char* dump = std::getenv("BF_DEV_CTF_SKELDUMP");
        static auto due = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        static int written = 0;
        V3 cam, right, up, back;
        if (dump && *dump && written < 30 && std::chrono::steady_clock::now() >= due && CameraAxes(cam, right, up, back)) {
          due = std::chrono::steady_clock::now() + std::chrono::seconds(4);
          auto in_cam = [&](V3 v) { return V3{Dot(v, right), Dot(v, up), Dot(v, back)}; };
          std::string out = "# bone index name  place(right up back)  x-row  y-row  z-row (camera axes)\n";
          out += fmt::format("hold");
          for (int k = 0; k < kHoldCount; ++k) out += fmt::format(" {:.4f}", p.hold[k]);
          const V3 fc = in_cam(fist - cam), pc = in_cam(p.pole);
          out += fmt::format("\nfist {:.5f} {:.5f} {:.5f}\npole {:.5f} {:.5f} {:.5f}\n", fc.x, fc.y, fc.z, pc.x, pc.y, pc.z);
          for (uint32_t i = 0; i < kSoldierBones; ++i) {
            const M3 m = LoadM3(base, first_bone + i * 64);
            const V3 at = in_cam(LoadV3(base, first_bone + i * 64 + 48) - cam);
            out += fmt::format("bone {} {} {:.5f} {:.5f} {:.5f}", i, kNames[i], at.x, at.y, at.z);
            for (int r = 0; r < 3; ++r) {
              const V3 row = in_cam(m.r[r]);
              out += fmt::format("  {:.5f} {:.5f} {:.5f}", row.x, row.y, row.z);
            }
            out += "\n";
          }
          const std::string path = fmt::format("{}/skel_{:02d}.txt", dump, written++);
          if (FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fwrite(out.data(), 1, out.size(), f);
            std::fclose(f);
            REXLOG_INFO("BF ctf pose: test (BF_DEV_CTF_SKELDUMP): the skeleton written to {}", path);
          }
        }
      }
#endif
      // (Its 2.4 m gripped about a third of the way up.)
      Held h{p.root, fist - p.pole * p.hold[kHoldAlong], p.pole, std::chrono::steady_clock::now(), true};
      if (p.mode == 1) {
        g_first_person_posed_at.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
        V3 cam, right, up, back;
        if (CameraAxes(cam, right, up, back)) {
          const V3 d = h.foot - cam;
          h.first_person = true;
          h.view_foot = {Dot(d, right), Dot(d, up), Dot(d, back)};
          h.view_axis = {Dot(h.axis, right), Dot(h.axis, up), Dot(h.axis, back)};
        }
      }
      std::lock_guard lock(g_held_mutex);
      g_held[g_held_next] = h, g_held_next = (g_held_next + 1) % 4;
    }
  }
  t_pose.mode = 0;
#if defined(BF_DEV_TOOLS)
  DevBones(base, first_bone, count);
  if (was && g_dev_skeletons.fetch_add(1) == 300) {
    std::string line;
    for (uint32_t i = 0; i < kSoldierBones; ++i)
      if (const uint32_t m = g_dev_composers[i].load()) line += fmt::format(" {}:{}", kNames[i], m);
    REXLOG_INFO("BF ctf pose: composers by bone (1 position and rotation, 2 a matrix):{}", line);
  }
#else
  (void)was;
#endif
}

}  // namespace bf1943::ctf

#if defined(BF_INTERNAL_TOOLS)
namespace bf1943 {
void TuneSettingToSave(const std::string& name, const std::string& value);  // fov.cpp: saved with the menu's settings
// The pause menu's flag hold sliders (game_menu_pause.inc HoldSliders): shown while the local player's first person
// carrying pose is on (posed within the last half second).
bool CtfHoldTuneShown() {
  const int64_t at = ctf::g_first_person_posed_at.load(std::memory_order_relaxed);
  const int64_t now = std::chrono::steady_clock::now().time_since_epoch().count();
  return at && now - at < std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::milliseconds(500)).count();
}
int CtfHoldTuneCount() { return ctf::kHoldCount; }
void CtfHoldTuneGet(double* v) {
  float h[ctf::kHoldCount];
  ctf::HoldNow(h);
  for (int i = 0; i < ctf::kHoldCount; ++i) v[i] = h[i];
}
void CtfHoldTuneSet(const double* v, bool reset) {
  std::string text;
  {
    std::lock_guard lock(ctf::g_hold_mutex);
    ctf::g_hold_read = true;
    for (int i = 0; i < ctf::kHoldCount; ++i) {
      ctf::g_hold[i] = reset ? ctf::kHoldDefault[i] : float(v[i]);
      if (!reset) text += fmt::format("{}{:.4f}", i ? "," : "", ctf::g_hold[i]);
    }
  }
  rex::cvar::SetFlagByName("bf_ctf_hold", text);
  TuneSettingToSave("bf_ctf_hold", text);
}
}  // namespace bf1943
#endif
