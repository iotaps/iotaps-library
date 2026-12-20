// Readings taken while the board has no connection to IoTAPS, kept in flash and sent
// oldest first once it is back. A ring of segments (Ports.h, LogFiles): new lines go to the
// newest segment; a full ring drops its oldest segment. One line per reading.
//
// The meta record (oldest segment, newest segment, how far the oldest is sent, lines dropped, and
// what IoTAPS allows, `platformKb`: -1 until it has said) is written when
// a segment is started or finished and every few sent lines, so a restart may send a few lines
// again: each carries its message ID, and IoTAPS drops duplicates.
#pragma once

#include <Arduino.h>
#include <stdio.h>
#include <stdlib.h>

#include "Ports.h"

namespace iotaps {

class OfflineLog {
 public:
  static constexpr size_t MIN_SEGMENT = 256;
  static constexpr uint8_t SAVE_EVERY = 8;  // sent lines between two meta writes

  // `maxBytes` 0 turns storing off; lines already kept stay until they are sent.
  void begin(LogFiles *files, size_t maxBytes) {
    files_ = files;
    if (files_ == nullptr) return;
    size_t cap = files_->capacity();
    limit_ = maxBytes < cap ? maxBytes : cap;
    count_ = files_->segments();
    size_t share = limit_ / (count_ > 0 ? count_ : 1);
    segmentMax_ = share > MIN_SEGMENT ? share : MIN_SEGMENT;
    if (!loaded_ && count_ > 0) {
      loaded_ = true;
      // "<head> <tail> <offset> <dropped> <platform KB>"
      String meta;
      if (files_->loadMeta(meta)) {
        char *end = nullptr;
        long values[5] = {0, 0, 0, 0, -1};
        const char *p = meta.c_str();
        int found = 0;
        for (; found < 5; found++) {
          values[found] = strtol(p, &end, 10);
          if (end == p) break;
          p = end;
        }
        if (found >= 4) {
          head_ = (uint8_t)(values[0] % count_);
          tail_ = (uint8_t)(values[1] % count_);
          offset_ = (unsigned long)values[2];
          dropped_ = (unsigned long)values[3];
          platformKb_ = values[4];
        }
      }
    }
  }
  bool available() const { return files_ != nullptr && count_ > 0; }
  // What IoTAPS allows (its config's store.max_kb), kept with the ring; -1: it has not said.
  long platformKb() const { return platformKb_; }
  void setPlatformKb(long kb) {
    platformKb_ = kb;
    if (available()) writeMeta();
  }
  bool storing() const { return available() && limit_ > 0; }
  size_t limit() const { return limit_; }
  unsigned long dropped() const { return dropped_; }

  // Keeps one line (no newline in it). False when storing is off or the flash refused it.
  bool push(const String &line) {
    if (!storing() || line.length() == 0) return false;
    String text;
    if (!files_->load(tail_, text)) text = "";
    if (text.length() > 0 && text.length() + line.length() + 1 > segmentMax_) {
      uint8_t next = (uint8_t)((tail_ + 1) % count_);
      if (next == head_) dropOldest();
      tail_ = next;
      text = "";
      writeMeta();
    }
    text += line;
    text += '\n';
    bool saved = files_->save(tail_, text);
    // If flash/NVS rejected the write (e.g. partition full or fragmented) while older segments
    // exist, reclaim the oldest segment and retry once before giving up.
    if (!saved && head_ != tail_) {
      dropOldest();
      saved = files_->save(tail_, text);
    }
    if (tail_ == head_) headLoaded_ = false;
    return saved;
  }

  // The oldest line not sent yet; false when there is none.
  bool peek(String &line) {
    if (!available()) return false;
    for (uint8_t guard = 0; guard <= count_; guard++) {
      if (!headLoaded_) {
        if (!files_->load(head_, head_text_)) head_text_ = "";
        headLoaded_ = true;
      }
      if (offset_ < head_text_.length()) {
        int end = head_text_.indexOf('\n', offset_);
        if (end < 0) end = (int)head_text_.length();
        line = head_text_.substring(offset_, end);
        next_ = (unsigned long)end + 1;
        return true;
      }
      if (head_ == tail_) return false;
      finishHead();
    }
    return false;
  }

  // The line peek() gave was sent: on to the next.
  void pop() {
    if (!available() || next_ <= offset_) return;
    offset_ = next_;
    if (offset_ >= head_text_.length()) {
      if (head_ == tail_) {
        files_->save(head_, "");
        head_text_ = "";
        offset_ = 0;
        writeMeta();
      } else {
        finishHead();
      }
      return;
    }
    if (++sinceSave_ >= SAVE_EVERY) writeMeta();
  }

  bool empty() {
    String line;
    return !peek(line);
  }

  // Frees the RAM a drain held (the oldest segment's text).
  void release() {
    head_text_ = "";
    headLoaded_ = false;
  }

 private:
  void finishHead() {
    files_->save(head_, "");
    head_ = (uint8_t)((head_ + 1) % count_);
    offset_ = 0;
    next_ = 0;
    headLoaded_ = false;
    head_text_ = "";
    writeMeta();
  }
  void dropOldest() {
    files_->save(head_, "");
    head_ = (uint8_t)((head_ + 1) % count_);
    offset_ = 0;
    headLoaded_ = false;
    dropped_++;
  }
  void writeMeta() {
    sinceSave_ = 0;
    char meta[64];
    snprintf(meta, sizeof(meta), "%u %u %lu %lu %ld", (unsigned)head_, (unsigned)tail_, offset_, dropped_, platformKb_);
    files_->saveMeta(meta);
  }

  LogFiles *files_ = nullptr;
  bool loaded_ = false;
  size_t limit_ = 0;
  size_t segmentMax_ = MIN_SEGMENT;
  uint8_t count_ = 0;
  uint8_t head_ = 0;
  uint8_t tail_ = 0;
  unsigned long offset_ = 0;
  unsigned long next_ = 0;
  unsigned long dropped_ = 0;
  long platformKb_ = -1;
  uint8_t sinceSave_ = 0;
  bool headLoaded_ = false;
  String head_text_;
};

}  // namespace iotaps
