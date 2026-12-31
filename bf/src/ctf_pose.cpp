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
#include <native_x_renderer/native_x_renderer.h>  // PublishHeld, every build
#if defined(BF_INTERNAL_TOOLS)
#include <rex/cvar.h>
#endif

#include "comms.h"
#include "ctf.h"
#include "free_cam.h"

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
// The knuckles' joints (the hand's own axes from them: third person's grip).
constexpr int kRightMiddle1 = 97, kLeftMiddle1 = 98;
constexpr int kWeaponRoot0 = 8, kWeaponRoot1 = 9, kRightIndex1 = 99, kRightPinky1 = 106;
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
// Each finger joint's resting turn (local, rows), in kFingerTurn's order: the pose its turns were fitted on (the fit's
// skeleton dump). The fist is this and kFingerTurn's turns, whatever the game's animation holds the fingers in (the
// user, 14 Dec 2026, of a first person hand gone open and Japan's never closed: the game's own finger turns differ
// between the sides and over time, runs ctffus and ctffjp).
constexpr float kFingerRest[][9] = {
    {0.44216f, -0.22186f, 0.86906f, -0.01114f, 0.96749f, 0.25266f, -0.89687f, -0.12139f, 0.42532f},  // RightHandIndex1
    {0.81627f, -0.57366f, -0.06790f, 0.57701f, 0.81530f, 0.04849f, 0.02754f, -0.07876f, 0.99651f},  // RightHandIndex2
    {0.84208f, -0.53923f, 0.01177f, 0.53867f, 0.84190f, 0.03237f, -0.02736f, -0.02092f, 0.99941f},  // RightHandIndex3
    {0.14972f, -0.75253f, 0.64132f, -0.37120f, 0.55840f, 0.74189f, -0.91640f, -0.34913f, -0.19573f},  // RightHandMiddle1
    {0.39416f, -0.91901f, 0.00820f, 0.91856f, 0.39422f, 0.02890f, -0.02979f, -0.00386f, 0.99955f},  // RightHandMiddle2
    {0.80770f, -0.58839f, -0.03770f, 0.58898f, 0.80813f, 0.00585f, 0.02702f, -0.02693f, 0.99927f},  // RightHandMiddle3
    {0.21664f, -0.82790f, 0.51734f, -0.42970f, 0.39497f, 0.81201f, -0.87660f, -0.39822f, -0.27018f},  // RightHandRing1
    {0.32969f, -0.94076f, 0.07923f, 0.94400f, 0.32967f, -0.01370f, -0.01323f, 0.07931f, 0.99676f},  // RightHandRing2
    {0.83256f, -0.53480f, -0.14435f, 0.53644f, 0.84338f, -0.03062f, 0.13812f, -0.05194f, 0.98905f},  // RightHandRing3
    {0.34821f, -0.82011f, 0.45406f, -0.36869f, 0.32552f, 0.87069f, -0.86187f, -0.47060f, -0.18902f},  // RightHandPinky1
    {0.51138f, -0.85597f, 0.07616f, 0.85934f, 0.50991f, -0.03907f, -0.00539f, 0.08543f, 0.99633f},  // RightHandPinky2
    {0.69911f, -0.70869f, -0.09495f, 0.70555f, 0.70528f, -0.06917f, 0.11598f, -0.01863f, 0.99308f},  // RightHandPinky3
    {0.58827f, -0.56435f, 0.57919f, 0.71466f, 0.69797f, -0.04577f, -0.37842f, 0.44085f, 0.81391f},  // RightHandThumb1
    {0.70324f, -0.04085f, 0.70978f, 0.14088f, 0.98656f, -0.08280f, -0.69685f, 0.15822f, 0.69954f},  // RightHandThumb2
    {0.99886f, -0.04722f, -0.00736f, 0.04778f, 0.98289f, 0.17786f, -0.00116f, -0.17801f, 0.98403f},  // RightHandThumb3
    {0.15657f, 0.05199f, -0.98630f, -0.50092f, 0.86483f, -0.03393f, 0.85121f, 0.49937f, 0.16145f},  // LeftHandIndex1
    {0.97147f, -0.22737f, -0.06737f, 0.22517f, 0.97355f, -0.03879f, 0.07441f, 0.02251f, 0.99697f},  // LeftHandIndex2
    {0.98069f, -0.16491f, -0.10516f, 0.16476f, 0.98628f, -0.01015f, 0.10539f, -0.00738f, 0.99440f},  // LeftHandIndex3
    {0.06891f, 0.02230f, -0.99737f, -0.51995f, 0.85403f, -0.01683f, 0.85141f, 0.51974f, 0.07045f},  // LeftHandMiddle1
    {0.70805f, -0.70616f, -0.00108f, 0.70616f, 0.70805f, -0.00197f, 0.00215f, 0.00063f, 1.00000f},  // LeftHandMiddle2
    {0.75547f, -0.65518f, -0.00230f, 0.65518f, 0.75547f, -0.00229f, 0.00324f, 0.00022f, 0.99999f},  // LeftHandMiddle3
    {0.15004f, -0.18677f, -0.97088f, -0.62550f, 0.74255f, -0.23952f, 0.76566f, 0.64322f, -0.00541f},  // LeftHandRing1
    {0.63010f, -0.77646f, 0.00933f, 0.77548f, 0.62984f, 0.04408f, -0.04010f, -0.02054f, 0.99898f},  // LeftHandRing2
    {0.63889f, -0.76783f, 0.04751f, 0.76561f, 0.64066f, 0.05832f, -0.07522f, -0.00089f, 0.99717f},  // LeftHandRing3
    {0.37746f, -0.40421f, -0.83315f, -0.55178f, 0.62436f, -0.55291f, 0.74368f, 0.66842f, 0.01264f},  // LeftHandPinky1
    {0.55924f, -0.82898f, 0.00673f, 0.82648f, 0.55815f, 0.07350f, -0.06469f, -0.03554f, 0.99727f},  // LeftHandPinky2
    {0.92472f, -0.35754f, 0.13060f, 0.36143f, 0.93237f, -0.00665f, -0.11939f, 0.05335f, 0.99141f},  // LeftHandPinky3
    {0.48190f, -0.17165f, -0.85925f, 0.22831f, 0.97135f, -0.06600f, 0.84596f, -0.16437f, 0.50728f},  // LeftHandThumb1
    {0.99401f, 0.01526f, -0.10823f, -0.01254f, 0.99959f, 0.02577f, 0.10857f, -0.02426f, 0.99379f},  // LeftHandThumb2
    {0.89341f, 0.26960f, 0.35936f, -0.32545f, 0.93982f, 0.10402f, -0.30969f, -0.20989f, 0.92738f},  // LeftHandThumb3
};
static_assert(sizeof(kFingerRest) / sizeof(kFingerRest[0]) == sizeof(kFingerTurn) / sizeof(kFingerTurn[0]));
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
// Third person (the user, 14 Dec 2026: "it should match closely to the holding position of the first person view"):
// the same hold from his eyes in his own axes (the pole 44 degrees right of up, its foot off the ground); the left
// elbow pushed out from the body (it clipped into his chest, run ctf3p5).
constexpr int kEyes = 29;
// The left upper arm the same way: hanging, a little out and back (its elbow's hint, from the shoulder; from the eyes
// it came out contorted, run ctf3p18).
constexpr float kThirdLeftUpperArm[3] = {-0.25f, -0.95f, -0.10f};
// The right arm (the user, 14 Dec 2026: "the shoulder is relaxed and the arm is bent 90 degrees at the elbow, squaring
// the forearm with the flag pole"): the upper arm hanging at his side, a little forward and out, the forearm square
// to it, forward and up to the fist (directions: right, up, forward); the pole then turned square to the forearm.
constexpr float kThirdUpperArm[3] = {0.12f, -0.95f, 0.22f};
constexpr float kThirdForeArm[3] = {-0.25f, 0.40f, 0.85f};
// The pole's foot this far below the fist (first person kHoldAlong, 1.29 m): its model reaches 0.65 m past it, which
// first person leaves off screen and third person put on the ground (run ctf3p9). Then (the user, 14 Dec 2026, with
// reference shots of a two-handed carry: "shift the hand hold further down, just above the square base"): the right
// fist at his right shoulder, the left lower across the belly just above the pole's square base, its foot at the hip.
constexpr float kThirdAlong = 0.40f;  // (at 0.05 the left hand held the square base itself: run ctf3p16)
// (The pole flatter than first person's 44 degrees: 55 from up, past his right shoulder, not across his face: run ctf3p13.)
constexpr float kThirdLeanRight = 1.43f;
constexpr float kThirdLeftBelow = 0.50f;                 // the left hand this far down the pole from the right (m)
// (kHoldAlong: 1.29 put the flag's cloth over the fist once it hung lower on the pole, kHeldFlagDrop; the user, 14 Dec
// 2026: "fix the pole grip position down", the cloth's foot partly in view at the top right.)
constexpr float kHoldDefault[kHoldCount] = {0.118f, -0.087f, 0.416f, 0.964f, 0.014f, 0.0f, 0.246f, 0.93f, 0, 0, 0};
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
  V3 left_fix3{};  // third person: the same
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
  V3 moved;                   // how far the root moved since this skeleton's last update (its bones are still there)
  float hold[kHoldCount];     // the hold's values (HoldNow)
  V3 sway;                    // the hands' sway now (Sway): along right, up, forward (m)
  float tilt_right = 0, tilt_fwd = 0;  // and the pole's, added to its lean
  M3 game_world[kSoldierBones];  // the game's own world turn of the bones we swing (for their children's)
};
thread_local Posing t_pose;

