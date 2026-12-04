/*
 *
 * Conky, a system monitor, based on torsmo
 *
 * Any original torsmo code is licensed under the BSD license
 *
 * All code written since the fork of torsmo is licensed under the GPL
 *
 * Please see LICENSE.md and LICENSE.BSD for details
 *
 * Copyright (c) 2004, Hannu Saransaari and Lauri Hakkarainen
 * Copyright (c) 2005-2027 Brenden Matthews, Philip Kovacs, et. al.
 *	(see AUTHORS)
 * All rights reserved.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "nvidia_nvml.h"

#include <dlfcn.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "nvml.h"

#include "../../conky.h"
#include "../../logging.h"
#include "nvidia-selector.hh"

void init_nvml();

struct nvml_init {
  bool init_attempted = false;
  bool is_init = false;
  std::string driver_version = "";
  std::string nvml_version = "";

  std::vector<std::unique_ptr<Device>> devices;
  std::unordered_map<std::string, std::unique_ptr<Device>> uuid_devices;

  Device* get_or_create_device(unsigned int gpu_index) {
    init_nvml();

    if (gpu_index >= this->devices.size()) { return nullptr; }

    auto device_ptr = this->devices[gpu_index].get();
    if (device_ptr) { return device_ptr; }

    auto device = Device::create(gpu_index);
    this->devices[gpu_index] = std::move(device);

    return this->devices[gpu_index].get();
  }
};

static nvml_init init{};

static void* nvml_driver() {
  static void* handle = dlopen("libnvidia-ml.so.1", RTLD_LAZY);
  return handle;
}

// The bundled NVML stub ships its own nvmlErrorString that returns a multi-line
// loader banner for codes it doesn't recognize. Resolve the real implementation
// from the installed driver's libnvidia-ml.so.1 at runtime instead (it's
// already loaded for the data queries), falling back to the raw error code if
// it can't be found.
static std::string nvml_error_string(nvmlReturn_t ret) {
  using error_string_fn = const char* (*)(nvmlReturn_t);
  static error_string_fn real_error_string = []() -> error_string_fn {
    void* handle = nvml_driver();
    if (handle == nullptr) { return nullptr; }
    return reinterpret_cast<error_string_fn>(dlsym(handle, "nvmlErrorString"));
  }();

  if (real_error_string != nullptr) {
    const char* msg = real_error_string(ret);
    if (msg != nullptr) { return msg; }
  }
  return fmt::format("NVML error code {}", static_cast<int>(ret));
}

// Resolve optional entry points on the real driver, not the bundled stub:
// the stub prints a diagnostic every time a missing symbol is called.
template <typename Function>
static Function nvml_optional_symbol(const char* name) {
  void* handle = nvml_driver();
  if (handle == nullptr) { return nullptr; }
  return reinterpret_cast<Function>(dlsym(handle, name));
}

#if defined(nvmlTemperature_v1)
static auto nvml_temperature_v() {
  static const auto function =
      nvml_optional_symbol<decltype(&nvmlDeviceGetTemperatureV)>(
          "nvmlDeviceGetTemperatureV");
  return function;
}
#endif

#if defined(nvmlTemperature_v1) && defined(nvmlMarginTemperature_v1)
static auto nvml_margin_temperature() {
  static const auto function =
      nvml_optional_symbol<decltype(&nvmlDeviceGetMarginTemperature)>(
          "nvmlDeviceGetMarginTemperature");
  return function;
}
#endif

void init_nvml() {
  // Only attempt initialization once: a failed nvmlInit must not be retried on
  // every query, or the NVML stub re-prints its loader banner each tick.
  if (init.init_attempted) return;
  init.init_attempted = true;

  auto ret = nvmlInit_v2();
  if (ret != NVML_SUCCESS) {
    LOG_ERROR("Unable to initialize NVML: {}", nvml_error_string(ret));
    return;
  }
  init.is_init = true;

  constexpr unsigned int dvsize = NVML_SYSTEM_DRIVER_VERSION_BUFFER_SIZE;
  char driver_version[dvsize]{};

  ret = nvmlSystemGetDriverVersion(driver_version, dvsize);
  if (ret != NVML_SUCCESS) {
    LOG_WARNING("Unable to get NVIDIA driver version: {}",
                nvml_error_string(ret));
    return;
  }
  init.driver_version = driver_version;
  LOG_DEBUG("NVIDIA driver version is {}", init.driver_version);

  constexpr unsigned int nvmlsize = NVML_SYSTEM_NVML_VERSION_BUFFER_SIZE;
  init.nvml_version.resize(nvmlsize, 0);

  ret = nvmlSystemGetNVMLVersion(init.nvml_version.data(), nvmlsize);
  if (ret != NVML_SUCCESS) {
    LOG_WARNING("Unable to get NVML version: {}", nvml_error_string(ret));
    return;
  }
  init.nvml_version.resize(std::strlen(init.nvml_version.c_str()));
  LOG_DEBUG_WITH(({"NVIDIA_NVML_VERSION", NVIDIA_NVML_VERSION}),
                 "NVML version is {}", init.nvml_version);

  unsigned int count = 0;
  ret = nvmlDeviceGetCount_v2(&count);
  if (ret != NVML_SUCCESS) {
    LOG_WARNING("Unable to get number of GPUs: {}", nvml_error_string(ret));
    return;
  }
  LOG_DEBUG("Found {} NVIDIA GPUs", count);

  // init.devices
  for (unsigned int i = 0; i < count; i++) { init.devices.push_back(nullptr); }
}

std::unique_ptr<Device> Device::create(unsigned int gpu_index) {
  nvmlDevice_t d = nullptr;
  auto ret = nvmlDeviceGetHandleByIndex(gpu_index, &d);
  if (ret != NVML_SUCCESS) {
    LOG_DEBUG("Unable to get device for GPU {}", gpu_index);
    return nullptr;
  }

  return from_handle(d);
}

std::unique_ptr<Device> Device::from_handle(nvmlDevice_t d) {
  auto device = std::make_unique<Device>(d);
  device->query_model_name();
  device->query_pstate_min_max();
  device->query_max_temps();
  device->query_freq_min_max();
  device->query_mem_freq_min_max();
  device->query_sm_freq_min_max();
  device->query_video_freq_min_max();
  device->query_power_limit();
  device->query_mem_total();
  device->query_num_fans();

  return device;
}

// https://docs.nvidia.com/deploy/nvml-api/group__nvmlDeviceQueries.html
Device::Device(nvmlDevice_t d) : device(d) {}

Device::~Device() {}

void Device::query_model_name() {
  // Did we already call this?
  if (this->model_name.was_queried) { return; }

  constexpr unsigned int size = NVML_DEVICE_NAME_V2_BUFFER_SIZE;
  this->model_name.value.resize(size, 0);

  auto ret =
      nvmlDeviceGetName(this->device, this->model_name.value.data(), size);
  this->model_name.set_queried();
  this->model_name.is_supported = ret == NVML_SUCCESS;

  if (this->model_name.is_supported) {
    this->model_name.value.resize(std::strlen(this->model_name.value.c_str()));
    LOG_DEBUG("GPU device name is {}", this->model_name.value);
  } else {
    LOG_DEBUG("GPU device name not supported");
  }
}

void Device::query_pstate_min_max() {
  // Did we already call this?
  if (this->pstate_min.was_queried) { return; }

  constexpr unsigned int size = NVML_MAX_GPU_PERF_PSTATES;
  std::array<nvmlPstates_t, size> states;
  states.fill(NVML_PSTATE_UNKNOWN);

  // The size argument needs to be in bytes
  auto byte_size = size * sizeof(nvmlPstates_t);
  auto ret = nvmlDeviceGetSupportedPerformanceStates(this->device,
                                                     states.data(), byte_size);
  if (ret != NVML_SUCCESS) {
    this->pstate_min.set_unsupported();
    this->pstate_max.set_unsupported();
    return;
  }

  int max = 0;
  for (auto state : states) {
    if (state == NVML_PSTATE_UNKNOWN) { break; }
    if (state > max) { max = state; }
  }

  // The PStates are reversed with 0 being the max, and some value <= 15 for
  // min
  this->pstate_min.set(static_cast<nvmlPstates_t>(max));
  this->pstate_max.set(NVML_PSTATE_0);

  LOG_DEBUG("PStates are max: {}, min: {}",
            static_cast<int>(this->pstate_max.value),
            static_cast<int>(this->pstate_min.value));
}

void Device::query_max_temps_fail_with_info(nvmlReturn_t ret,
                                            const char* info) {
  LOG_DEBUG("{}: {}", info, nvml_error_string(ret));

  this->gpu_shutdown_temp.set_unsupported();
  this->gpu_slowdown_temp.set_unsupported();
  this->mem_throttle_temp.set_unsupported();
  this->gpu_freq_throttle_temp.set_unsupported();
}

void Device::query_max_temps() {
  // Did we already call this?
  if (this->gpu_shutdown_temp.was_queried) { return; }

  /*
    TLIMITs are relative to the current temp + margin
    gpu_shutdown_temp = current + margin + (-shutdown_tlimit)
    gpu_slowdown_temp = current + margin + (-slowdown_tlimit)
    mem_throttle_temp = current + margin + (-mem_max_tlimit)
    gpu_freq_throttle_temp = current + margin + (-gpu_max_tlimit)

    This info was learned from a combination of the man page for nvidia-smi
    and this forum post from an Nvidia employee:
    https://forums.developer.nvidia.com/t/understanding-optimal-gpu-temperature-and-default-gpu-fan-curve-nvidia-rtx-6000-ada/361024

    Note that nvmlDeviceGetTemperatureThreshold wasn't used as the
    documentation says that it will soon be deprecated and/or removed.
   */

  // The margin + per-domain TLIMIT temperatures (Ada and later) are only
  // declared by newer NVML headers. Older redists (e.g. ppc64le 12.9.79) lack
  // them, so feature-detect via the struct version macros and fall back to the
  // absolute thresholds otherwise.
