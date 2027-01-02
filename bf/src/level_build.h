// Building a level archive from the player's own game files (custom maps, custom_maps.cpp): the Frostbite 1 archive
// (.fbrb) read and written, the binary dbx written back, a level partition's instances found, copied and added, and
// what a copied object needs brought from the level that has it.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "dbx_tree.h"

namespace bf1943::lvl {

using dbx::Node;

std::string Lower(std::string s);
std::string Upper(std::string s);
bool ReadAll(const std::filesystem::path& p, std::vector<uint8_t>& out);

// ---- the archive: "FbRB", u32 header size, the header (gzip): version 2, the strings, the entry count, per entry
// name, flags 0x10000, data offset, size, size, type; then a byte (1: the data is gzip) and the data's size; the data.
struct Entry {
  std::string name, type;
  uint32_t offset = 0, size = 0;
};
struct Archive {
  std::vector<Entry> entries;
  std::vector<uint8_t> data;
  std::unordered_map<std::string, size_t> by;  // lower case name -> entry
  bool Load(const std::filesystem::path& path, bool want_data = true);
  const Entry* Find(const std::string& lower) const;
  std::vector<uint8_t> Bytes(const Entry& e) const;
  std::vector<uint8_t> Bytes(const std::string& lower) const;  // empty when missing
};
struct OutEntry {
  std::string name, type;
  std::vector<uint8_t> bytes;
};
// Written gzip (the game reads a stored level archive wrong), through a temporary file.
// Ours: `pieces`: packed side by side, in other bytes that unpack to the same. A program that can give an archive to the game out
// of its memory keeps there what the disk does not take (bf/reborn/level_making.h), and every reader of ours finds it there.
bool WriteArchive(const std::filesystem::path& path, const std::vector<OutEntry>& entries, bool pieces = false);

// ---- the binary dbx
bool ParseDbx(const std::vector<uint8_t>& d, std::vector<Node>& roots);
std::vector<uint8_t> WriteDbx(const std::vector<Node>& roots);

// ---- nodes
std::string AttrOr(const Node& n, const char* k);
void SetAttr(Node& n, const char* k, const std::string& v);
Node* Field(Node& n, const char* name);
std::string RefOf(const Node& n, const char* name);  // lower case
std::string TextOf(const Node& n, const char* name);
bool IntOf(const Node& n, const char* name, int32_t& out);
void SetText(Node& n, const char* name, const std::string& v);
void SetInt(Node& n, const char* name, int32_t v);
void SetFloat(Node& n, const char* name, float v);
void SetByte(Node& n, const char* name, bool v);
void SetRef(Node& n, const char* name, const std::string& r);
Node Item(const std::string& ref);
void SetItems(Node& n, const char* name, const std::vector<std::string>& refs);
using Tf = std::array<double, 16>;  // rows: right, up, forward, position (the fourth column unused)
Tf GetTf(const Node& n);
void SetTf(Node& n, const Tf& m);
Tf TfAt(double x, double y, double z);
// Yaw, pitch and roll in degrees (yaw about up, from +z towards +x; pitch about right; roll about forward).
Tf TfEuler(double x, double y, double z, double yaw, double pitch, double roll);
// An instance id of ours: two FNV-1a 64 bit hashes of "<space>/<label>", as a guid.
std::string Guid(const std::string& space, const std::string& label);
std::string IdOf(const Node& n);  // lower case

// A partition: its instances by id (pointers stay good: the list is reserved before any is added).
struct Partition {
  std::vector<Node> roots;
  Node* part = nullptr;
  Node* level = nullptr;  // its GameSharedResources.LevelData, if any
  std::unordered_map<std::string, size_t> by;  // lower case id -> index in part->children
  bool Load(const std::vector<uint8_t>& d);
  Node* Get(const std::string& id);
  Node* FindPrefix(const std::string& prefix);  // the one instance whose id starts so (null: none or several)
  std::vector<Node*> OfType(const std::string& suffix);
  Node* Add(Node n, bool in_objects = true);  // in_objects: listed in the level's Objects
  std::vector<Node>& Connections();
};

// Coral Sea's physics material grid with the materials only `other` has, and their pairs. `refs` gets the partitions
// the added ones refer to (their effects and sounds).
bool MergeMaterials(const std::vector<uint8_t>& base, const std::vector<uint8_t>& other, std::vector<uint8_t>& out,
                    std::vector<std::string>& refs);

// The partitions (and their resources) a list of partitions needs from `src` that `have` does not hold, in name order.
std::vector<std::string> Closure(const Archive& src, const std::unordered_set<std::string>& have,
                                 std::vector<std::string> todo);

// The four levels a custom map may start from or take objects from: folder, main partition, display name.
struct BaseLevel {
  const char* folder;     // "wake_island_s"
  const char* level;      // "Levels/Wake_island_s"
  const char* title;      // "Wake Island"
};
const std::vector<BaseLevel>& BaseLevels();
const BaseLevel* FindBaseLevel(const std::string& folder);

}  // namespace bf1943::lvl