// Each skeleton's weight, eased in and out (by its first bone's address).
struct Ease {
  float weight = 0;
  std::chrono::steady_clock::time_point at{};
  V3 root{};          // the root at its last update (its bones still hold that update's places)
  bool have_root = false;
  // The sway's (Sway): his speed over the ground (eased), the stride's phase, the clock, the hands' lag behind the
  // view's turns and the view's last forward.
  int mode = 0;  // its last pose's (1 first person, 2 a carrier seen)
  bool said = false;  // (its log: posed or let go)
  float speed = 0, phase = 0, clock = 0;
  V3 lag{}, last_fwd{};
  bool have_fwd = false;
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
  // Each flag's carrier's soldier, where he is now (NoteCarrierBody): the host's place for him trails him by up to 3 m
  // while he runs, and the pose let go of him for a moment (run ctfsway4).
  V3 body[2];
  std::chrono::steady_clock::time_point body_at[2]{};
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

}  // namespace

void NoteCarrierBody(int team, const float pos[3]) {
  if (team < 1 || team > 2) return;
  std::lock_guard lock(g_carriers.mutex);
  g_carriers.body[team - 1] = {pos[0], pos[1], pos[2]};
  g_carriers.body_at[team - 1] = std::chrono::steady_clock::now();
}

namespace {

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
  int team[2] = {0, 0};
  bool local = false;
  if (v.on)
    for (const Flag& f : v.flags) {
      if (f.state != kCarried || f.carrier_seated) continue;
      // The local carrier: first person, but while the admin's free camera flies (free_cam.cpp) the game draws his whole
      // body and the view is not his, so he is posed as another carrier is (a first person flag hung before the free
      // camera, run ctfsway2).
      if (comms::IsMe(f.carrier_name) && !freecam::Active()) {
        local = true;
        continue;
      }
      team[n] = f.team, pos[n++] = {f.pos[0], f.pos[1], f.pos[2]};
    }
  std::lock_guard lock(g_carriers.mutex);
  g_carriers.n = n, g_carriers.local = local, g_carriers.on = v.on;
  for (int i = 0; i < n; ++i) {
    g_carriers.pos[i] = pos[i];
    const int t = team[i] - 1;
    if (t >= 0 && t < 2 && now - g_carriers.body_at[t] < std::chrono::milliseconds(300) &&
        Len(g_carriers.body[t] - pos[i]) < 6.0f)
      g_carriers.pos[i] = g_carriers.body[t];
  }
}