#if defined(nvmlTemperature_v1) && defined(nvmlMarginTemperature_v1)
  const auto get_temperature = nvml_temperature_v();
  const auto get_margin = nvml_margin_temperature();
  if (get_temperature == nullptr || get_margin == nullptr) {
    this->query_temp_thresholds();
    return;
  }

  // Preferred path (Ada and later): current temp + margin + per-domain TLIMITs.
  nvmlTemperature_t query_temp = {
      .version = nvmlTemperature_v1,
      .sensorType = NVML_TEMPERATURE_GPU,
  };
  nvmlMarginTemperature_t query_margin = {.version = nvmlMarginTemperature_v1};

  auto temp_ret = get_temperature(this->device, &query_temp);
  auto margin_ret = get_margin(this->device, &query_margin);
  if (temp_ret != NVML_SUCCESS || margin_ret != NVML_SUCCESS) {
    // Pre-Ada GPUs (e.g. Turing) don't expose margin/TLIMIT values. Fall back
    // to the absolute thresholds, which lack the mem/gpu-freq domains.
    LOG_DEBUG(
        "Versioned temperature query failed ({}); using temperature threshold",
        nvml_error_string(temp_ret != NVML_SUCCESS ? temp_ret : margin_ret));
    this->query_temp_thresholds();
    return;
  }

  int current = query_temp.temperature;
  int margin = query_margin.marginTemperature;

  // Now get all the TLIMITs
  nvmlFieldValue_t queries[4] = {
      {.fieldId = NVML_FI_DEV_TEMPERATURE_SHUTDOWN_TLIMIT},  // shutdown_tlimit
      {.fieldId = NVML_FI_DEV_TEMPERATURE_SLOWDOWN_TLIMIT},  // slowdown_tlimit
      {.fieldId = NVML_FI_DEV_TEMPERATURE_MEM_MAX_TLIMIT},   // mem_max_tlimit
      {.fieldId = NVML_FI_DEV_TEMPERATURE_GPU_MAX_TLIMIT},   // gpu_max_tlimit
  };

  auto ret = nvmlDeviceGetFieldValues(this->device, 4, queries);
  if (ret != NVML_SUCCESS) {
    this->query_max_temps_fail_with_info(ret, "Unable to get TLIMIT values");
    return;
  }

  // gpu_shutdown_temp
  if (queries[0].nvmlReturn == NVML_SUCCESS) {
    int shutdown_tlimit = queries[0].value.siVal;
    this->gpu_shutdown_temp.set(current + margin + (-shutdown_tlimit));

    LOG_TRACE("gpu_shutdown_temp: {}", this->gpu_shutdown_temp.value);
  } else {
    this->gpu_shutdown_temp.set_unsupported();
  }

  // gpu_slowdown_temp
  if (queries[1].nvmlReturn == NVML_SUCCESS) {
    int slowdown_tlimit = queries[1].value.siVal;
    this->gpu_slowdown_temp.set(current + margin + (-slowdown_tlimit));

    LOG_TRACE("gpu_slowdown_temp: {}", this->gpu_slowdown_temp.value);
  } else {
    this->gpu_slowdown_temp.set_unsupported();
  }

  // mem_throttle_temp
  if (queries[2].nvmlReturn == NVML_SUCCESS) {
    int mem_max_tlimit = queries[2].value.siVal;
    this->mem_throttle_temp.set(current + margin + (-mem_max_tlimit));

    LOG_TRACE("mem_throttle_temp: {}", this->mem_throttle_temp.value);
  } else {
    this->mem_throttle_temp.set_unsupported();
  }

  // gpu_freq_throttle_temp
  if (queries[3].nvmlReturn == NVML_SUCCESS) {
    int gpu_max_tlimit = queries[3].value.siVal;
    this->gpu_freq_throttle_temp.set(current + margin + (-gpu_max_tlimit));

    LOG_TRACE("gpu_freq_throttle_temp: {}", this->gpu_freq_throttle_temp.value);
  } else {
    this->gpu_freq_throttle_temp.set_unsupported();
  }
