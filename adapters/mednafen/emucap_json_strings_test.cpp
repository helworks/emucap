#include "emucap_json_strings.h"

#include <cassert>
#include <string>
#include <vector>

int main() {
  std::vector<std::string> values;

  assert(emucap_json_string_array(R"({"params":{}})", "groups", values)
         == EmucapJsonStringArrayStatus::absent);
  assert(values.empty());

  assert(emucap_json_string_array(
             R"({"params":{"groups":[]}})", "groups", values)
         == EmucapJsonStringArrayStatus::valid);
  assert(values.empty());

  assert(emucap_json_string_array(
             R"({"params":{"groups":["CPU", "Misc", "\u00670"]}})",
             "groups",
             values)
         == EmucapJsonStringArrayStatus::valid);
  assert((values == std::vector<std::string>{"CPU", "Misc", "g0"}));

  const std::string invalid[] = {
      R"({"params":{"groups":"CPU"}})",
      R"({"params":{"groups":[1]}})",
      R"({"params":{"groups":[""]}})",
      R"({"params":{"groups":["CPU",]}})",
      R"({"params":{"groups":["CPU" "Misc"]}})",
      R"({"params":{"groups":["\uD800"]}})",
      R"({"groups":[],"params":{"groups":["CPU"]}})",
  };
  for (const std::string& json : invalid) {
    assert(emucap_json_string_array(json, "groups", values)
           == EmucapJsonStringArrayStatus::invalid);
  }

  // A key-shaped substring inside a JSON string is not a selector.
  assert(emucap_json_string_array(
             R"({"note":"\"groups\":[\"CPU\"]","params":{}})",
             "groups",
             values)
         == EmucapJsonStringArrayStatus::absent);

  // File paths: the request line is re-serialized JSON, so the path must be decoded.
  std::string path = "stale";
  assert(emucap_json_path_value(
             R"({"id":7,"method":"save_state","params":{"path":"/tmp/emucap/slot 1.mcs"}})",
             "path",
             path)
         == EmucapJsonPathStatus::valid);
  assert(path == "/tmp/emucap/slot 1.mcs");

  // A quote or a backslash in the name is part of the file name, not the end of it.
  assert(emucap_json_path_value(
             R"({"id":7,"method":"save_state","params":{"path":"/tmp/a\"b\\c.mcs"}})",
             "path",
             path)
         == EmucapJsonPathStatus::valid);
  assert(path == "/tmp/a\"b\\c.mcs");
  assert(emucap_json_path_value(
             R"({"params":{"state":"C:\\saves\\tab\there\u00e9.mcs"}})", "state", path)
         == EmucapJsonPathStatus::valid);
  assert(path == "C:\\saves\\tab\there\xc3\xa9.mcs");

  // A key-shaped substring inside another string is not the path.
  assert(emucap_json_path_value(
             R"({"note":"\"path\":\"/wrong\"","params":{"path":"/right"}})", "path", path)
         == EmucapJsonPathStatus::valid);
  assert(path == "/right");

  assert(emucap_json_path_value(R"({"params":{"path":""}})", "path", path)
         == EmucapJsonPathStatus::valid);
  assert(path.empty());
  path = "stale";
  assert(emucap_json_path_value(R"({"params":{"state":"/tmp/a.mcs"}})", "path", path)
         == EmucapJsonPathStatus::absent);
  assert(path.empty());

  const std::string invalid_paths[] = {
      R"({"params":{"path":7}})",
      R"({"params":{"path":["/tmp/a.mcs"]}})",
      R"({"params":{"path":null}})",
      R"({"params":{"path":"/tmp/a\u0000b.mcs"}})",
      R"({"params":{"path":"/tmp/a\qb.mcs"}})",
      R"({"params":{"path":"/tmp/unterminated)",
      R"({"path":"/tmp/a.mcs","params":{"path":"/tmp/b.mcs"}})",
  };
  for (const std::string& json : invalid_paths) {
    path = "stale";
    assert(emucap_json_path_value(json, "path", path) == EmucapJsonPathStatus::invalid);
    assert(path.empty());
  }

  return 0;
}
