/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "hwmon-devices.hh"

#include <charconv>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace conky::hwmon {
namespace fs = std::filesystem;
namespace {
constexpr std::string_view by_id_prefix = "/dev/disk/by-id/";

bool component(std::string_view value) {
  return !value.empty() && value != "." && value != ".." &&
         value.find_first_of("/@{} \t\r\n") == std::string_view::npos;
}

// Resolve udev aliases only, never treating a raw or unresolved string as a
// kernel name. The sysfs match must still identify the same block object.
fs::path by_id_block(const paths &roots, std::string_view id) {
  if (!component(id)) { return {}; }
  const auto alias = roots.dev / "disk/by-id" / id;
  std::error_code error;
  if (!fs::is_symlink(alias, error)) { return {}; }
  const auto target = fs::canonical(alias, error);
  if (error) { return {}; }
  const auto dev = fs::canonical(roots.dev, error);
  if (error || target.parent_path() != dev) { return {}; }
  const auto block = roots.blocks / target.filename();
  if (!fs::is_directory(block, error)) { return {}; }
  return fs::canonical(block, error);
}

std::vector<fs::path> entries(const fs::path &directory) {
  std::vector<fs::path> result;
  std::error_code error;
  for (fs::directory_iterator entry(directory, error), end; entry != end;
       entry.increment(error)) {
    result.push_back(entry->path());
  }
  return result;
}

std::string module_name(const fs::path &entry) {
  std::ifstream file(entry / "name");
  if (!file) { file.open(entry / "device/name"); }
  std::string name;
  std::getline(file, name);
  return name;
}

std::optional<long> read_number(const fs::path &file) {
  std::ifstream stream(file);
  long value;
  if (!(stream >> value)) { return std::nullopt; }
  stream >> std::ws;
  return stream.eof() ? std::optional{value} : std::nullopt;
}

std::string_view input_type(std::string_view type) {
  if (type == "vol") { return "in"; }
  if (type == "tempf" || type == "temp2") { return "temp"; }
  return type;
}

void collect_inputs(const fs::path &directory,
                    std::set<std::pair<std::string, int>> &inputs) {
  constexpr std::string_view suffix = "_input";
  for (const auto &file : entries(directory)) {
    auto filename = file.filename().string();
    std::string_view name(filename);
    if (!name.ends_with(suffix)) { continue; }
    name.remove_suffix(suffix.size());
    auto digit = name.find_first_of("0123456789");
    if (digit == name.npos) { continue; }
    auto type = name.substr(0, digit);
    if (type != "temp" && type != "fan" && type != "in" && type != "power") {
      continue;
    }
    int index;
    const auto end = name.data() + name.size();
    auto [ptr, ec] = std::from_chars(name.data() + digit, end, index);
    if (ec != std::errc{} || ptr != end) { continue; }
    std::error_code error;
    if (fs::is_regular_file(file, error)) { inputs.emplace(type, index); }
  }
}

struct hwmon_match {
  fs::path entry;
  fs::path directory;
};

hwmon_match find_sensor(const paths &roots, std::string_view selector) {
  auto separator = selector.find('@');
  if (separator == selector.npos) { return {}; }
  const auto module = selector.substr(0, separator);
  auto identity = selector.substr(separator + 1);
  if (!component(module)) { return {}; }

  fs::path stable_block;
  if (identity.starts_with(by_id_prefix)) {
    identity.remove_prefix(by_id_prefix.size());
    stable_block = by_id_block(roots, identity);
    if (stable_block.empty()) { return {}; }
  } else if (!component(identity)) {
    return {};
  }
  const auto block =
      stable_block.empty() ? fs::path(identity) : stable_block.filename();
  const auto suffix = fs::path("device/block") / block;
  hwmon_match match;
  std::error_code error;
  for (fs::directory_iterator entry(roots.sensors, error), end; entry != end;
       entry.increment(error)) {
    const auto &path = entry->path();
    std::error_code block_error;
    if (!fs::is_directory(path / suffix, block_error)) { continue; }
    // Use the physical hwmon directory for sampling, not a class symlink
    // that could be reused for an unrelated device while this sample is read.
    auto directory = fs::canonical(path, block_error);
    if (block_error || !fs::is_directory(directory / suffix, block_error) ||
        (!stable_block.empty() &&
         !fs::equivalent(directory / suffix, stable_block, block_error)) ||
        module_name(directory) != module) {
      continue;
    }
    if (!match.entry.empty()) { return {}; }
    match = {path, std::move(directory)};
  }
  if (error) { return {}; }  // A partial scan cannot establish uniqueness.
  return match;
}
}  // namespace

