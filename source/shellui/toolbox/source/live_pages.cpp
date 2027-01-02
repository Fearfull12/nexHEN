/*
Copyright (C) 2026 ItsJokerZz

This program is free software; you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the
Free Software Foundation; either version 3, or (at your option) any
later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; see the file COPYING. If not, see
<http://www.gnu.org/licenses/>.
*/

#include "globals.h"
#include "ipc.h"
#include "shellui.h"
#include "system.h"
#include "system_includes.h"
#include "xml.h"

#include "defs.h"
#include "funcs.h"
#include "helpers.h"
#include "hooks_internal.h"
#include "toolbox_internal.h"
#include "ui.h"

#include <mutex>

#ifdef __PROSPERO__

static constexpr unsigned kRescanSeconds = 5;
static constexpr unsigned kSlowListSeconds = 3;

static std::mutex watch_mutex;
static WatchedPage watched;
static bool updated = false;

bool page_updated(const WatchedPage &shown) {
  std::lock_guard<std::mutex> guard(watch_mutex);

  if (watched != shown) {
    watched = shown;
    updated = false;
  }

  return std::exchange(updated, false);
}

static bool read_list(std::string &state, const std::vector<ArgValue> &args) {
  std::string blob;

  if (!ipc_send(LIST, args, &blob))
    return false;

  state += blob + '\n';

  return true;
}

static bool shows_processes(const std::string &key) {
  return key.starts_with(kPluginAutoFile) &&
         lists_processes(key.substr(strlen(kPluginAutoFile)));
}

static bool page_state(const WatchedPage &page, std::string &state) {
  const std::string &key = page.key;
  const std::string folders = kStorageFolderFile;
  const std::string title =
      page.title.empty() ? running_title_id() : page.title;

  state = title + '\n' + read_text_file(CONFIG_INI) + '\n';

  if (key == "pkg" || key == "pkg_queue" ||
      key.starts_with(kPackageSourceFile)) {
    if (!read_list(state, {(int32_t)LIST_PKGS}))
      return false;

    state += package_queue_state();

    return true;
  }

  if (key == "payloads" || key == "auto_payloads" ||
      key.starts_with(folders + kPayloadFolderKey))
    return read_list(state, {(int32_t)LIST_PAYLOADS});

  if (key == "patches")
    return title.empty() ||
           read_list(state, {(int32_t)LIST_PATCHES, false, title});

  if (key == "cheats" && !read_list(state, {(int32_t)LIST_CHEATS}))
    return false;

  if (shows_processes(key) && !read_list(state, {(int32_t)LIST_PROCESSES}))
    return false;

  if (key == "cheats" || key == "plugins" || key.starts_with(kPluginAutoFile) ||
      key.starts_with(folders + kPluginFolderKey))
    return read_list(state, {(int32_t)LIST_PLUGINS});

  return true;
}

void watch_open_page() {
  static WatchedPage current;
  static std::string known;
  static unsigned seconds;
  WatchedPage page;

  {
    std::lock_guard<std::mutex> guard(watch_mutex);

    page = watched;
  }

  if (page != current) {
    current = page;
    known.clear();
    seconds = 0;
  }

  if (page.id.empty())
    return;

  if (seconds && !(seconds % kRescanSeconds))
    rescan_storage_for(page.key);

  const bool slow = page.key == "patches" || shows_processes(page.key);

  if (seconds++ % (slow ? kSlowListSeconds : 1))
    return;

  std::string state;

  if (!page_state(page, state) || state == known)
    return;

  known = state;

  std::lock_guard<std::mutex> guard(watch_mutex);

  if (watched == page)
    updated = true;
}

#endif