#else
  // NVML header predates the margin/TLIMIT temperature APIs.
  this->query_temp_thresholds();
#endif
}

// Fallback for pre-Ada GPUs that don't support margin/TLIMIT temperatures.
// Only the shutdown and slowdown thresholds are available this way.
void Device::query_temp_thresholds() {
  unsigned int temp = 0;

  auto ret = nvmlDeviceGetTemperatureThreshold(
      this->device, NVML_TEMPERATURE_THRESHOLD_SHUTDOWN, &temp);
  if (ret == NVML_SUCCESS) {
    this->gpu_shutdown_temp.set(static_cast<int>(temp));
    LOG_TRACE("gpu_shutdown_temp: {}", this->gpu_shutdown_temp.value);
  } else {
    this->gpu_shutdown_temp.set_unsupported();
  }

  ret = nvmlDeviceGetTemperatureThreshold(
      this->device, NVML_TEMPERATURE_THRESHOLD_SLOWDOWN, &temp);
  if (ret == NVML_SUCCESS) {
    this->gpu_slowdown_temp.set(static_cast<int>(temp));
    LOG_TRACE("gpu_slowdown_temp: {}", this->gpu_slowdown_temp.value);
  } else {
    this->gpu_slowdown_temp.set_unsupported();
  }

  // These domains have no pre-TLIMIT equivalent.
  this->mem_throttle_temp.set_unsupported();
  this->gpu_freq_throttle_temp.set_unsupported();
}

void Device::get_min_max_clocks(nvmlClockType_t clock,
                                DeviceField<unsigned int>* out_min,
                                const char* min_name,
                                DeviceField<unsigned int>* out_max,
                                const char* max_name) {
  unsigned int min = 0;
  unsigned int max = 0;

  // The min frequency is the min for pstate_min
  auto ret = nvmlDeviceGetMinMaxClockOfPState(
      this->device, clock, this->pstate_min.value, &min, &max);
  if (ret != NVML_SUCCESS) {
    LOG_DEBUG("{} is unsupported: {}", min_name, nvml_error_string(ret));
    out_min->set_unsupported();
  } else {
    out_min->set(min);
    LOG_DEBUG("{} is {}", min_name, min);
  }

  // The max frequency is the max for pstate_max
  min = 0;
  max = 0;
  ret = nvmlDeviceGetMinMaxClockOfPState(this->device, clock,
                                         this->pstate_max.value, &min, &max);
  if (ret != NVML_SUCCESS) {
    LOG_DEBUG("{} is unsupported: {}", max_name, nvml_error_string(ret));
    out_max->set_unsupported();
  } else {
    out_max->set(max);
    LOG_DEBUG("{} is {}", max_name, max);
  }
}

void Device::query_freq_min_max() {
  // Did we already call this?
  if (this->gpu_freq_min_clock_mhz.was_queried) { return; }

  this->get_min_max_clocks(NVML_CLOCK_GRAPHICS, &this->gpu_freq_min_clock_mhz,
                           "gpu_freq_min_clock_mhz",
                           &this->gpu_freq_max_clock_mhz,
                           "gpu_freq_max_clock_mhz");
}

void Device::query_mem_freq_min_max() {
  // Did we already call this?
  if (this->mem_freq_min_clock_mhz.was_queried) { return; }

  this->get_min_max_clocks(
      NVML_CLOCK_MEM, &this->mem_freq_min_clock_mhz, "mem_freq_min_clock_mhz",
      &this->mem_freq_max_clock_mhz, "mem_freq_max_clock_mhz");
}

void Device::query_sm_freq_min_max() {
  // Did we already call this?
  if (this->sm_freq_min_clock_mhz.was_queried) { return; }

  this->get_min_max_clocks(
      NVML_CLOCK_SM, &this->sm_freq_min_clock_mhz, "sm_freq_min_clock_mhz",
      &this->sm_freq_max_clock_mhz, "sm_freq_max_clock_mhz");
}

void Device::query_video_freq_min_max() {
  // Did we already call this?
  if (this->video_freq_min_clock_mhz.was_queried) { return; }

  this->get_min_max_clocks(NVML_CLOCK_VIDEO, &this->video_freq_min_clock_mhz,
                           "video_freq_min_clock_mhz",
                           &this->video_freq_max_clock_mhz,
                           "video_freq_max_clock_mhz");
}

void Device::query_power_limit() {
  // Did we already call this?
  if (this->power_limit.was_queried) { return; }

  nvmlFieldValue_t query = {.fieldId = NVML_FI_DEV_POWER_CURRENT_LIMIT};
  auto ret = nvmlDeviceGetFieldValues(this->device, 1, &query);
  // nvmlDeviceGetFieldValues can return NVML_SUCCESS overall while reporting a
  // per-field error (e.g. the field is unknown to an older driver), in which
  // case query.value is undefined. Check both.
  if (ret == NVML_SUCCESS) { ret = query.nvmlReturn; }
  if (ret != NVML_SUCCESS) {
    LOG_DEBUG("power limit is unsupported: {}", nvml_error_string(ret));
    this->power_limit.set_unsupported();
    return;
  }

  this->power_limit.set(query.value.uiVal);
  LOG_TRACE("power limit is: {} milliwatts", this->power_limit.value);
}

void Device::query_mem_total() {
  // Did we already call this?
  if (this->mem_total.was_queried) { return; }

  auto info = this->get_mem_info();
  if (info.status != NVML_SUCCESS) {
    this->mem_total.set_unsupported();
  } else {
    this->mem_total.set(info.total_bytes);
    LOG_TRACE("mem total is {} bytes", info.total_bytes);
  }
}

void Device::query_num_fans() {
  if (this->num_fans.was_queried) { return; }

  unsigned int count = 0;
  auto ret = nvmlDeviceGetNumFans(this->device, &count);
  if (ret != NVML_SUCCESS) {
    // Treat an unqueryable fan count as "no fan" so the live getters skip the
    // per-tick query (which would otherwise return INVALID_ARGUMENT).
    LOG_DEBUG("Unable to get number of fans ({}); assuming none",
              nvml_error_string(ret));
    this->num_fans.set(0);
    return;
  }

  this->num_fans.set(count);
  LOG_DEBUG("GPU has {} fan(s)", count);
}

