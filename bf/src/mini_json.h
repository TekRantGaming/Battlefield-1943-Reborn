// A small JSON reader and writer for the map editor's control socket (editor_agent.cpp): objects, arrays, strings,
// numbers, true, false, null. Strict and bounded: input over kMaxBytes or nested deeper than kMaxDepth is refused.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bf1943::json {

struct Value {
  enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };
  Type type = Type::kNull;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Value> a;
  std::vector<std::pair<std::string, Value>> o;  // in order

  Value() = default;
  Value(std::nullptr_t) {}
  Value(bool v) : type(Type::kBool), b(v) {}
  Value(int v) : type(Type::kNumber), n(v) {}
  Value(int64_t v) : type(Type::kNumber), n(double(v)) {}
  Value(size_t v) : type(Type::kNumber), n(double(v)) {}
  Value(double v) : type(Type::kNumber), n(v) {}
  Value(const char* v) : type(Type::kString), s(v) {}
  Value(std::string v) : type(Type::kString), s(std::move(v)) {}
  static Value Array() {
    Value v;
    v.type = Type::kArray;
    return v;
  }
  static Value Object() {
    Value v;
    v.type = Type::kObject;
    return v;
  }

  bool IsNull() const { return type == Type::kNull; }
  bool IsNumber() const { return type == Type::kNumber; }
  bool IsString() const { return type == Type::kString; }
  bool IsArray() const { return type == Type::kArray; }
  bool IsObject() const { return type == Type::kObject; }
  bool IsBool() const { return type == Type::kBool; }

  const Value* Find(const std::string& k) const {
    if (type != Type::kObject) return nullptr;
    for (const auto& [key, v] : o)
      if (key == k) return &v;
    return nullptr;
  }
  Value& Set(const std::string& k, Value v) {
    type = Type::kObject;
    for (auto& [key, old] : o)
      if (key == k) return old = std::move(v);
    o.emplace_back(k, std::move(v));
    return o.back().second;
  }
  Value& Push(Value v) {
    type = Type::kArray;
    a.push_back(std::move(v));
    return a.back();
  }
  // Typed reads with a default when missing or of another type.
  double Num(const std::string& k, double def = 0) const {
    const Value* v = Find(k);
    return v && v->IsNumber() ? v->n : def;
  }
  std::string Str(const std::string& k, const std::string& def = {}) const {
    const Value* v = Find(k);
    return v && v->IsString() ? v->s : def;
  }
  bool Bool(const std::string& k, bool def = false) const {
    const Value* v = Find(k);
    return v && v->IsBool() ? v->b : def;
  }
  bool Has(const std::string& k) const { return Find(k) != nullptr; }
};

constexpr size_t kMaxBytes = 4 << 20;
constexpr int kMaxDepth = 32;