// The targets in the skeleton's frame (metres along right, up, forward from its origin).
void SetTargets(Posing& p, uint8_t* base, uint32_t first) {
  HoldNow(p.hold);
  auto bone = [&](int k) { return LoadV3(base, first + k * 64 + 48) + p.moved; };
  if (p.mode == 2) {
    // Third person: square to his chest, not his feet (the user, 14 Dec 2026: "The standing character has a
    // bladed-stance, so the flag would be held a bit more in line with the chest"): right along his shoulders.
    V3 r = bone(kRightArm) - bone(kLeftArm);
    r = r - p.up * Dot(r, p.up);
    if (Len(r) > 0.05f) p.right = Norm(r), p.fwd = Cross(p.up, p.right);
  }
  auto at = [&](V3 o, float r, float u, float f) { return o + p.right * r + p.up * u + p.fwd * f; };
  // From the eye: first person the camera, third person his eyes (as the last update left them, moved on with the root).
  const V3 eye = p.mode == 1 ? p.origin : LoadV3(base, first + kEyes * 64 + 48) + p.moved;
  p.pole = Norm(p.up + p.right * (p.mode == 1 ? p.hold[kHoldLeanRight] : kThirdLeanRight) + p.fwd * p.hold[kHoldLeanForward]);
  if (p.mode == 1) {
    p.hand[0] = at(eye, p.hold[kHoldHandRight], p.hold[kHoldHandUp], p.hold[kHoldHandForward]);  // kHoldDefault
    p.elbow[0] = at(eye, 0.45f, -0.70f, 0.0f);  // a hint: which way the elbow bends
  } else {  // third person: the right arm bent square from a relaxed shoulder (kThirdUpperArm)
    const float upper = Len(bone(kRightForeArm) - bone(kRightArm)), lower = Len(bone(kRightHand) - bone(kRightForeArm));
    const V3 u = Norm(p.right * kThirdUpperArm[0] + p.up * kThirdUpperArm[1] + p.fwd * kThirdUpperArm[2]);
    V3 w = p.right * kThirdForeArm[0] + p.up * kThirdForeArm[1] + p.fwd * kThirdForeArm[2];
    w = Norm(w - u * Dot(w, u));
    p.elbow[0] = bone(kRightArm) + u * upper;
    p.hand[0] = p.elbow[0] + w * lower;
    p.pole = Norm(p.pole - w * Dot(p.pole, w));
  }
  // The sway (Sway): the right hand moved, the pole rocked; the left hand follows on the pole.
  p.hand[0] = p.hand[0] + p.right * p.sway.x + p.up * p.sway.y + p.fwd * p.sway.z;
  p.pole = Norm(p.pole + p.right * p.tilt_right + p.fwd * p.tilt_fwd);
  // The left hand on the pole below the right, closed on it (Learnt::left_fix, left_fix3).
  V3 fix;
  {
    std::lock_guard lock(g_learnt.mutex);
    fix = p.mode == 1 ? g_learnt.left_fix : g_learnt.left_fix3;
  }
  const V3 across = Norm(Cross(p.fwd, p.pole)), third = Cross(p.pole, across);  // the pole's frame (kRightTurn)
  p.hand[1] = p.hand[0] - p.pole * (p.mode == 1 ? p.hold[kHoldLeftBelow] : kThirdLeftBelow) + across * kLeftAcross[0] + third * kLeftAcross[1] +
              p.right * fix.x + p.up * fix.y + p.fwd * fix.z;
  if (p.mode == 1) {
    p.elbow[1] = at(eye, -0.10f, -0.80f, 0.10f);
  } else {
    const float upper = Len(bone(kLeftForeArm) - bone(kLeftArm));
    p.elbow[1] = bone(kLeftArm) + Norm(p.right * kThirdLeftUpperArm[0] + p.up * kThirdLeftUpperArm[1] +
                                       p.fwd * kThirdLeftUpperArm[2]) * upper;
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

// The hold's motion (the user, 14 Dec 2026: "idle sway and what it looks like in movement"): standing, a slow breath
// (the hands up and down a few millimetres, the pole rocking a little); walking, a bob at each step and a sway from
// side to side at each stride, as far as his speed, the pole swaying with it; first person, the hands also lag a little
// behind the view's turns and come back. In right, up, forward and the pole's lean; e is the skeleton's state, dt the
// time since its last update, moved how far its root went. BF_DEV_CTF_SWAY=<scale> (tests: 0 none, 1 as here).
void Sway(Posing& p, Ease& e, float dt, V3 moved) {
  constexpr float kTau = 6.2831853f;
  const V3 flat{moved.x, 0, moved.z};
  const float speed = dt > 1e-3f ? std::min(8.0f, Len(flat) / dt) : e.speed;
  e.speed += (speed - e.speed) * std::min(1.0f, dt / 0.15f);
  e.clock = std::fmod(e.clock + dt, 1000.0f);
  // A stride (two steps) about 1.6 m at a walk, longer as he goes faster; the bob is at each step.
  const float stride_hz = std::min(2.2f, e.speed / (1.3f + 0.12f * e.speed));
  e.phase = std::fmod(e.phase + kTau * stride_hz * dt, kTau);
  float walk = std::clamp(e.speed / 3.0f, 0.0f, 1.0f);
  walk = walk * walk * (3 - 2 * walk);
  const float t = e.clock, f = e.phase, idle = 1 - walk;
  const float third = p.mode == 1 ? 1.0f : 0.5f;  // (third person: his body's own walk moves the shoulders already)
  V3 s{idle * 0.003f * std::sin(kTau * 0.11f * t + 0.7f) + walk * 0.010f * std::sin(f),
       idle * 0.004f * std::sin(kTau * 0.22f * t) + walk * 0.012f * std::sin(2 * f),
       idle * 0.002f * std::sin(kTau * 0.22f * t + 1.3f) + walk * 0.004f * std::sin(2 * f + 0.5f)};
  s = s * third;
  float tilt_right = idle * 0.012f * std::sin(kTau * 0.11f * t) + walk * 0.035f * std::sin(f);
  float tilt_fwd = idle * 0.006f * std::sin(kTau * 0.22f * t + 0.4f) + walk * 0.020f * std::sin(2 * f);
  // First person: the hands behind the view's turn (2 cm at a turn of a radian a second, 3.5 at most), eased.
  V3 lag_to{};
  if (p.mode == 1 && e.have_fwd && dt > 1e-3f) {
    const V3 d = p.fwd - e.last_fwd;
    lag_to = {std::clamp(-Dot(d, p.right) / dt * 0.02f, -0.035f, 0.035f),
              std::clamp(-Dot(d, p.up) / dt * 0.02f, -0.035f, 0.035f), 0};
  }
  e.last_fwd = p.fwd, e.have_fwd = p.mode == 1;
  e.lag = e.lag + (lag_to - e.lag) * std::min(1.0f, dt / 0.10f);
  s = s + e.lag;
  tilt_right += e.lag.x * 0.8f;
  static const float scale = [] {
#if defined(BF_DEV_TOOLS)
    const char* v = std::getenv("BF_DEV_CTF_SWAY");
    if (v && *v) return float(std::atof(v));
#endif
    return 1.0f;
  }();
  p.sway = s * scale, p.tilt_right = tilt_right * scale, p.tilt_fwd = tilt_fwd * scale;
}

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
  // A carrier's place is the host's, a little behind his body while he runs (about a metre: the pole was left standing
  // by him, the user, 14 Dec 2026: "One of your shots doesn't have the pole in the hands"). A body already posed keeps
  // its pose within 3 m; a new one is taken within 1.3 m.
  bool was_posed = false;
  {
    std::lock_guard lock(g_ease_mutex);
    const auto it = g_ease.find(first_bone);
    was_posed = it != g_ease.end() && it->second.weight > 0 && it->second.mode == 2 && it->second.have_root &&
                Len(it->second.root - root_pos) < 2.0f;
  }
  const float reach = was_posed ? 3.0f : 1.3f;
  if (on) {
    std::lock_guard lock(g_carriers.mutex);
    // The local carrier on foot: his first person skeleton (its root within 2.5 m of the eye).
    // Ours: the player's own skeleton stands under the eye, to 7 cm (run ctf-bones, 30 Dec 2026), and no other body gets that
    // near. So a team mate beside the player with the flag is no longer posed by the player's view, and the player's own arms
    // are never a carrier seen: their weapon was gone while another carrier was within 1.3 m, until he was 3 m away.
    const float side = std::hypot(root_pos.x - cam.x, root_pos.z - cam.z);
    const bool own = have_cam && OnFoot() && side < 0.6f && Len(root_pos - cam) < 2.5f;
    if (g_carriers.local && own) mode = 1;
    // (While the free camera flies the first person arms still follow the view: never a carrier seen, run ctfsway3.)
    const bool arms = own || (freecam::Active() && have_cam && Len(root_pos - cam) < 2.5f);
    for (int i = 0; i < g_carriers.n && !mode && !arms; ++i) {
      const V3 d = root_pos - g_carriers.pos[i];
      if (d.x * d.x + d.z * d.z < reach * reach && std::abs(d.y) < 2.5f) mode = 2;
    }
  }
  // Eased in over 0.25 s, out over 0.2.
  float weight = 0, dt = 0;
  V3 moved{};
  {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard lock(g_ease_mutex);
    Ease& e = g_ease[first_bone];
    if (e.have_root && Len(root_pos - e.root) < 2.0f) moved = root_pos - e.root;
    e.root = root_pos, e.have_root = true;
    if (mode) e.mode = mode;
    dt = e.at == std::chrono::steady_clock::time_point{}
             ? 0.0f
             : std::min(0.1f, std::chrono::duration<float>(now - e.at).count());
    e.at = now;
    e.weight = mode ? std::min(1.0f, e.weight + dt / 0.25f) : std::max(0.0f, e.weight - dt / 0.2f);
    weight = e.weight;
    if (e.said != (mode != 0) && (e.said = mode != 0, true))
      REXLOG_INFO("BF ctf pose: skeleton {:08X} {} ({})", first_bone, mode ? "posed: holding the flag" : "let go",
                  mode == 1 ? "the local carrier, first person" : mode == 2 ? "a carrier seen" : "no carrier");
    if (g_ease.size() > 256) g_ease.clear();  // (skeletons come and go)
  }
  if (!mode && weight <= 0) return;
  Posing& p = t_pose;
  p.mode = mode ? mode : 2, p.weight = weight, p.root = root_pos, p.moved = moved;
  if (p.mode == 1) {
    p.origin = cam, p.right = Norm(right), p.fwd = Norm(back * -1.0f), p.up = Norm(Cross(back, right));
  } else {
    const M3 r = Orthonormal(LoadM3(base, root));  // rows right, up, forward (Frostbite's)
    p.origin = root_pos, p.right = r.r[0], p.up = {0, 1, 0}, p.fwd = Norm(Cross(r.r[0], p.up) * -1.0f);
    if (Dot(p.fwd, r.r[2]) < 0) p.fwd = p.fwd * -1.0f;
    // His right as the camera's is to its forward and up (the root's first row can be his left: the pole leaned to
    // his left while first person it leans right, run ctf3p9).
    p.right = Norm(Cross(p.fwd, p.up));
  }
  {
    std::lock_guard lock(g_ease_mutex);
    Sway(p, g_ease[first_bone], dt, moved);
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
  // Learn the arm bones' offsets (the same in every soldier), and the knuckles' (third person's grip).
  if (i == kRightForeArm || i == kRightHand || i == kLeftForeArm || i == kLeftHand || i == kRightArmRoll ||
      i == kRightForeArmRoll || i == kLeftArmRoll || i == kLeftForeArmRoll || i == kRightMiddle1 || i == kLeftMiddle1 ||
      i == kRightIndex1 || i == kLeftIndex1 || i == kRightPinky1 || i == kLeftPinky1) {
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
  constexpr int kFingerJoints = int(sizeof(kFingerTurn) / sizeof(kFingerTurn[0]));
  for (int k = 0; k < kFingerJoints; ++k) {
    const FingerTurn& c = kFingerTurn[k];
    if (c.bone != i) continue;
    const uint32_t slot = Slot();
    if (!slot) return false;
    Quat q{BeF(base + rotation), BeF(base + rotation + 4), BeF(base + rotation + 8), BeF(base + rotation + 12)};
#if defined(BF_DEV_TOOLS)
    const Quat q_in = q;
#endif
    // The fist: the resting turn and the fitted turns. Third person's left hand is the right's, mirrored (the user,
    // 14 Dec 2026: "Just mirror the grip from the right hand and ensure it's around the pole"): the two hands' axes are
    // each other's with z turned over (their knuckles' places, the fit's dump), so a turn x, y, z, w is -x, -y, z, w.
    const bool mirrored = c.left && p.mode != 1;
    const int from = mirrored ? k - kFingerJoints / 2 : k;  // the right's same joint (kFingerTurn: the right's first)
    const FingerTurn& t = kFingerTurn[from];
    M3 rest;
    for (int r = 0; r < 3; ++r) rest.r[r] = {kFingerRest[from][3 * r], kFingerRest[from][3 * r + 1], kFingerRest[from][3 * r + 2]};
    const float curl = t.z + (t.thumb ? 0.0f : p.hold[kHoldCurl1 + t.joint]);
    Quat fist = Mul(Mul(Mul(ToQuat(rest), AxisAngle(2, curl)), AxisAngle(1, t.y)), AxisAngle(0, t.x));
    if (mirrored) fist = {-fist.x, -fist.y, fist.z, fist.w};
    q = Nlerp(q, fist, p.weight);
#if defined(BF_DEV_TOOLS)
    // BF_DEV_CTF_FINGERS (the grip on another soldier's arms): each finger joint's local turn, as the game gave it and
    // as we leave it, every 4 s in each view.
    if (static const bool fingers = std::getenv("BF_DEV_CTF_FINGERS") != nullptr; fingers && p.weight >= 0.99f) {
      static std::chrono::steady_clock::time_point said[2][kSoldierBones];
      auto& at = said[p.mode == 1 ? 0 : 1][i];
      if (std::chrono::steady_clock::now() - at > std::chrono::seconds(4)) {
        at = std::chrono::steady_clock::now();
        REXLOG_INFO("BF ctf pose: finger {} {} in {:.4f} {:.4f} {:.4f} {:.4f} out {:.4f} {:.4f} {:.4f} {:.4f}",
                    p.mode == 1 ? "fp" : "3p", i, q_in.x, q_in.y, q_in.z, q_in.w, q.x, q.y, q.z, q.w);
      }
    }
#endif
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
  V3 fore_off, hand_off;
  {
    std::lock_guard lock(g_learnt.mutex);
    if (!g_learnt.have[fore] || !g_learnt.have[hand] || !g_learnt.have[arm_roll] || !g_learnt.have[fore_roll])
      return false;
    // Each segment through its twist bone, which lies on its line (run ctffing6: with the twist bone's offset alone
    // the arm counted half its length, so it reached out straight for any target past 0.28 m).
    fore_off = g_learnt.child[arm_roll] + g_learnt.child[fore];
    hand_off = g_learnt.child[fore_roll] + g_learnt.child[hand];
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
  } else if (p.mode == 2) {
    // Third person (the user, 14 Dec 2026, with reference shots of a two-handed carry: "fix the wrists arms to match
    // closer"): a fist round the pole, the wrist straight: the hand's length (its joint to the middle knuckle) on
    // the forearm's line, its knuckles' line (little finger to index) along the pole, the index toward the flag.
    V3 len, row;
    {
      std::lock_guard lock(g_learnt.mutex);
      const int mid = right_side ? kRightMiddle1 : kLeftMiddle1, ix = right_side ? kRightIndex1 : kLeftIndex1,
                pk = right_side ? kRightPinky1 : kLeftPinky1;
      if (!g_learnt.have[mid] || !g_learnt.have[ix] || !g_learnt.have[pk]) return false;
      len = g_learnt.child[mid], row = g_learnt.child[ix] - g_learnt.child[pk];
    }
    const V3 k = Norm(row), l = Norm(len - k * Dot(len, k)), n = Cross(k, l);  // the hand's own
    const V3 fore = here - t_elbow[side];
    const V3 wk = p.pole, wl = Norm(fore - wk * Dot(fore, wk)), wn = Cross(wk, wl);  // the same in the world
    M3 world;
    for (int r = 0; r < 3; ++r) {
      const float kr = r == 0 ? k.x : r == 1 ? k.y : k.z, lr = r == 0 ? l.x : r == 1 ? l.y : l.z,
                  nr = r == 0 ? n.x : r == 1 ? n.y : n.z;
      world.r[r] = wk * kr + wl * lr + wn * nr;
    }
    M3 inv;
    if (!Inverse(parent_full, inv)) return false;
    ours = ToQuat(Orthonormal(Mul(world, inv)));
  } else {  // the hand, first person: turned as the reference's in the pole's frame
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
  float best_d = 3.0f;  // (only posed bodies hold one; the host's place trails a runner, SkeletonBegin)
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
      // The left fist pulled onto the pole's line, a little each frame (its target moved by what it missed).
      if (p.weight >= 0.99f) {
        const V3 grip = p.mode == 1 ? V3{kLeftGrip[0], kLeftGrip[1], kLeftGrip[2]}
                                    : V3{kRightGrip[0], kRightGrip[1], -kRightGrip[2]};  // (the right's, mirrored)
        const V3 left = RowMul(grip, LoadM3(base, first_bone + kLeftHand * 64)) +
                        LoadV3(base, first_bone + kLeftHand * 64 + 48);
        const V3 on = fist + p.pole * Dot(left - fist, p.pole);
        const V3 miss = on - left;
        std::lock_guard lock(g_learnt.mutex);
        V3& fix = p.mode == 1 ? g_learnt.left_fix : g_learnt.left_fix3;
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
      Held h{p.root, fist - p.pole * (p.mode == 1 ? p.hold[kHoldAlong] : kThirdAlong), p.pole, std::chrono::steady_clock::now(),
             true};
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