Device::MemInfo Device::get_mem_info() const {
  nvmlMemory_v2_t query = {.version = nvmlMemory_v2};
  auto status = nvmlDeviceGetMemoryInfo_v2(this->device, &query);

  return {
      .status = status,
      .total_bytes = query.total,
      .free_bytes = query.free,
      .used_bytes = query.used,
  };
}

std::optional<int> Device::get_gpu_temp() const {
#if defined(nvmlTemperature_v1)
  // Preferred versioned query, when both the header declares it and the loaded
  // driver implements it. Otherwise fall through to the classic API below,
  // which covers old headers (compile time) and old drivers (runtime).
  nvmlTemperature_t query_temp = {
      .version = nvmlTemperature_v1,
      .sensorType = NVML_TEMPERATURE_GPU,
  };
  if (const auto get_temperature = nvml_temperature_v();
      get_temperature != nullptr &&
      get_temperature(this->device, &query_temp) == NVML_SUCCESS) {
    return query_temp.temperature;
  }
#endif

  // Classic temperature query: deprecated in newer headers in favor of the
  // versioned API above, but it's the only one available on older headers and
  // drivers, so the deprecation is expected here.
  unsigned int temp = 0;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  auto ret =
      nvmlDeviceGetTemperature(this->device, NVML_TEMPERATURE_GPU, &temp);
#pragma GCC diagnostic pop
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get GPU temperature: {}", nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }
  return static_cast<int>(temp);
}

std::optional<unsigned int> Device::get_clock_freq(nvmlClockType_t clock,
                                                   bool* did_warn) const {
  static std::array<const char*, NVML_CLOCK_COUNT> names = {
      "GPU",
      "SM",
      "Mem",
      "Video",
  };

  unsigned int freq = 0;
  auto ret =
      nvmlDeviceGetClock(this->device, clock, NVML_CLOCK_ID_CURRENT, &freq);
  if (ret != NVML_SUCCESS) {
    if (!*did_warn) {
      auto name = names[static_cast<size_t>(clock)];
      LOG_WARNING("Unable to get {} frequency: {}", name,
                  nvml_error_string(ret));
      *did_warn = true;
    }
    return std::nullopt;
  }
  return freq;
}

std::optional<unsigned int> Device::get_gpu_freq() const {
  static bool did_warn = false;
  return this->get_clock_freq(NVML_CLOCK_GRAPHICS, &did_warn);
}

std::optional<unsigned int> Device::get_mem_freq() const {
  static bool did_warn = false;
  return this->get_clock_freq(NVML_CLOCK_MEM, &did_warn);
}

std::optional<unsigned int> Device::get_video_dec_util() const {
  unsigned int util = 0;
  unsigned int sampling = 0;
  auto ret = nvmlDeviceGetDecoderUtilization(this->device, &util, &sampling);
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get video decoder utilization: {}",
                  nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }
  return util;
}

std::optional<unsigned int> Device::get_video_enc_util() const {
  unsigned int util = 0;
  unsigned int sampling = 0;
  auto ret = nvmlDeviceGetEncoderUtilization(this->device, &util, &sampling);
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get video encoder utilization: {}",
                  nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }
  return util;
}

std::optional<unsigned int> Device::get_pcie_throughput_tx() const {
  unsigned int tx;
  auto ret =
      nvmlDeviceGetPcieThroughput(this->device, NVML_PCIE_UTIL_TX_BYTES, &tx);
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get PCIe throughput (tx): {}",
                  nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }
  return tx;
}

std::optional<unsigned int> Device::get_pcie_throughput_rx() const {
  unsigned int rx;
  auto ret =
      nvmlDeviceGetPcieThroughput(this->device, NVML_PCIE_UTIL_RX_BYTES, &rx);
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get PCIe throughput (rx): {}",
                  nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }
  return rx;
}

std::optional<unsigned int> Device::get_gpu_util() const {
  nvmlUtilization_t util = {};
  auto ret = nvmlDeviceGetUtilizationRates(this->device, &util);
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get GPU utilization: {}", nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }
  return util.gpu;
}

nvmlPstates_t Device::get_pstate() const {
  nvmlPstates_t pstate = NVML_PSTATE_UNKNOWN;
  auto ret = nvmlDeviceGetPerformanceState(this->device, &pstate);
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get performance state: {}",
                  nvml_error_string(ret));
      did_warn = true;
    }
  }
  return pstate;
}

std::optional<unsigned int> Device::get_fan_speed() const {
  // A device with no addressable fan (e.g. a laptop GPU whose fan is driven by
  // the chassis) reports zero fans, and querying fan 0 returns
  // INVALID_ARGUMENT.
  if (this->num_fans.value == 0) { return std::nullopt; }

#if defined(nvmlFanSpeedInfo_v1)
  // RPM fan speed (nvmlDeviceGetFanSpeedRPM) is only declared by newer NVML
  // headers; older redists (e.g. ppc64le 12.9.79) lack it. The percentage fan
  // level remains available via get_fan_level().
  nvmlFanSpeedInfo_t info = {
      .version = nvmlFanSpeedInfo_v1,
      .fan = 0,
  };
  auto ret = nvmlDeviceGetFanSpeedRPM(this->device, &info);
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get fan speed: {}", nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }
  return info.speed;
#else
  return std::nullopt;
#endif
}

std::optional<unsigned int> Device::get_fan_level() const {
  // Nvidia's docs have this note about nvmlDeviceGetFanSpeed_v2:
  // https://docs.nvidia.com/deploy/nvml-api/group__nvmlDeviceQueries.html#group__nvmlDeviceQueries_1g888c927906705a639b1ac4bdf6b7bfef)
  // The fan speed is expressed as a percentage of the product's maximum noise
  // tolerance fan speed. This value may exceed 100% in certain cases.

  // Since when is a percentage a speed?
  if (this->num_fans.value == 0) { return std::nullopt; }

  unsigned int level = 0;
  auto ret = nvmlDeviceGetFanSpeed_v2(this->device, 0, &level);
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get fan level: {}", nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }
  return level;
}

std::optional<unsigned int> Device::get_power_one_sec_avg() const {
  nvmlFieldValue_t query = {.fieldId = NVML_FI_DEV_POWER_AVERAGE};
  auto ret = nvmlDeviceGetFieldValues(this->device, 1, &query);
  if (ret == NVML_SUCCESS) { ret = query.nvmlReturn; }
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get power one second average: {}",
                  nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }

  return query.value.uiVal;
}

