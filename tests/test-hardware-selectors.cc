/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "catch2/catch.hpp"
#include "data/hardware/hwmon-devices.hh"
#include "data/hardware/nvidia-selector.hh"

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {
namespace fs = std::filesystem;
constexpr auto disk_id =
    "ata-model_0123456789abcdefghijklmnopqrstuvwxyz1234567890";
const std::string sensor = std::string("drivetemp@/dev/disk/by-id/") + disk_id;

struct hwmon_tree {
  fs::path root;
  conky::hwmon::paths paths;

  hwmon_tree() {
    char pattern[] = "/tmp/conky-selectors-XXXXXX";
    const auto *directory = mkdtemp(pattern);
    REQUIRE(directory != nullptr);
    root = directory;
    paths = {root / "sys/class/hwmon", root / "dev", root / "sys/class/block"};
    fs::create_directories(paths.sensors);
    fs::create_directories(paths.blocks);
    fs::create_directories(paths.dev / "disk/by-id");
  }

  ~hwmon_tree() {
    std::error_code error;
    fs::remove_all(root, error);
  }

  void add_sensor(const char *number, const char *disk, const char *reading) {
    const auto device = root / "sys/devices" / disk;
    const auto block = device / "block" / disk;
    const auto hwmon = device / "hwmon" / number;
    fs::create_directories(block);
    fs::create_directories(hwmon);
    fs::create_directory_symlink(block, paths.blocks / disk);
    // Use a fixture device namespace; matching requires real sysfs topology
    // (including the class/block link), so a regular file can stand in for
    // the kernel-owned node without a privileged mknod in the test suite.
    std::ofstream(paths.dev / disk) << '\n';
    fs::create_directory_symlink(device, hwmon / "device");
    fs::create_directory_symlink(hwmon, paths.sensors / number);
    std::ofstream(hwmon / "name") << "drivetemp\n";
    std::ofstream(hwmon / "temp1_input") << reading << '\n';
  }

  void link_drive(const std::string &target) {
    auto alias = paths.dev / "disk/by-id" / disk_id;
    fs::remove(alias);
    fs::create_symlink(target, alias);
  }

  std::optional<double> sample() const {
    return conky::hwmon::sample(paths, sensor, "temp", 1);
  }

  std::string listing() const {
    std::ostringstream output;
    conky::hwmon::list_devices(output, paths);
    return output.str();
  }
};
}  // namespace

TEST_CASE("hwmon by-id tracks a drive across both kernel numbers",
          "[hardware_selectors][hwmon]") {
  hwmon_tree tree;
  tree.add_sensor("hwmon2", "sda", "31000");
  tree.add_sensor("hwmon3", "sdb", "42000");
  tree.link_drive("../../sda");
  CHECK(tree.sample() == 31.0);
  CHECK(tree.listing().find("${hwmon " + sensor + " temp 1}") !=
        std::string::npos);
  CHECK(tree.listing().find("${hwmon drivetemp@sdb temp 1}") !=
        std::string::npos);

  fs::remove(tree.paths.sensors / "hwmon2");
  fs::remove(tree.paths.dev / "sda");
  fs::remove_all(tree.root / "sys/devices/sda");
  CHECK_FALSE(tree.sample().has_value());
  CHECK(tree.listing().find(sensor) == std::string::npos);

  // The same drive returns as sdc/hwmon7, and another uses its old numbers.
  tree.add_sensor("hwmon7", "sdc", "33000");
  tree.link_drive("../../sdc");
  fs::remove(tree.paths.blocks / "sda");
  tree.add_sensor("hwmon2", "sda", "55000");
  CHECK(tree.sample() == 33.0);

  // Removal, ambiguous topology and bad readings are not reported as zero.
  fs::copy_symlink(tree.paths.sensors / "hwmon7",
                   tree.paths.sensors / "hwmon6");
  CHECK_FALSE(tree.sample().has_value());
  CHECK(tree.listing().find(sensor) == std::string::npos);
  fs::remove(tree.paths.sensors / "hwmon6");
  std::ofstream(tree.paths.sensors / "hwmon7/temp1_input") << "0 broken\n";
  CHECK_FALSE(tree.sample().has_value());
  std::ofstream(tree.paths.sensors / "hwmon7/temp1_input") << "0\n";
  CHECK(tree.sample() == 0.0);
}

TEST_CASE("hwmon by-id rejects mistaken fallback targets",
          "[hardware_selectors][hwmon]") {
  hwmon_tree tree;
  tree.add_sensor("hwmon2", "sda", "31000");
  CHECK_FALSE(tree.sample().has_value());

  tree.link_drive("../../sda");
  fs::remove(tree.paths.blocks / "sda");
  fs::create_directory(tree.paths.blocks / "sda");
  CHECK_FALSE(tree.sample().has_value());  // Same name, a different sysfs node.
  fs::remove(tree.paths.blocks / "sda");
  fs::create_directory_symlink(tree.root / "sys/devices/sda/block/sda",
                               tree.paths.blocks / "sda");
  CHECK(tree.sample() == 31.0);

  std::ofstream(tree.root / "sda") << '\n';
  tree.link_drive((tree.root / "sda").string());
  CHECK_FALSE(tree.sample().has_value());
  fs::remove(tree.paths.dev / "disk/by-id" / disk_id);
  std::ofstream(tree.paths.dev / "disk/by-id" / disk_id) << '\n';
  CHECK_FALSE(tree.sample().has_value());
  CHECK(conky::hwmon::resolve(tree.paths, "drivetemp@/dev/disk/by-id/../sda")
            .empty());
  CHECK(conky::hwmon::resolve(tree.paths, "drivetemp@sda") ==
        tree.paths.sensors / "hwmon2");
}

TEST_CASE(
    "NVML reserves native GPU UUIDs instead of falling back to index zero",
    "[hardware_selectors][nvml]") {
  using conky::nvidia::parse_gpu_argument;
  using conky::nvidia::valid_gpu_uuid;
  constexpr auto uuid = "GPU-01234567-89ab-cdef-0123-456789abcdef";
  const auto query = std::string("gputemp 10,20\t") + uuid + "  ";
  const auto stable = parse_gpu_argument(query);
  CHECK(stable.arguments == "gputemp 10,20");
  CHECK(stable.uuid == uuid);
  CHECK(valid_gpu_uuid(stable.uuid));

  const auto invalid = parse_gpu_argument("gputemp GPU-missing");
  CHECK(invalid.uuid == "GPU-missing");
  CHECK_FALSE(valid_gpu_uuid(invalid.uuid));
  CHECK_FALSE(valid_gpu_uuid("GPU-01234567-89ab-cdef-0123-456789abcdeg"));
  const auto misplaced = parse_gpu_argument("gputemp GPU-missing 3");
  CHECK(misplaced.arguments.empty());
  CHECK(misplaced.uuid == "GPU-missing");

  CHECK(parse_gpu_argument("gputemp 3").index == 3);
  CHECK(parse_gpu_argument("gputemp").index == 0);
  CHECK(parse_gpu_argument("gputemp default").uuid.empty());
  CHECK(parse_gpu_argument("gputemp default").index == 0);
}
