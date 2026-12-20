// A small Arduino String for Linux and the host tests (the subset IoTAPS, ArduinoJson and the
// MQTT library use), over std::string.
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <cctype>
#include <string>

class String {
 public:
  String() {}
  String(const char *text) : s_(text != nullptr ? text : "") {}
  String(const char *text, size_t length) : s_(text, length) {}
  String(const std::string &text) : s_(text) {}
  String(char c) : s_(1, c) {}
  String(int value) : s_(std::to_string(value)) {}
  String(unsigned int value) : s_(std::to_string(value)) {}
  String(long value) : s_(std::to_string(value)) {}
  String(unsigned long value) : s_(std::to_string(value)) {}
  String(long long value) : s_(std::to_string(value)) {}
  String(unsigned long long value) : s_(std::to_string(value)) {}
  String(double value, unsigned int decimals = 2) {
    char buffer[64];
    snprintf(buffer, sizeof(buffer), "%.*f", (int)decimals, value);
    s_ = buffer;
  }
  String(float value, unsigned int decimals = 2) : String((double)value, decimals) {}

  const char *c_str() const { return s_.c_str(); }
  unsigned int length() const { return (unsigned int)s_.size(); }
  bool isEmpty() const { return s_.empty(); }
  bool reserve(unsigned int size) {
    s_.reserve(size);
    return true;
  }
  char operator[](unsigned int index) const { return index < s_.size() ? s_[index] : '\0'; }
  char &operator[](unsigned int index) { return s_[index]; }
  char charAt(unsigned int index) const { return (*this)[index]; }

  bool concat(const char *text) {
    if (text != nullptr) s_ += text;
    return true;
  }
  bool concat(const String &text) {
    s_ += text.s_;
    return true;
  }
  bool concat(char c) {
    s_ += c;
    return true;
  }
  String &operator+=(const String &text) {
    s_ += text.s_;
    return *this;
  }
  String &operator+=(const char *text) {
    if (text != nullptr) s_ += text;
    return *this;
  }
  String &operator+=(char c) {
    s_ += c;
    return *this;
  }
  String &operator+=(int value) { return *this += String(value); }
  String &operator+=(unsigned long value) { return *this += String(value); }

  bool operator==(const String &other) const { return s_ == other.s_; }
  bool operator==(const char *other) const { return other != nullptr && s_ == other; }
  bool operator!=(const String &other) const { return s_ != other.s_; }
  bool operator!=(const char *other) const { return !(*this == other); }
  bool operator<(const String &other) const { return s_ < other.s_; }
  bool equals(const String &other) const { return s_ == other.s_; }
  bool equalsIgnoreCase(const String &other) const {
    if (s_.size() != other.s_.size()) return false;
    for (size_t i = 0; i < s_.size(); i++) {
      if (tolower((unsigned char)s_[i]) != tolower((unsigned char)other.s_[i])) return false;
    }
    return true;
  }
  bool startsWith(const String &prefix) const { return s_.compare(0, prefix.s_.size(), prefix.s_) == 0; }
  bool endsWith(const String &suffix) const {
    return s_.size() >= suffix.s_.size() && s_.compare(s_.size() - suffix.s_.size(), suffix.s_.size(), suffix.s_) == 0;
  }
  int indexOf(char c, unsigned int from = 0) const {
    size_t at = s_.find(c, from);
    return at == std::string::npos ? -1 : (int)at;
  }
  int indexOf(const String &text, unsigned int from = 0) const {
    size_t at = s_.find(text.s_, from);
    return at == std::string::npos ? -1 : (int)at;
  }
  int lastIndexOf(char c) const {
    size_t at = s_.rfind(c);
    return at == std::string::npos ? -1 : (int)at;
  }
  String substring(unsigned int from) const { return from >= s_.size() ? String() : String(s_.substr(from)); }
  String substring(unsigned int from, unsigned int to) const {
    if (from > to) std::swap(from, to);
    if (from >= s_.size()) return String();
    return String(s_.substr(from, to - from));
  }
  void remove(unsigned int index) {
    if (index < s_.size()) s_.erase(index);
  }
  void remove(unsigned int index, unsigned int count) {
    if (index < s_.size()) s_.erase(index, count);
  }
  void replace(const String &from, const String &to) {
    if (from.s_.empty()) return;
    size_t at = 0;
    while ((at = s_.find(from.s_, at)) != std::string::npos) {
      s_.replace(at, from.s_.size(), to.s_);
      at += to.s_.size();
    }
  }
  void trim() {
    size_t start = 0;
    while (start < s_.size() && isspace((unsigned char)s_[start])) start++;
    size_t end = s_.size();
    while (end > start && isspace((unsigned char)s_[end - 1])) end--;
    s_ = s_.substr(start, end - start);
  }
  void toLowerCase() {
    for (char &c : s_) c = (char)tolower((unsigned char)c);
  }
  void toUpperCase() {
    for (char &c : s_) c = (char)toupper((unsigned char)c);
  }
  long toInt() const { return atol(s_.c_str()); }
  float toFloat() const { return (float)atof(s_.c_str()); }
  double toDouble() const { return atof(s_.c_str()); }
  const std::string &std() const { return s_; }

 private:
  std::string s_;
};

inline String operator+(const String &a, const String &b) {
  String out(a);
  out += b;
  return out;
}
inline String operator+(const String &a, const char *b) {
  String out(a);
  out += b;
  return out;
}
inline String operator+(const char *a, const String &b) {
  String out(a);
  out += b;
  return out;
}
inline String operator+(const String &a, char b) {
  String out(a);
  out += b;
  return out;
}
inline String operator+(const String &a, int b) { return a + String(b); }
inline String operator+(const String &a, unsigned int b) { return a + String(b); }
inline String operator+(const String &a, long b) { return a + String(b); }
inline String operator+(const String &a, unsigned long b) { return a + String(b); }
inline bool operator==(const char *a, const String &b) { return b == a; }
