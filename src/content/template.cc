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
#include <cctype>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "../conky.h"
#include "../logging.h"

namespace {
using buffer = std::unique_ptr<char, decltype(&std::free)>;

void resize(buffer &text, size_t size) {
  auto *resized = static_cast<char *>(std::realloc(text.get(), size));
  if (!resized) { throw std::bad_alloc(); }
  text.release();
  text.reset(resized);
}

conky::simple_config_setting<std::string> _template[10] = {
    {"template0", std::string(), true}, {"template1", std::string(), true},
    {"template2", std::string(), true}, {"template3", std::string(), true},
    {"template4", std::string(), true}, {"template5", std::string(), true},
    {"template6", std::string(), true}, {"template7", std::string(), true},
    {"template8", std::string(), true}, {"template9", std::string(), true}};
}  // namespace

/* backslash_escape - do the actual substitution task for template objects
 *
 * The field templates is used for substituting the \N occurrences. Set it to
 * nullptr to leave them as they are.
 */
static std::string backslash_escape(const char *src,
                                    const std::vector<std::string> *templates) {
  std::string result;
  result.reserve(strlen(src));
  for (const char *p = src; *p; ++p) {
    switch (*p) {
      case '\\':
        if (*(p + 1) == 0) { break; }
        if (*(p + 1) == '\\') {
          result += '\\';
          p++;
        } else if (*(p + 1) == ' ') {
          result += ' ';
          p++;
        } else if (*(p + 1) == 'n') {
          result += '\n';
          p++;
        } else if (templates != nullptr) {
          unsigned int tmpl_num;
          int digits;
          if ((sscanf(p + 1, "%u%n", &tmpl_num, &digits) <= 0) ||
              (tmpl_num > templates->size())) {
            break;
          }
          if (tmpl_num == 0) {
            USER_ERR(
                "invalid template argument \\0; arguments must start at \\1");
          }
          result += (*templates)[tmpl_num - 1];
          p += digits;
        }
        break;
      default:
        result += *p;
        break;
    }
  }
  return result;
}

/* handle_template_object - core logic of the template object
 *
 * use config variables like this:
 * template1 = "$\1\2"
 * template2 = "\1: ${fs_bar 4,100 \2} ${fs_used \2} / ${fs_size \2}"
 *
 * and use them like this:
 * ${template1 node name}
 * ${template2 root /}
 * ${template2 cdrom /mnt/cdrom}
 */
static std::optional<std::string> handle_template(const char *tmpl,
                                                  const char *args,
                                                  lua::state &config) {
  unsigned int template_idx;
  if (sscanf(tmpl, "template%u", &template_idx) != 1 ||
      template_idx >= MAX_TEMPLATES) {
    return std::nullopt;
  }

  std::vector<std::string> values;
  if (args != nullptr) {
    const buffer input(strdup(args), std::free);
    auto *args_dup = input.get();
    auto *p = args_dup;
    while (*p != 0) {
      while ((*p != 0) && (*p == ' ' && (p == args_dup || *(p - 1) != '\\'))) {
        p++;
      }
      if (p > args_dup && *(p - 1) == '\\') { p--; }
      const auto *token = p;
      while ((*p != 0) && (*p != ' ' || (p > args_dup && *(p - 1) == '\\'))) {
        p++;
      }
      if (*p != 0) {
        (*p) = '\0';
        p++;
      }
      auto value = backslash_escape(token, nullptr);
      LOG_TRACE("{}: substituted arg '{}' to '{}'", tmpl, token, value);
      values.push_back(std::move(value));
    }
  }

  auto result = backslash_escape(_template[template_idx].get(config).c_str(),
                                 args ? &values : nullptr);
  LOG_DEBUG("substituted {}, output is '{}'", tmpl, result);
  return result;
}

/* Search inbuf and replace all found template object references
 * with the substituted value. */
char *find_and_replace_templates(const char *inbuf, lua::state &config,
                                 bool strict) {
  size_t outlen = strlen(inbuf) + 1;
  buffer outbuf(static_cast<char *>(malloc(outlen)), std::free);
  const buffer input(strdup(inbuf), std::free);
  auto *o = outbuf.get();
  auto *p = input.get();
  while (*p != 0) {
    char *templ, *args;
    while ((*p != 0) && *p != '$') { *(o++) = *(p++); }

    if ((*p) == 0) { break; }

    if ((static_cast<int>(strncmp(p, "$template", strlen("$template")) != 0) !=
         0) &&
        (strncmp(p, "${template", strlen("${template")) != 0)) {
      *(o++) = *(p++);
      continue;
    }

    if (*(p + 1) == '{') {
      p += 2;
      templ = p;
      while ((*p != 0) && (isspace(static_cast<unsigned char>(*p)) == 0) &&
             *p != '{' && *p != '}') {
        p++;
      }
      if (*p == '}') {
        args = nullptr;
      } else {
        args = p;
      }

      int stack = 1;
      while ((*p != 0) && stack > 0) {
        if (*p == '{') {
          stack++;
        } else if (*p == '}') {
          stack--;
        }
        p++;
      }
      if (stack == 0) {
        // stack is empty. that means the previous char was }, so we zero it
        *(p - 1) = '\0';
      } else {
        // we ran into the end of string without finding a closing }, bark
        USER_ERR("cannot find a closing '}}' in template expansion");
      }
    } else {
      templ = p + 1;
      p += strlen("$template");
      while ((*p != 0) && (isdigit(static_cast<unsigned char>(*p)) != 0)) {
        p++;
      }
      args = nullptr;
    }
    if (auto expansion = handle_template(templ, args, config)) {
      if (!expansion->empty()) {
        const auto offset = o - outbuf.get();
        outlen += expansion->size();
        resize(outbuf, outlen);
        o = outbuf.get() + offset;
        memcpy(o, expansion->data(), expansion->size());
        o += expansion->size();
      }
    } else {
      if (strict) { USER_ERR("invalid template reference '{}'", templ); }
      LOG_ERROR("failed to handle template '{}' with args '{}'", templ,
                args ? args : "(none)");
    }
  }
  *o = '\0';
  return outbuf.release();
}

/* check text for any template object references */
int text_contains_templates(const char *text) {
  if (strcasestr(text, "${template") != nullptr) { return 1; }
  if (strcasestr(text, "$template") != nullptr) { return 1; }
  return 0;
}
