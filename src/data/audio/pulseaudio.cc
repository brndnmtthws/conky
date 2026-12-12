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
 *     (see AUTHORS)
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

#include "pulseaudio.h"
#include <math.h>
#include <unistd.h>
#include "../../common.h"
#include "../../conky.h"
#include "../../content/specials.h"
#include "../../content/text_object.h"
#include "../../core.h"
#include "../../logging.h"
#include "config.h"

struct pulseaudio_default_results get_result_copy();

const struct pulseaudio_default_results pulseaudio_result0{};
pulseaudio_c *pulseaudio = nullptr;

namespace {
class scoped_pulseaudio_lock {
 public:
  explicit scoped_pulseaudio_lock(pa_threaded_mainloop *loop) : loop_(loop) {
    if (loop_) pa_threaded_mainloop_lock(loop_);
  }
  ~scoped_pulseaudio_lock() {
    if (loop_) pa_threaded_mainloop_unlock(loop_);
  }

 private:
  pa_threaded_mainloop *loop_;
};
}  // namespace

void pulseaudio_default_results::set_default_source(const char *name) {
  const std::string next_name = name != nullptr ? name : "";
  if (source_name == next_name) return;
  source_name = next_name;
  source_state = PA_SOURCE_SUSPENDED;
  source_mute = 0;
  source_volume = 0;
}

void pulseaudio_default_results::update_source_info(
    const pa_source_info &info) {
  // A pending reply for the old default must not replace the new source's data.
  if (info.name == nullptr || source_name != info.name) return;
  source_state = info.state;
  source_mute = info.mute;
  source_volume = round_to_positive_int(
      100.0f * (float)pa_cvolume_avg(&info.volume) / (float)PA_VOLUME_NORM);
}

void pulseaudio_default_results::set_default_sink(const char *name) {
  const std::string next_name = name != nullptr ? name : "";
  if (sink_name == next_name) return;
  sink_name = next_name;
  sink_index = PA_INVALID_INDEX;
  sink_card = PA_INVALID_INDEX;
  sink_volume = 0;
  sink_mute = 0;
  sink_description.clear();
  sink_active_port_name.clear();
  sink_active_port_description.clear();
  card_name.clear();
  card_active_profile_description.clear();
}

bool pulseaudio_default_results::update_sink_info(const pa_sink_info &info) {
  if (info.name == nullptr || sink_name != info.name) return false;
  const bool card_changed = sink_card != info.card;
  if (card_changed) {
    sink_card = info.card;
    card_name.clear();
    card_active_profile_description.clear();
  }
  sink_index = info.index;
  sink_description = info.description ? info.description : "";
  sink_mute = info.mute;
  sink_active_port_name = info.active_port ? info.active_port->name : "";
  sink_active_port_description =
      info.active_port ? info.active_port->description : "";
  sink_volume = round_to_positive_int(
      100.0f * (float)pa_cvolume_avg(&info.volume) / (float)PA_VOLUME_NORM);
  return card_changed && sink_card != PA_INVALID_INDEX;
}

void pulseaudio_default_results::update_card_info(const pa_card_info &info) {
  if (info.index != sink_card) return;
  card_name = info.name;
  card_active_profile_description =
      info.active_profile ? info.active_profile->description : "";
}

void pa_sink_info_callback(pa_context *, const pa_sink_info *i, int,
                           void *data) {
  if (i != nullptr && data) {
    static_cast<pulseaudio_default_results *>(data)->update_sink_info(*i);
  }
  pa_threaded_mainloop_signal(pulseaudio->mainloop, 0);
}

void pa_card_info_callback(pa_context *, const pa_card_info *card, int,
                           void *data) {
  if (card != nullptr && data) {
    static_cast<pulseaudio_default_results *>(data)->update_card_info(*card);
  }
  pa_threaded_mainloop_signal(pulseaudio->mainloop, 0);
}

