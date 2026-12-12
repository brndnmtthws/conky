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

#ifndef _PULSEAUDIO_H
#define _PULSEAUDIO_H

#include <pulse/pulseaudio.h>
#include <string>
#include "../../content/text_object.h"

void init_pulseaudio(struct text_object *obj);
void free_pulseaudio(struct text_object *obj);
uint8_t puau_vol(struct text_object *);  // preserve pa_* for libpulse
void print_puau_source_volume(struct text_object *obj, char *p,
                              unsigned int p_max_size);
void print_puau_sink_description(struct text_object *obj, char *p,
                                 unsigned int p_max_size);
void print_puau_sink_active_port_name(struct text_object *obj, char *p,
                                      unsigned int p_max_size);
void print_puau_sink_active_port_description(struct text_object *obj, char *p,
                                             unsigned int p_max_size);
void print_puau_card_name(struct text_object *obj, char *p,
                          unsigned int p_max_size);
void print_puau_card_active_profile(struct text_object *obj, char *p,
                                    unsigned int p_max_size);
double puau_volumebarval(struct text_object *obj);
int puau_muted(struct text_object *obj);
int puau_source_running(struct text_object *obj);
int puau_source_muted(struct text_object *obj);

struct pulseaudio_default_results {
  // default sink
  std::string sink_name;
  std::string sink_description;
  std::string sink_active_port_name;
  std::string sink_active_port_description;
  uint32_t sink_card = PA_INVALID_INDEX;
  int sink_mute;
  uint32_t sink_index = PA_INVALID_INDEX;
  unsigned int sink_volume;  // percentage

  void set_default_sink(const char *name);
  // Returns true when the caller should query the new card.
  bool update_sink_info(const pa_sink_info &info);
  void update_card_info(const pa_card_info &info);

  // default source
  std::string source_name;
  pa_source_state source_state = PA_SOURCE_SUSPENDED;
  int source_mute;
  unsigned int source_volume;  // percentage, independent of mute

  void set_default_source(const char *name);
  void update_source_info(const pa_source_info &info);

  // default card
  std::string card_active_profile_description;
  std::string card_name;
};

enum pulseaudio_state {
  PULSE_CONTEXT_INITIALIZING,
  PULSE_CONTEXT_READY,
  PULSE_CONTEXT_FINISHED
};

class pulseaudio_c {
 public:
  pa_threaded_mainloop *mainloop;
  pa_mainloop_api *mainloop_api;
  pa_context *context;
  volatile enum pulseaudio_state cstate;
  int ninits;
  struct pulseaudio_default_results result;
  pulseaudio_c()
      : mainloop(nullptr),
        mainloop_api(nullptr),
        context(nullptr),
        cstate(PULSE_CONTEXT_INITIALIZING),
        ninits(0),
        result{} {};
};

#endif /* _PULSEAUDIO_H */