std::optional<unsigned int> Device::get_power_instant() const {
  nvmlFieldValue_t query = {.fieldId = NVML_FI_DEV_POWER_INSTANT};
  auto ret = nvmlDeviceGetFieldValues(this->device, 1, &query);
  if (ret == NVML_SUCCESS) { ret = query.nvmlReturn; }
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get power: {}", nvml_error_string(ret));
      did_warn = true;
    }
    return std::nullopt;
  }

  return query.value.uiVal;
}

const char* Device::get_architecture_name() const {
  // Indexed by the NVML_DEVICE_ARCH_* constants. std::array (with C++17 CTAD)
  // gives us a checked size() without hardcoding the length.
  static constexpr std::array names{
      "Unknown",  // Unknown
      "Unknown",  // Unknown

      "Kepler",     // NVML_DEVICE_ARCH_KEPLER
      "Maxwell",    // NVML_DEVICE_ARCH_MAXWELL
      "Pascal",     // NVML_DEVICE_ARCH_PASCAL
      "Volta",      // NVML_DEVICE_ARCH_VOLTA
      "Turing",     // NVML_DEVICE_ARCH_TURING
      "Ampere",     // NVML_DEVICE_ARCH_AMPERE
      "Ada",        // NVML_DEVICE_ARCH_ADA
      "Hopper",     // NVML_DEVICE_ARCH_HOPPER
      "Blackwell",  // NVML_DEVICE_ARCH_BLACKWELL

      "Unknown",  // Unknown
      "Unknown",  // Unknown

      "Rubin",  // NVML_DEVICE_ARCH_RUBIN
  };

  nvmlDeviceArchitecture_t arch = 0;
  auto ret = nvmlDeviceGetArchitecture(this->device, &arch);
  if (ret != NVML_SUCCESS) {
    static bool did_warn = false;
    if (!did_warn) {
      LOG_WARNING("Unable to get GPU architecture");
      did_warn = true;
    }
    return nullptr;
  }

  // A newer driver may report an architecture beyond this table; treat any
  // unknown or out-of-range value as "Unknown" rather than reading past the
  // end.
  if (arch == NVML_DEVICE_ARCH_UNKNOWN || arch >= names.size()) {
    return names[0];
  }

  return names[arch];
}

void shutdown_nvml() {
  if (init.is_init) {
    (void)nvmlShutdown();
    init.is_init = false;
    init.init_attempted = false;
    init.driver_version = "";

    init.devices.clear();
    init.uuid_devices.clear();

    LOG_TRACE("shutdown NVML");
  }
}

static nvmlDevice_t resolve_gpu_uuid(const std::string& uuid) {
  if (!conky::nvidia::valid_gpu_uuid(uuid) || nvml_driver() == nullptr) {
    return nullptr;
  }
  init_nvml();
  if (!init.is_init) { return nullptr; }
  nvmlDevice_t handle;
  char actual[NVML_DEVICE_UUID_BUFFER_SIZE]{};
  if (nvmlDeviceGetHandleByUUID(uuid.c_str(), &handle) != NVML_SUCCESS ||
      nvmlDeviceGetUUID(handle, actual, sizeof(actual)) != NVML_SUCCESS ||
      uuid != actual) {
    return nullptr;
  }
  return handle;
}

void list_nvml_devices(std::ostream& out) {
  out << "NVIDIA (NVML):\n";
  constexpr auto unavailable =
      "  (discovery unavailable; check the NVIDIA driver)\n";
  if (nvml_driver() == nullptr) {
    out << unavailable;
    return;
  }
  init_nvml();
  unsigned int count;
  if (!init.is_init || nvmlDeviceGetCount_v2(&count) != NVML_SUCCESS) {
    out << unavailable;
    return;
  }

  bool found = false;
  for (unsigned int index = 0; index < count; ++index) {
    nvmlDevice_t handle;
    char uuid[NVML_DEVICE_UUID_BUFFER_SIZE]{};
    if (nvmlDeviceGetHandleByIndex(index, &handle) != NVML_SUCCESS ||
        nvmlDeviceGetUUID(handle, uuid, sizeof(uuid)) != NVML_SUCCESS ||
        resolve_gpu_uuid(uuid) != handle) {
      continue;
    }
    out << "  ${nvidia gputemp " << uuid << "}\n";
    found = true;
  }
  if (!found) { out << "  (no GPUs with a usable UUID found)\n"; }
}

enum class QueryAttribute : uint8_t {
  DriverVersion,
  Architecture,
  ModelName,

  GPUTemp,
  GPUTempThreshold,

  GPUFreq,
  GPUFreqMin,
  GPUFreqMax,

  GPUUtil,

  VideoDecUtil,
  VideoEncUtil,

  PcieThroughputTx,
  PcieThroughputRx,

  MemUsed,
  MemFree,
  MemMax,
  MemUtil,

  MemFreq,
  MemFreqMin,
  MemFreqMax,

  PerfLevelCur,
  PerfLevelMin,
  PerfLevelMax,

  FanSpeed,
  FanLevel,

  PowerLimit,
  PowerInstant,
  PowerAvg,
};

struct ParsedQuery {
  QueryAttribute attr;
  unsigned int gpu_id;
  std::string gpu_uuid;

  bool is_stable() const { return !gpu_uuid.empty(); }

  Device* get_device() {
    if (!is_stable()) { return init.get_or_create_device(gpu_id); }
    auto handle = resolve_gpu_uuid(gpu_uuid);
    if (!handle) {
      init.uuid_devices.erase(gpu_uuid);
      return nullptr;
    }
    auto& device = init.uuid_devices[gpu_uuid];
    if (!device || device->handle() != handle) {
      device = Device::from_handle(handle);
    }
    return device.get();
  }

  double unavailable() const {
    return is_stable() ? std::numeric_limits<double>::quiet_NaN() : 0.0;
  }

  // Keep the historical zero on failed live queries by index only.
  template <typename T>
  std::optional<T> numeric(std::optional<T> reading) const {
    if (!reading && !is_stable()) { return T{}; }
    return reading;
  }

  struct ParseAttrResult {
    bool success;
    QueryAttribute attr;
  };

  using attribute_map_type =
      std::unordered_map<std::string_view, QueryAttribute>;

  static const attribute_map_type attr_names_nvidia;
  static const attribute_map_type attr_names_nvidiabar;
  static const attribute_map_type attr_names_nvidiagauge;
  static const attribute_map_type attr_names_nvidiagraph;

  static ParseAttrResult parse_attribute(const attribute_map_type& map,
                                         std::string_view arg) {
    auto search = map.find(arg);
    if (search == map.end()) {
      ParseAttrResult res{};
      res.success = false;
      return res;
    }

    ParseAttrResult res{};
    res.success = true;
    res.attr = search->second;
    return res;
  }
};