fs::path resolve(const paths &roots, std::string_view selector) {
  return find_sensor(roots, selector).entry;
}

std::optional<double> sample(const paths &roots, std::string_view selector,
                             std::string_view type, int index) {
  auto directory = find_sensor(roots, selector).directory;
  if (directory.empty()) { return std::nullopt; }
  const auto normalized = input_type(type);
  const auto prefix = std::string(normalized) + std::to_string(index);
  const auto input = prefix + "_input";
  std::error_code error;
  // Try the legacy device location first, but only fall back within the same
  // hwmon entry, and only if the legacy attribute does not exist.
  if (!fs::exists(directory / "device" / input, error)) {
    if (error) { return std::nullopt; }
  } else {
    directory /= "device";
  }
  auto raw = read_number(directory / input);
  if (!raw) { return std::nullopt; }
  long divisor = normalized == "power"                          ? 1000000
                 : (normalized == "temp" || normalized == "in") ? 1
                                                                : 0;
  if (normalized != "fan") {
    if (auto configured = read_number(directory / (prefix + "_div"))) {
      divisor = *configured;
    }
  }
  double value = divisor > 1 ? *raw / static_cast<double>(divisor)
                 : divisor   ? *raw / 1000.0
                             : *raw;
  if (type == "tempf") { value = (value + 40.0) * 9.0 / 5.0 - 40.0; }
  return value;
}

void list_devices(std::ostream &out, const paths &roots) {
  out << "Linux hwmon:\n";
  std::multimap<fs::path, std::string> aliases;
  for (const auto &alias : entries(roots.dev / "disk/by-id")) {
    const auto id = alias.filename().string();
    const auto block = by_id_block(roots, id);
    if (!block.empty()) { aliases.emplace(block.filename(), id); }
  }
  std::set<std::string> examples;
  for (const auto &entry : entries(roots.sensors)) {
    const auto filename = entry.filename().string();
    std::string_view number(filename);
    if (!number.starts_with("hwmon")) { continue; }
    number.remove_prefix(5);
    if (number.empty() ||
        number.find_first_not_of("0123456789") != number.npos) {
      continue;
    }
    std::set<std::pair<std::string, int>> inputs;
    collect_inputs(entry, inputs);
    collect_inputs(entry / "device", inputs);
    if (inputs.empty()) { continue; }

    std::set<std::string> selectors;
    std::set<std::string> qualified;
    const auto module = module_name(entry);
    if (component(module)) {
      for (const auto &block : entries(entry / "device/block")) {
        auto fallback = module + '@' + block.filename().string();
        if (resolve(roots, fallback) == entry) { qualified.insert(fallback); }
        auto [first, last] = aliases.equal_range(block.filename());
        for (auto it = first; it != last; ++it) {
          auto selector = module + '@' + std::string(by_id_prefix) + it->second;
          if (resolve(roots, selector) == entry) { selectors.insert(selector); }
        }
      }
    }
    if (selectors.empty()) { selectors.swap(qualified); }
    if (selectors.empty()) { selectors.emplace(number); }
    for (const auto &selector : selectors) {
      for (const auto &[type, index] : inputs) {
        examples.insert("  ${hwmon " + selector + ' ' + type + ' ' +
                        std::to_string(index) + "}");
      }
    }
  }
  for (const auto &example : examples) { out << example << '\n'; }
  if (examples.empty()) { out << "  (no sensors found)\n"; }
}

}  // namespace conky::hwmon
