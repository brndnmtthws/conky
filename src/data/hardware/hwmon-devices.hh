/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CONKY_HWMON_DEVICES_HH
#define CONKY_HWMON_DEVICES_HH

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string_view>

namespace conky::hwmon {

struct paths {
  std::filesystem::path sensors = "/sys/class/hwmon";
  std::filesystem::path dev = "/dev";
  std::filesystem::path blocks = "/sys/class/block";
};

// Only qualified selectors are accepted here; missing and ambiguous return an
// empty path rather than selecting the first match.
std::filesystem::path resolve(const paths &, std::string_view selector);
std::optional<double> sample(const paths &, std::string_view selector,
                             std::string_view type, int index);
void list_devices(std::ostream &, const paths &);

}  // namespace conky::hwmon
#endif