const ParsedQuery::attribute_map_type ParsedQuery::attr_names_nvidia = {
    {"driverversion", QueryAttribute::DriverVersion},
    {"modelname", QueryAttribute::ModelName},
    {"arch", QueryAttribute::Architecture},
    {"gputemp", QueryAttribute::GPUTemp},
    {"gputempthreshold", QueryAttribute::GPUTempThreshold},
    {"gpufreqcur", QueryAttribute::GPUFreq},
    {"gpufreqmin", QueryAttribute::GPUFreqMin},
    {"gpufreqmax", QueryAttribute::GPUFreqMax},
    {"gpuutil", QueryAttribute::GPUUtil},
    {"videodecutil", QueryAttribute::VideoDecUtil},
    {"videoencutil", QueryAttribute::VideoEncUtil},
    {"pciethroughputtx", QueryAttribute::PcieThroughputTx},
    {"pciethroughputrx", QueryAttribute::PcieThroughputRx},
    {"memused", QueryAttribute::MemUsed},
    {"memfree", QueryAttribute::MemFree},
    {"memmax", QueryAttribute::MemMax},
    {"memutil", QueryAttribute::MemUtil},
    {"memfreqcur", QueryAttribute::MemFreq},
    {"memfreqmin", QueryAttribute::MemFreqMin},
    {"memfreqmax", QueryAttribute::MemFreqMax},
    {"perflevelcur", QueryAttribute::PerfLevelCur},
    {"perflevelmin", QueryAttribute::PerfLevelMin},
    {"perflevelmax", QueryAttribute::PerfLevelMax},
    {"fanspeed", QueryAttribute::FanSpeed},
    {"fanlevel", QueryAttribute::FanLevel},
    {"powerlimit", QueryAttribute::PowerLimit},
    {"powerinstant", QueryAttribute::PowerInstant},
    {"poweravg", QueryAttribute::PowerAvg},

    // Aliases
    {"temp", QueryAttribute::GPUTemp},
    {"threshold", QueryAttribute::GPUTempThreshold},
    {"gpufreq", QueryAttribute::GPUFreq},
    {"memfreq", QueryAttribute::MemFreq},
    {"perflevel", QueryAttribute::PerfLevelCur},
    {"mem", QueryAttribute::MemUsed},
    {"memavail", QueryAttribute::MemFree},
    {"memtotal", QueryAttribute::MemMax},
    {"memperc", QueryAttribute::MemUtil},
};

const ParsedQuery::attribute_map_type ParsedQuery::attr_names_nvidiabar = {
    {"gputemp", QueryAttribute::GPUTemp},
    {"gpufreqcur", QueryAttribute::GPUFreq},
    {"gpuutil", QueryAttribute::GPUUtil},
    {"videodecutil", QueryAttribute::VideoDecUtil},
    {"videoencutil", QueryAttribute::VideoEncUtil},
    {"memused", QueryAttribute::MemUsed},
    {"memfree", QueryAttribute::MemFree},
    {"memutil", QueryAttribute::MemUtil},
    {"memfreqcur", QueryAttribute::MemFreq},
    {"fanlevel", QueryAttribute::FanLevel},
    {"powerinstant", QueryAttribute::PowerInstant},
    {"poweravg", QueryAttribute::PowerAvg},

    // Aliases
    {"temp", QueryAttribute::GPUTemp},
    {"gpufreq", QueryAttribute::GPUFreq},
    {"memfreq", QueryAttribute::MemFreq},
    {"mem", QueryAttribute::MemUsed},
    {"memavail", QueryAttribute::MemFree},
    {"memperc", QueryAttribute::MemUtil},
};

const ParsedQuery::attribute_map_type ParsedQuery::attr_names_nvidiagauge =
    ParsedQuery::attr_names_nvidiabar;

const ParsedQuery::attribute_map_type ParsedQuery::attr_names_nvidiagraph =
    ParsedQuery::attr_names_nvidiabar;

/*
  This currently replicates most of the arguments from set_nvidia_query, but
  also adds new things related to power.

  Some nice improvements that are possible:
    A bunch of things related to temperature limits could be added:
      gpu_shutdown_temp, gpu_slowdown_temp, mem_throttle_temp, and
      gpu_freq_throttle_temp could all be exposed. Right now only
      gpu_slowdown_temp (as gputempthreshold) is available.

      Additionally the margin temperature could be exposed.

    Switch from ${nvidia arg (GPU_ID)} to ${nvidia (GPU_ID) arg}. This would
    enable passing additional arguments for the particular arg.
    For example:
      ${nvidia gpufreq GHz} could output the frequency into GHz
      ${nvidia perlevelcur false} could hide the P in P0 etc.
*/
bool create_nvml_query(text_object* obj, const char* arg, NVMLQueryType type) {
  if (!arg) { return false; }

  auto [rest_view, gpu_uuid, gpu_id] = conky::nvidia::parse_gpu_argument(arg);

  // Get the argument
  auto pos = rest_view.find_first_of(gpu_uuid.empty() ? " " : " \t");
  std::string_view attr_arg;
  if (pos == std::string_view::npos) {
    // Only one argument
    attr_arg = rest_view;
    if (!gpu_uuid.empty()) { rest_view = {}; }
  } else {
    attr_arg = rest_view.substr(0, pos);

    // Chop attr_arg off of rest_view
    rest_view = rest_view.substr(pos + 1);
  }

  QueryAttribute attr;
  switch (type) {
    case NVMLQueryType::Text: {
      auto [success, parsed_attr] = ParsedQuery::parse_attribute(
          ParsedQuery::attr_names_nvidia, attr_arg);
      if (!success) { return false; }

      attr = parsed_attr;
      break;
    }

    case NVMLQueryType::Bar: {
      auto [success, parsed_attr] = ParsedQuery::parse_attribute(
          ParsedQuery::attr_names_nvidiabar, attr_arg);
      if (!success) { return false; }

      // Make sure scan_bar gets a null terminated string
      std::string rest_str = std::string(rest_view);
      scan_bar(obj, rest_str.c_str(), 100.0);

      attr = parsed_attr;
      break;
    }

    case NVMLQueryType::Gauge: {
      auto [success, parsed_attr] = ParsedQuery::parse_attribute(
          ParsedQuery::attr_names_nvidiagauge, attr_arg);
      if (!success) { return false; }

      // Make sure scan_gauge gets a null terminated string
      std::string rest_str = std::string(rest_view);
      scan_gauge(obj, rest_str.c_str(), 100.0);

      attr = parsed_attr;
      break;
    }

    case NVMLQueryType::Graph: {
      auto [success, parsed_attr] = ParsedQuery::parse_attribute(
          ParsedQuery::attr_names_nvidiagraph, attr_arg);
      if (!success) { return false; }

      // Make sure scan_graph gets a null terminated string
      std::string rest_str = std::string(rest_view);

      auto data_key = graph_data_key{
          gpu_uuid.empty() ? fmt::format("nvidia:{}:{}", gpu_id, attr_arg)
                           : fmt::format("nvidia:{}:{}", gpu_uuid, attr_arg)};
      scan_graph(obj, rest_str.c_str(), 100.0, FALSE, data_key);

      attr = parsed_attr;
      break;
    }
  }

  // Save the query in obj
  obj->data.opaque = new ParsedQuery{attr, gpu_id, std::string(gpu_uuid)};
  return true;
}

