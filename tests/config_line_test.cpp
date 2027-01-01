// Lines of ge.toml as the launcher and the Linux setup read them.
#include "../packaging/launcher/config_line.h"

#include "check.h"

static std::string Value(const std::string& line, const char* key = "fullscreen") {
  ge::ConfigLine c;
  return ge::ParseConfigLine(line, key, &c) ? c.value : "(not this key)";
}

int main() {
  CHECK(Value("fullscreen = true") == "true");
  CHECK(Value("  fullscreen=true  ") == "true");
  CHECK(Value("fullscreen = true # my screen") == "true");
  CHECK(Value("fullscreen = false#x") == "false");
  CHECK(Value("fullscreen = true\r") == "true");
  CHECK(Value("fullscreen =") == "");
  CHECK(Value("# fullscreen = true") == "(not this key)");
  CHECK(Value("fullscreen_mode = 2") == "(not this key)");
  CHECK(Value("") == "(not this key)");
  CHECK(Value("ge_username = \"Agent #7\"  # me", "ge_username") == "Agent #7");
  CHECK(Value("ge_username = 'Agent #7'", "ge_username") == "Agent #7");
  CHECK(Value("ge_username = \"a \\\" # b\" # c", "ge_username") == "a \\\" # b");
  CHECK(Value("ge_username = \"open # end", "ge_username") == "\"open # end");
  ge::ConfigLine c;
  CHECK(ge::ParseConfigLine("fullscreen = true  # my screen\r", "fullscreen", &c) && c.comment == "# my screen");
  CHECK(ge::ParseConfigLine("fullscreen = true", "fullscreen", &c) && c.comment.empty());
  return Finish("config_line_test");
}
