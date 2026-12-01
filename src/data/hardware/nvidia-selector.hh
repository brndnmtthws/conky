/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CONKY_NVIDIA_SELECTOR_HH
#define CONKY_NVIDIA_SELECTOR_HH

#include <charconv>
#include <string_view>

namespace conky::nvidia {

struct gpu_argument {
  std::string_view arguments;
  std::string_view uuid;
  unsigned int index = 0;
};

inline bool valid_gpu_uuid(std::string_view uuid) {
  if (uuid.size() != 40 || !uuid.starts_with("GPU-")) { return false; }
  for (size_t i = 4; i < uuid.size(); ++i) {
    const auto pos = i - 4;
    if (pos == 8 || pos == 13 || pos == 18 || pos == 23) {
      if (uuid[i] != '-') { return false; }
    } else if (std::string_view("0123456789abcdefABCDEF").find(uuid[i]) ==
               std::string_view::npos) {
      return false;
    }
  }
  return true;
}

inline gpu_argument parse_gpu_argument(std::string_view arg) {
  constexpr std::string_view whitespace = " \t\r\n";
  for (auto pos = arg.find_first_not_of(whitespace); pos != arg.npos;) {
    const auto end = arg.find_first_of(whitespace, pos);
    const auto token = arg.substr(pos, end - pos);
    if (token.starts_with("GPU-") || token.starts_with("gpu-")) {
      // Reserve the UUID form even when invalid or misplaced. Never let it
      // reach the legacy index parser, which defaults to GPU 0.
      if (arg.find_first_not_of(whitespace, end) != arg.npos) {
        return {{}, token};
      }
      const auto last =
          arg.find_last_not_of(whitespace, pos == 0 ? 0 : pos - 1);
      return {pos == 0 || last == arg.npos ? std::string_view{}
                                           : arg.substr(0, last + 1),
              token};
    }
    if (end == arg.npos) { break; }
    pos = arg.find_first_not_of(whitespace, end);
  }

  const auto sep = arg.find_last_of(' ');
  if (sep == arg.npos) { return {arg, {}}; }
  unsigned int index = 0;
  const auto token = arg.substr(sep + 1);
  std::from_chars(token.data(), token.data() + token.size(), index);
  return {arg.substr(0, sep), {}, index};
}

}  // namespace conky::nvidia
#endif