void print_nvml_value(text_object* obj, char* output, unsigned int max_output) {
  auto query = static_cast<ParsedQuery*>(obj->data.opaque);
  if (query->is_stable()) { snprintf(output, max_output, "N/A"); }
  auto device = query->get_device();
  if (!device) { return; }

  switch (query->attr) {
    case QueryAttribute::DriverVersion:
      if (!query->is_stable() || !init.driver_version.empty()) {
        snprintf(output, max_output, "%s", init.driver_version.c_str());
      }
      break;

    case QueryAttribute::Architecture: {
      if (const auto* name = device->get_architecture_name()) {
        snprintf(output, max_output, "%s", name);
      } else if (!query->is_stable()) {
        snprintf(output, max_output, "Unknown");
      }
      break;
    }

    case QueryAttribute::ModelName: {
      const auto& model_name = device->get_model_name();
      if (!model_name.is_supported) {
        LOG_DEBUG("Unable to get modelname");
        break;
      }

      snprintf(output, max_output, "%s", model_name.value.c_str());
      break;
    }

    case QueryAttribute::GPUTemp: {
      if (auto value = query->numeric(device->get_gpu_temp())) {
        snprintf(output, max_output, "%i", *value);
      }
      break;
    }

    case QueryAttribute::GPUTempThreshold: {
      auto threshold = device->get_gpu_slowdown_temp();
      if (!threshold.is_supported) {
        LOG_DEBUG("Unable to get gputempthreshold");
        break;
      }

      snprintf(output, max_output, "%i", threshold.value);
      break;
    }

    case QueryAttribute::GPUFreq: {
      if (auto value = query->numeric(device->get_gpu_freq())) {
        snprintf(output, max_output, "%u", *value);
      }
      break;
    }

    case QueryAttribute::GPUFreqMin: {
      auto min = device->get_gpu_freq_min_clock_mhz();
      if (!min.is_supported) {
        LOG_DEBUG("Unable to get gpufreqmin");
        break;
      }

      snprintf(output, max_output, "%u", min.value);
      break;
    }

    case QueryAttribute::GPUFreqMax: {
      auto max = device->get_gpu_freq_max_clock_mhz();
      if (!max.is_supported) {
        LOG_DEBUG("Unable to get gpufreqmax");
        break;
      }

      snprintf(output, max_output, "%u", max.value);
      break;
    }

    case QueryAttribute::GPUUtil: {
      if (auto value = query->numeric(device->get_gpu_util())) {
        snprintf(output, max_output, "%u", *value);
      }
      break;
    }

    case QueryAttribute::VideoDecUtil: {
      if (auto value = query->numeric(device->get_video_dec_util())) {
        snprintf(output, max_output, "%u", *value);
      }
      break;
    }

    case QueryAttribute::VideoEncUtil: {
      if (auto value = query->numeric(device->get_video_enc_util())) {
        snprintf(output, max_output, "%u", *value);
      }
      break;
    }

    case QueryAttribute::PcieThroughputTx: {
      if (auto value = query->numeric(device->get_pcie_throughput_tx())) {
        human_readable(*value * 1024LL, output, max_output);
      }
      break;
    }

    case QueryAttribute::PcieThroughputRx: {
      if (auto value = query->numeric(device->get_pcie_throughput_rx())) {
        human_readable(*value * 1024LL, output, max_output);
      }
      break;
    }

    case QueryAttribute::MemUsed: {
      auto info = device->get_mem_info();
      if (info.status != NVML_SUCCESS) {
        LOG_DEBUG("Unable to get memused");
        break;
      }

      human_readable(static_cast<long long>(info.used_bytes), output,
                     max_output);
      break;
    }
    case QueryAttribute::MemFree: {
      auto info = device->get_mem_info();
      if (info.status != NVML_SUCCESS) {
        LOG_DEBUG("Unable to get memfree");
        break;
      }

      human_readable(static_cast<long long>(info.free_bytes), output,
                     max_output);
      break;
    }
    case QueryAttribute::MemMax: {
      const auto& mem_total = device->get_mem_total();
      if (!mem_total.is_supported) {
        LOG_DEBUG("Unable to get memmax");
        break;
      }
      human_readable(static_cast<long long>(mem_total.value), output,
                     max_output);
      break;
    }
    case QueryAttribute::MemUtil: {
      auto info = device->get_mem_info();
      if (info.status != NVML_SUCCESS || info.total_bytes == 0) {
        LOG_DEBUG("Unable to get memutil");
        break;
      }
      unsigned int percent = (static_cast<double>(info.used_bytes) * 100 /
                              static_cast<double>(info.total_bytes)) +
                             0.5;
      percent_print(output, max_output, percent);
      break;
    }
    case QueryAttribute::MemFreq: {
      if (auto value = query->numeric(device->get_mem_freq())) {
        snprintf(output, max_output, "%u", *value);
      }
      break;
    }
    case QueryAttribute::MemFreqMin: {
      auto freq = device->get_mem_freq_min_clock_mhz();
      if (!freq.is_supported) {
        LOG_DEBUG("Unable to get memfreqmin");
        break;
      }

      snprintf(output, max_output, "%u", freq.value);
      break;
    }
    case QueryAttribute::MemFreqMax: {
      auto freq = device->get_mem_freq_max_clock_mhz();
      if (!freq.is_supported) {
        LOG_DEBUG("Unable to get memfreqmax");
        break;
      }

      snprintf(output, max_output, "%u", freq.value);
      break;
    }
    case QueryAttribute::PerfLevelCur: {
      auto pstate = device->get_pstate();
      if (pstate == NVML_PSTATE_UNKNOWN) { break; }

      snprintf(output, max_output, "P%i", static_cast<int>(pstate));
      break;
    }
    case QueryAttribute::PerfLevelMin: {
      auto min = device->get_pstate_min();
      if (!min.is_supported || min.value == NVML_PSTATE_UNKNOWN) {
        LOG_DEBUG("Unable to get perflevelmin");
        break;
      }

      snprintf(output, max_output, "P%i", static_cast<int>(min.value));
      break;
    }
    case QueryAttribute::PerfLevelMax: {
      auto max = device->get_pstate_max();
      if (!max.is_supported || max.value == NVML_PSTATE_UNKNOWN) {
        LOG_DEBUG("Unable to get perflevelmax");
        break;
      }

      snprintf(output, max_output, "P%i", static_cast<int>(max.value));
      break;
    }
    case QueryAttribute::FanSpeed: {
      if (auto value = query->numeric(device->get_fan_speed())) {
        snprintf(output, max_output, "%u", *value);
      }
      break;
    }
    case QueryAttribute::FanLevel: {
      if (auto value = query->numeric(device->get_fan_level())) {
        snprintf(output, max_output, "%u", *value);
      }
      break;
    }
    case QueryAttribute::PowerLimit: {
      auto limit = device->get_power_limit();
      if (!limit.is_supported) {
        LOG_DEBUG("Unable to get powerlimit");
        break;
      }

      // Convert to watts
      float val = limit.value / 1000.0f;
      snprintf(output, max_output, "%.3f", val);
      break;
    }
    case QueryAttribute::PowerInstant: {
      if (auto value = query->numeric(device->get_power_instant())) {
        snprintf(output, max_output, "%.3f", *value / 1000.0f);
      }
      break;
    }
    case QueryAttribute::PowerAvg: {
      if (auto value = query->numeric(device->get_power_one_sec_avg())) {
        snprintf(output, max_output, "%.3f", *value / 1000.0f);
      }
      break;
    }
  }
}