static void query_sink_card(pa_context *c, pulseaudio_default_results *res) {
  auto *op = pa_context_get_card_info_by_index(c, res->sink_card,
                                               pa_card_info_callback, res);
  if (op) {
    pa_operation_unref(op);
  } else {
    LOG_ERROR("failed to query pulseaudio card info");
  }
}

// Startup waits for the initial card separately. Later sink changes must
// fetch the new card even when the server sends no card event.
void pa_sink_changed_callback(pa_context *c, const pa_sink_info *i, int,
                              void *data) {
  if (!i) return;
  auto *res = static_cast<pulseaudio_default_results *>(data);
  if (res->update_sink_info(*i)) query_sink_card(c, res);
}

void pa_source_info_callback(pa_context *c, const pa_source_info *i, int eol,
                             void *data) {
  if (i != nullptr && data) {
    struct pulseaudio_default_results *pdr =
        (struct pulseaudio_default_results *)data;
    pdr->update_source_info(*i);
    pa_threaded_mainloop_signal(pulseaudio->mainloop, 0);
  }
  (void)c;
  ++eol;
}

void pa_server_info_callback(pa_context *c, const pa_server_info *i,
                             void *userdata) {
  if (i != nullptr) {
    struct pulseaudio_default_results *pdr =
        (struct pulseaudio_default_results *)userdata;
    pdr->set_default_sink(i->default_sink_name);
    pdr->set_default_source(i->default_source_name);
    pa_threaded_mainloop_signal(pulseaudio->mainloop, 0);
  }
  (void)c;
}

void pa_server_defaults_callback(pa_context *c, const pa_server_info *i,
                                 void *userdata) {
  if (i != nullptr) {
    struct pulseaudio_default_results *pdr =
        (struct pulseaudio_default_results *)userdata;
    pdr->set_default_sink(i->default_sink_name);
    pdr->set_default_source(i->default_source_name);
    if (!pdr->sink_name.empty()) {
      pa_operation *op = pa_context_get_sink_info_by_name(
          c, pdr->sink_name.c_str(), pa_sink_changed_callback, pdr);
      if (op != nullptr) {
        pa_operation_unref(op);
      } else {
        LOG_ERROR("failed to query pulseaudio sink info");
      }
    }
    if (!pdr->source_name.empty()) {
      pa_operation *op = pa_context_get_source_info_by_name(
          c, pdr->source_name.c_str(), pa_source_info_callback, pdr);
      if (op != nullptr) {
        pa_operation_unref(op);
      } else {
        LOG_ERROR("failed to query pulseaudio source info");
      }
    }
  }
  (void)c;
}

void context_state_cb(pa_context *c, void *userdata) {
  pulseaudio_c *puau_int = static_cast<pulseaudio_c *>(userdata);
  switch (pa_context_get_state(c)) {
    case PA_CONTEXT_UNCONNECTED:
    case PA_CONTEXT_CONNECTING:
    case PA_CONTEXT_AUTHORIZING:
    case PA_CONTEXT_SETTING_NAME:
      break;

    case PA_CONTEXT_READY: {
      puau_int->cstate = PULSE_CONTEXT_READY;
      break;
    }
    case PA_CONTEXT_FAILED:
    case PA_CONTEXT_TERMINATED: {
      puau_int->cstate = PULSE_CONTEXT_FINISHED;
      break;
    }
    default:
      return;
  }
}

#define PULSEAUDIO_OP(command, error_msg) \
  if (!(op = command)) {                  \
    LOG_ERROR(error_msg);                 \
    return;                               \
  }                                       \
  pa_operation_unref(op);

