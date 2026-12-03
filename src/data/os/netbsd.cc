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

#include "netbsd.h"
#include "../network/net_stat.h"
#include "bsdcommon.h"

#include <err.h>
#include <ifaddrs.h>
#include <limits.h>
#include <paths.h>
#include <time.h>
#include <unistd.h>

#include <sys/envsys.h>
#include <sys/param.h>
#include <sys/sched.h>
#include <sys/socket.h>
#include <sys/swap.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/types.h>
#include <uvm/uvm_extern.h>
#include <uvm/uvm_param.h>

#include <net/if.h>
#include <net/if_types.h>
#include <netinet/in.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <limits>

static u_int32_t sensvalue;

void prepare_update() {}

int update_uptime() {
  int mib[2] = {CTL_KERN, KERN_BOOTTIME};
  struct timeval boottime;
  time_t now;
  size_t size = sizeof(boottime);

  if ((sysctl(mib, 2, &boottime, &size, nullptr, 0) != -1) &&
      (boottime.tv_sec != 0)) {
    time(&now);
    info.uptime = now - boottime.tv_sec;
  } else {
    LOG_ERROR("could not get uptime");
    info.uptime = 0;
  }

  return 1;
}

int check_mount(struct text_object *obj) {
  /* stub */
  (void)obj;
  return 0;
}

int update_meminfo() {
  bsdcommon::update_meminfo(info);
  return 1;
}

// net_stat uses signed counters (-1 means no usable baseline). NetBSD
// exposes unsigned 64-bit totals, so clamp values outside that range.
static double update_net_counter(std::uint64_t bytes, bool up, double elapsed,
                                 long long &total, long long &previous) {
  constexpr auto max = std::numeric_limits<long long>::max();
  const auto current = bytes > static_cast<std::uint64_t>(max)
                           ? max
                           : static_cast<long long>(bytes);
  const auto delta =
      previous >= 0 && current >= previous ? current - previous : 0;
  total = current;
  previous = up ? current : -1;
  return up ? delta / elapsed : 0.0;
}

int update_net_stats() {
  const double elapsed = current_update_time - last_update_time;
  if (elapsed <= 0.0001) { return 1; }

  struct ifaddrs *interfaces = nullptr;
  if (getifaddrs(&interfaces) == -1) {
    LOG_ERROR("cannot getifaddrs: {}", std::strerror(errno));
    for (int i = 0; i < MAX_NET_INTERFACES; ++i) {
      netstats[i].last_read_recv = netstats[i].last_read_trans = -1;
    }
    return 1;
  }

  // Text objects register the interfaces they use. Only sample those slots;
  // do not fill the fixed-size table with unrelated interfaces.
  for (int i = 0; i < MAX_NET_INTERFACES; ++i) {
    auto &ns = netstats[i];
    if (ns.dev == nullptr) { continue; }

    const struct if_data *counters = nullptr;
    bool have_address = false;
    for (const auto *ifa = interfaces; ifa != nullptr; ifa = ifa->ifa_next) {
      if (ifa->ifa_addr == nullptr || ifa->ifa_name == nullptr ||
          std::strcmp(ns.dev, ifa->ifa_name) != 0) {
        continue;
      }

      // AF_LINK carries the counters; AF_INET is a separate list entry.
      if (ifa->ifa_addr->sa_family == AF_LINK) {
        ns.up = (ifa->ifa_flags & IFF_UP) != 0;
        counters = static_cast<const struct if_data *>(ifa->ifa_data);
      } else if (ifa->ifa_addr->sa_family == AF_INET && !have_address &&
                 ifa->ifa_addr->sa_len == sizeof(struct sockaddr_in)) {
        static_assert(sizeof(ns.addr) == sizeof(struct sockaddr_in));
        std::memcpy(&ns.addr, ifa->ifa_addr, sizeof(ns.addr));
        have_address = true;
      }
    }

    // The common update loop already clears rates, addresses and up status.
    // Invalidate the baseline too, so a recreated interface can't spike.
    if (counters == nullptr) {
      ns.last_read_recv = ns.last_read_trans = -1;
      continue;
    }

    ns.recv_speed = update_net_counter(counters->ifi_ibytes, ns.up, elapsed,
                                       ns.recv, ns.last_read_recv);
    ns.trans_speed = update_net_counter(counters->ifi_obytes, ns.up, elapsed,
                                        ns.trans, ns.last_read_trans);
  }

  if (interfaces != nullptr) { freeifaddrs(interfaces); }
  return 1;
}

int update_total_processes() {
  bsdcommon::get_processes(&info.procs);
  return 1;
}

int update_running_processes() {
  bsdcommon::get_number_of_running_processes(&info.run_procs);
  return 1;
}

void get_cpu_count(void) {
  bsdcommon::get_cpu_count(&info.cpu_usage, &info.cpu_count);
}

int update_cpu_usage() {
  bsdcommon::update_cpu_usage(&info.cpu_usage, &info.cpu_count);
  return 1;
}

void get_top_info(void) { bsdcommon::update_top_info(); }

void free_cpu(struct text_object *) { /* no-op */ }

int update_load_average() {
  double v[3];

  getloadavg(v, 3);

  info.loadavg[0] = (float)v[0];
  info.loadavg[1] = (float)v[1];
  info.loadavg[2] = (float)v[2];

  return 1;
}

double get_acpi_temperature(int fd) { return -1; }

void get_battery_stuff(char *buf, unsigned int n, const char *bat, int item) {}

int open_acpi_temperature(const char *name) { return -1; }

void get_acpi_ac_adapter(char *p_client_buffer, size_t client_buffer_size,
                         const char *adapter) {
  (void)adapter;  // only linux uses this

  if (!p_client_buffer || client_buffer_size <= 0) { return; }

  /* not implemented */
  memset(p_client_buffer, 0, client_buffer_size);
}

/* char *get_acpi_fan() */
void get_acpi_fan(char *p_client_buffer, size_t client_buffer_size) {
  if (!p_client_buffer || client_buffer_size <= 0) { return; }

  /* not implemented */
  memset(p_client_buffer, 0, client_buffer_size);
}

int get_entropy_avail(unsigned int *val) { return 1; }
int get_entropy_poolsize(unsigned int *val) { return 1; }

char get_freq(char *p_client_buffer, size_t client_buffer_size,
              const char *p_format, int divisor, unsigned int cpu) {
  // TODO(gmb)
  return 1;
}

int get_battery_perct(const char *) {
  // TODO(gmb)
  return 0;
}

void get_battery_power_draw(char *buffer, unsigned int n, const char *bat) {
  // TODO(gmb)
}

void get_battery_short_status(char *buffer, unsigned int n, const char *bat) {
  // TODO(gmb)
}

double get_battery_perct_bar(struct text_object *obj) {
  int batperct = get_battery_perct(obj->data.s);
  return batperct;
}

int update_diskio(void) {
  // TODO(gmb)
  return 1;
}

bool is_conky_already_running() {
  return bsdcommon::is_conky_already_running();
}