static std::pair<bool, Device::MemInfo> nvidiagraph_check_mem_info(
    const Device* device, const char* name) {
  if (!device->get_mem_total().is_supported) {
    LOG_DEBUG("Unable to graph {}", name);
    return {false, {}};
  }

  auto info = device->get_mem_info();
  if (info.status != NVML_SUCCESS || info.total_bytes == 0) {
    LOG_DEBUG("Unable to graph {}", name);
    return {false, {}};
  }

  return {true, info};
}

static inline double calc_percent(double value, double max) {
  return (value * 100.0 / max) + 0.5;
}

static inline double calc_percent(double value, double min, double max) {
  return ((value - min) * 100.0 / (max - min)) + 0.5;
}

double get_nvml_percent_value(text_object* obj) {
  auto query = static_cast<ParsedQuery*>(obj->data.opaque);
  const auto unavailable = query->unavailable();
  auto device = query->get_device();
  if (!device) { return unavailable; }

  const auto reading = [query, unavailable](auto value) {
    const auto result = query->numeric(value);
    return result ? static_cast<double>(*result) : unavailable;
  };

  switch (query->attr) {
    case QueryAttribute::DriverVersion:
    case QueryAttribute::Architecture:
    case QueryAttribute::ModelName:
    case QueryAttribute::GPUTempThreshold:
    case QueryAttribute::GPUFreqMin:
    case QueryAttribute::GPUFreqMax:
    case QueryAttribute::MemMax:
    case QueryAttribute::MemFreqMin:
    case QueryAttribute::MemFreqMax:
    case QueryAttribute::PerfLevelCur:
    case QueryAttribute::PerfLevelMin:
    case QueryAttribute::PerfLevelMax:
    case QueryAttribute::FanSpeed:
    case QueryAttribute::PowerLimit:
      // These are rejected earlier in create_nvml_nvidiagraph_query
      return unavailable;

    case QueryAttribute::GPUTemp: {
      auto max_temp = device->get_gpu_slowdown_temp();
      if (!max_temp.is_supported) {
        LOG_DEBUG("Unable to graph gputemp");
        return unavailable;
      }

      return calc_percent(reading(device->get_gpu_temp()), max_temp.value);
    }
    case QueryAttribute::GPUFreq: {
      auto min_freq = device->get_gpu_freq_min_clock_mhz();
      auto max_freq = device->get_gpu_freq_max_clock_mhz();
      if (!min_freq.is_supported || !max_freq.is_supported) {
        LOG_DEBUG("Unable to graph gpufreqcur");
        return unavailable;
      }

      return calc_percent(reading(device->get_gpu_freq()), min_freq.value,
                          max_freq.value);
    }
    case QueryAttribute::GPUUtil: {
      return reading(device->get_gpu_util());
    }
    case QueryAttribute::VideoDecUtil: {
      return reading(device->get_video_dec_util());
    }
    case QueryAttribute::VideoEncUtil: {
      return reading(device->get_video_enc_util());
    }
    case QueryAttribute::MemUsed: {
      auto [good, info] = nvidiagraph_check_mem_info(device, "memused");
      if (!good) { return unavailable; }

      return calc_percent(info.used_bytes, info.total_bytes);
    }
    case QueryAttribute::MemFree: {
      auto [good, info] = nvidiagraph_check_mem_info(device, "memfree");
      if (!good) { return unavailable; }

      return calc_percent(info.free_bytes, info.total_bytes);
    }
    case QueryAttribute::MemUtil: {
      auto [good, info] = nvidiagraph_check_mem_info(device, "memutil");
      if (!good) { return unavailable; }

      return calc_percent(info.used_bytes, info.total_bytes);
    }
    case QueryAttribute::MemFreq: {
      auto freq_min = device->get_mem_freq_min_clock_mhz();
      auto freq_max = device->get_mem_freq_max_clock_mhz();
      if (!freq_min.is_supported || !freq_max.is_supported) {
        LOG_DEBUG("Unable to graph memfreqcur");
        return unavailable;
      }

      return calc_percent(reading(device->get_mem_freq()), freq_min.value,
                          freq_max.value);
    }

    case QueryAttribute::FanLevel: {
      return reading(device->get_fan_level());
    }

    case QueryAttribute::PowerInstant: {
      auto limit = device->get_power_limit();
      if (!limit.is_supported) {
        LOG_DEBUG("Unable to get powerinstant");
        return unavailable;
      }

      return calc_percent(reading(device->get_power_instant()), limit.value);
    }
    case QueryAttribute::PowerAvg: {
      auto limit = device->get_power_limit();
      if (!limit.is_supported) {
        LOG_DEBUG("Unable to get poweravg");
        return unavailable;
      }

      return calc_percent(reading(device->get_power_one_sec_avg()),
                          limit.value);
    }
  }
  return unavailable;
}

void free_nvml_query(text_object* obj) {
  auto query = static_cast<ParsedQuery*>(obj->data.opaque);
  delete query;
  obj->data.opaque = nullptr;
}