namespace detail {
struct Reader {
  const std::string& t;
  size_t i = 0;
  std::string err;
  void Ws() {
    while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r')) ++i;
  }
  bool Fail(const char* why) {
    if (err.empty()) err = std::string(why) + " at " + std::to_string(i);
    return false;
  }
  bool Lit(const char* w) {
    size_t k = 0;
    while (w[k]) {
      if (i + k >= t.size() || t[i + k] != w[k]) return Fail("bad literal");
      ++k;
    }
    i += k;
    return true;
  }
  static void Utf8(std::string& out, uint32_t c) {
    if (c < 0x80) {
      out += char(c);
    } else if (c < 0x800) {
      out += char(0xC0 | (c >> 6)), out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += char(0xE0 | (c >> 12)), out += char(0x80 | ((c >> 6) & 0x3F)), out += char(0x80 | (c & 0x3F));
    } else {
      out += char(0xF0 | (c >> 18)), out += char(0x80 | ((c >> 12) & 0x3F)), out += char(0x80 | ((c >> 6) & 0x3F));
      out += char(0x80 | (c & 0x3F));
    }
  }
  bool Hex4(uint32_t& c) {
    if (i + 4 > t.size()) return Fail("short escape");
    c = 0;
    for (int k = 0; k < 4; ++k) {
      const char h = t[i++];
      c <<= 4;
      if (h >= '0' && h <= '9') c |= uint32_t(h - '0');
      else if (h >= 'a' && h <= 'f') c |= uint32_t(h - 'a' + 10);
      else if (h >= 'A' && h <= 'F') c |= uint32_t(h - 'A' + 10);
      else return Fail("bad escape");
    }
    return true;
  }
  bool Str(std::string& out) {
    if (t[i] != '"') return Fail("string expected");
    ++i;
    while (i < t.size()) {
      const char c = t[i++];
      if (c == '"') return true;
      if (static_cast<unsigned char>(c) < 0x20) return Fail("control character in a string");
      if (c != '\\') {
        out += c;
        continue;
      }
      if (i >= t.size()) break;
      const char e = t[i++];
      switch (e) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          uint32_t c1;
          if (!Hex4(c1)) return false;
          if (c1 >= 0xD800 && c1 < 0xDC00 && i + 1 < t.size() && t[i] == '\\' && t[i + 1] == 'u') {
            i += 2;
            uint32_t c2;
            if (!Hex4(c2)) return false;
            c1 = 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00);
          }
          Utf8(out, c1);
          break;
        }
        default: return Fail("bad escape");
      }
    }
    return Fail("unterminated string");
  }
  bool Val(Value& v, int depth) {
    if (depth > kMaxDepth) return Fail("nested too deep");
    Ws();
    if (i >= t.size()) return Fail("value expected");
    const char c = t[i];
    if (c == '{') {
      v = Value::Object();
      ++i;
      Ws();
      if (i < t.size() && t[i] == '}') return ++i, true;
      for (;;) {
        Ws();
        std::string k;
        if (i >= t.size() || !Str(k)) return Fail("key expected");
        Ws();
        if (i >= t.size() || t[i] != ':') return Fail("':' expected");
        ++i;
        Value x;
        if (!Val(x, depth + 1)) return false;
        v.o.emplace_back(std::move(k), std::move(x));
        Ws();
        if (i < t.size() && t[i] == ',') {
          ++i;
          continue;
        }
        if (i < t.size() && t[i] == '}') return ++i, true;
        return Fail("',' or '}' expected");
      }
    }
    if (c == '[') {
      v = Value::Array();
      ++i;
      Ws();
      if (i < t.size() && t[i] == ']') return ++i, true;
      for (;;) {
        Value x;
        if (!Val(x, depth + 1)) return false;
        v.a.push_back(std::move(x));
        Ws();
        if (i < t.size() && t[i] == ',') {
          ++i;
          continue;
        }
        if (i < t.size() && t[i] == ']') return ++i, true;
        return Fail("',' or ']' expected");
      }
    }
    if (c == '"') {
      v = Value(std::string());
      return Str(v.s);
    }
    if (c == 't') return v = Value(true), Lit("true");
    if (c == 'f') return v = Value(false), Lit("false");
    if (c == 'n') return v = Value(), Lit("null");
    const size_t start = i;
    if (t[i] == '-') ++i;
    while (i < t.size() && ((t[i] >= '0' && t[i] <= '9') || t[i] == '.' || t[i] == 'e' || t[i] == 'E' || t[i] == '+' ||
                            t[i] == '-'))
      ++i;
    if (i == start) return Fail("unexpected character");
    char* end = nullptr;
    const std::string num = t.substr(start, i - start);
    const double d = std::strtod(num.c_str(), &end);
    if (!end || *end || !std::isfinite(d)) return Fail("bad number");
    v = Value(d);
    return true;
  }
};

inline void Quote(std::string& out, const std::string& s) {
  out += '"';
  for (const char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char b[8];
          std::snprintf(b, sizeof(b), "\\u%04x", unsigned(c));
          out += b;
        } else {
          out += c;
        }
    }
  }
  out += '"';
}
}  // namespace detail

inline bool Parse(const std::string& text, Value& out, std::string* why = nullptr) {
  if (text.size() > kMaxBytes) {
    if (why) *why = "too long";
    return false;
  }
  detail::Reader r{text};
  if (!r.Val(out, 0)) {
    if (why) *why = r.err;
    return false;
  }
  r.Ws();
  if (r.i != text.size()) {
    if (why) *why = "text after the value";
    return false;
  }
  return true;
}

inline void Dump(const Value& v, std::string& out) {
  switch (v.type) {
    case Value::Type::kNull: out += "null"; break;
    case Value::Type::kBool: out += v.b ? "true" : "false"; break;
    case Value::Type::kNumber: {
      if (!std::isfinite(v.n)) {
        out += "null";
      } else if (v.n == std::floor(v.n) && std::fabs(v.n) < 1e15) {
        out += std::to_string(int64_t(v.n));
      } else {
        char b[32];
        std::snprintf(b, sizeof(b), "%.9g", v.n);
        out += b;
      }
      break;
    }
    case Value::Type::kString: detail::Quote(out, v.s); break;
    case Value::Type::kArray:
      out += '[';
      for (size_t k = 0; k < v.a.size(); ++k) {
        if (k) out += ',';
        Dump(v.a[k], out);
      }
      out += ']';
      break;
    case Value::Type::kObject:
      out += '{';
      for (size_t k = 0; k < v.o.size(); ++k) {
        if (k) out += ',';
        detail::Quote(out, v.o[k].first);
        out += ':';
        Dump(v.o[k].second, out);
      }
      out += '}';
      break;
  }
}
inline std::string Dump(const Value& v) {
  std::string s;
  Dump(v, s);
  return s;
}

}  // namespace bf1943::json