void subscribe_cb(pa_context *c, pa_subscription_event_type_t t, uint32_t index,
                  void *userdata) {
  struct pulseaudio_default_results *res =
      (struct pulseaudio_default_results *)userdata;

  switch (t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK) {
    case PA_SUBSCRIPTION_EVENT_SINK: {
      if (res->sink_name.empty()) return;
      pa_operation *op;
      PULSEAUDIO_OP(
          pa_context_get_sink_info_by_name(c, res->sink_name.c_str(),
                                           pa_sink_changed_callback, res),
          "pa_context_get_sink_info_by_name failed");
    } break;

    case PA_SUBSCRIPTION_EVENT_SOURCE: {
      if (res->source_name.empty()) return;
      pa_operation *op;
      PULSEAUDIO_OP(
          pa_context_get_source_info_by_name(c, res->source_name.c_str(),
                                             pa_source_info_callback, res),
          "pa_context_get_source_info_by_name failed");
    } break;

    case PA_SUBSCRIPTION_EVENT_CARD:
      if (index == res->sink_card && index != PA_INVALID_INDEX) {
        query_sink_card(c, res);
      }
      break;

    case PA_SUBSCRIPTION_EVENT_SERVER: {
      pa_operation *op;
      PULSEAUDIO_OP(
          pa_context_get_server_info(c, pa_server_defaults_callback, res),
          "failed to query pulseaudio server info");
    } break;
  }
}

#define PULSEAUDIO_WAIT(COMMAND)                                 \
  {                                                              \
    op = COMMAND;                                                \
    while (pa_operation_get_state(op) == PA_OPERATION_RUNNING) { \
      pa_threaded_mainloop_wait(pulseaudio->mainloop);           \
    }                                                            \
    pa_operation_unref(op);                                      \
  }

void init_pulseaudio(struct text_object *obj) {
  // already initialized
  (void)obj;
  if (pulseaudio != nullptr && pulseaudio->cstate == PULSE_CONTEXT_READY) {
    pulseaudio->ninits++;
    obj->data.opaque = (void *)pulseaudio;
    return;
  }
  pulseaudio = new pulseaudio_c();
  obj->data.opaque = (void *)pulseaudio;
  pulseaudio->ninits++;

  // Create a mainloop API and connection to the default server
  pulseaudio->mainloop = pa_threaded_mainloop_new();
  if (!pulseaudio->mainloop) LOG_ERROR("cannot create pulseaudio mainloop");

  pulseaudio->mainloop_api = pa_threaded_mainloop_get_api(pulseaudio->mainloop);

  if (!pulseaudio->mainloop_api) LOG_ERROR("cannot get mainloop api");

  pulseaudio->context = pa_context_new(pulseaudio->mainloop_api, "Conky Infos");

  // This function defines a callback so the server will tell us its state.
  pa_context_set_state_callback(pulseaudio->context, context_state_cb,
                                pulseaudio);

  // This function connects to the pulse server
  if (pa_context_connect(pulseaudio->context, nullptr, (pa_context_flags_t)0,
                         nullptr) < 0) {
    SYSTEM_ERR("cannot connect to pulseaudio server");
    return;
  }
  pa_threaded_mainloop_start(pulseaudio->mainloop);

  while (pulseaudio->cstate != PULSE_CONTEXT_READY) {
    struct timespec req;
    struct timespec rem;
    req.tv_sec = 1;
    req.tv_nsec = 200000;

    nanosleep(&req, &rem);
  }

  // Initial parameters update

  scoped_pulseaudio_lock lock(pulseaudio->mainloop);
  pa_operation *op;
  PULSEAUDIO_WAIT(pa_context_get_server_info(
      pulseaudio->context, pa_server_info_callback, &pulseaudio->result));

  if (!pulseaudio->result.sink_name.empty()) {
    PULSEAUDIO_WAIT(pa_context_get_sink_info_by_name(
        pulseaudio->context, pulseaudio->result.sink_name.c_str(),
        pa_sink_info_callback, &pulseaudio->result));
  }

  if (!pulseaudio->result.source_name.empty()) {
    PULSEAUDIO_WAIT(pa_context_get_source_info_by_name(
        pulseaudio->context, pulseaudio->result.source_name.c_str(),
        pa_source_info_callback, &pulseaudio->result));
  }
  if (!pulseaudio->result.sink_name.empty() &&
      pulseaudio->result.sink_card != PA_INVALID_INDEX)
    PULSEAUDIO_WAIT(pa_context_get_card_info_by_index(
        pulseaudio->context, pulseaudio->result.sink_card,
        pa_card_info_callback, &pulseaudio->result));

  // get notification when something changes in PA
  pa_context_set_subscribe_callback(pulseaudio->context, subscribe_cb,
                                    &pulseaudio->result);

  if (!(op = pa_context_subscribe(
            pulseaudio->context,
            (pa_subscription_mask_t)(PA_SUBSCRIPTION_MASK_SINK |
                                     PA_SUBSCRIPTION_MASK_SOURCE |
                                     PA_SUBSCRIPTION_MASK_SERVER |
                                     PA_SUBSCRIPTION_MASK_CARD),
            nullptr, NULL))) {
    LOG_ERROR("failed to subscribe to pulseaudio events");
    return;
  }
  pa_operation_unref(op);
}

