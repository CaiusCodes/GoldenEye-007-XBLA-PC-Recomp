// config_line.h: one "key = value" line of ge.toml, for the Windows launcher
// and the Linux setup. A comment may stand behind the value; it is no part of
// it, and is kept when the value is changed.
#pragma once

#include <string>

namespace ge {

struct ConfigLine {
  std::string value;    // without its quotes
  std::string comment;  // from its '#' on; empty when there is none
};

// False when the line does not set this key.
inline bool ParseConfigLine(const std::string& line, const std::string& key, ConfigLine* out) {
  const char* const blank = " \t\r";
  const size_t i = line.find_first_not_of(blank);
  if (i == std::string::npos || line.compare(i, key.size(), key) != 0) return false;
  const size_t eq = line.find_first_not_of(blank, i + key.size());
  if (eq == std::string::npos || line[eq] != '=') return false;
  const size_t start = line.find_first_not_of(blank, eq + 1);
  *out = {};
  if (start == std::string::npos) return true;
  size_t end = line.size();  // where the comment starts: a '#' outside quotes
  char quote = 0;
  for (size_t k = start; k < line.size(); ++k) {
    const char c = line[k];
    if (quote) {
      if (c == '\\' && quote == '"') {
        ++k;
      } else if (c == quote) {
        quote = 0;
      }
    } else if (c == '"' || c == '\'') {
      quote = c;
    } else if (c == '#') {
      end = k;
      break;
    }
  }
  if (end < line.size()) {
    out->comment = line.substr(end);
    while (!out->comment.empty() && out->comment.back() == '\r') out->comment.pop_back();
  }
  std::string v = line.substr(start, end - start);
  while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r')) v.pop_back();
  if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front()) v = v.substr(1, v.size() - 2);
  out->value = v;
  return true;
}

}  // namespace ge