void free_pulseaudio(struct text_object *obj) {
  pulseaudio_c *puau_int = static_cast<pulseaudio_c *>(obj->data.opaque);

  if (!puau_int) return;

  if (--puau_int->ninits > 0) {
    obj->data.opaque = nullptr;
    return;
  }

  puau_int->cstate = PULSE_CONTEXT_FINISHED;

  if (puau_int->context) {
    pa_context_set_state_callback(puau_int->context, nullptr, NULL);
    pa_context_disconnect(puau_int->context);
    pa_context_unref(puau_int->context);
  }
  if (puau_int->mainloop) {
    pa_threaded_mainloop_stop(puau_int->mainloop);
    pa_threaded_mainloop_free(puau_int->mainloop);
  }
  delete puau_int;
  puau_int = nullptr;
}

struct pulseaudio_default_results get_pulseaudio(struct text_object *obj) {
  pulseaudio_c *puau_int = static_cast<pulseaudio_c *>(obj->data.opaque);
  if (puau_int && puau_int->cstate == PULSE_CONTEXT_READY) {
    scoped_pulseaudio_lock lock(puau_int->mainloop);
    return puau_int->result;
  }
  return pulseaudio_result0;
}

uint8_t puau_vol(struct text_object *obj) {
  return get_pulseaudio(obj).sink_volume;
}

void print_puau_source_volume(struct text_object *obj, char *p,
                              unsigned int p_max_size) {
  // PulseAudio permits amplification above 100%; do not narrow to uint8_t.
  percent_print(p, p_max_size, get_pulseaudio(obj).source_volume);
}

int puau_muted(struct text_object *obj) {
  return get_pulseaudio(obj).sink_mute;
}

int puau_source_running(struct text_object *obj) {
  return get_pulseaudio(obj).source_state == PA_SOURCE_RUNNING;
}

int puau_source_muted(struct text_object *obj) {
  return get_pulseaudio(obj).source_mute;
}

void print_puau_sink_description(struct text_object *obj, char *p,
                                 unsigned int p_max_size) {
  snprintf(p, p_max_size, "%s", get_pulseaudio(obj).sink_description.c_str());
}

void print_puau_sink_active_port_name(struct text_object *obj, char *p,
                                      unsigned int p_max_size) {
  snprintf(p, p_max_size, "%s",
           get_pulseaudio(obj).sink_active_port_name.c_str());
}

void print_puau_sink_active_port_description(struct text_object *obj, char *p,
                                             unsigned int p_max_size) {
  snprintf(p, p_max_size, "%s",
           get_pulseaudio(obj).sink_active_port_description.c_str());
}

void print_puau_card_active_profile(struct text_object *obj, char *p,
                                    unsigned int p_max_size) {
  snprintf(p, p_max_size, "%s",
           get_pulseaudio(obj).card_active_profile_description.c_str());
}

void print_puau_card_name(struct text_object *obj, char *p,
                          unsigned int p_max_size) {
  snprintf(p, p_max_size, "%s", get_pulseaudio(obj).card_name.c_str());
}

double puau_volumebarval(struct text_object *obj) {
  return get_pulseaudio(obj).sink_volume / 100.0f;
}
