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
#include "log.h"
#include "sdk_defs.h"
#include "system.h"
#include "system_includes.h"

#include "defs.h"
#include "funcs.h"
#include "helpers.h"
#include "toolbox_internal.h"
#include "utilities.h"

namespace {

using Request = std::vector<ArgValue>;

constexpr int64_t kNamesDelay = 60000;
constexpr useconds_t kAnswerWait = 250000;

std::mutex tables_lock;
std::vector<std::string> changed_tables;
std::atomic<bool> tables_changed{false};

void *database_thread(void *argument) {
  const std::unique_ptr<Request> request(static_cast<Request *>(argument));
  std::string answer;

  if (!ipc_send(ACTION, *request)) {
    notify("The database could not be changed");
    return nullptr;
  }

  do {
    usleep(kAnswerWait);

    if (!ipc_send(ACTION, {(int32_t)ACTION_DATABASE_CHANGES}, &answer))
      return nullptr;
  } while (answer == "busy");

  std::lock_guard<std::mutex> guard(tables_lock);

  for (const std::string &table : split_lines(answer))
    changed_tables.push_back(table);

  tables_changed = true;

  return nullptr;
}

void change_database(const Request &arguments) {
  auto *request = new Request(arguments);
  pthread_t thread;
  const int result = pthread_create(&thread, nullptr, database_thread, request);

  if (!result) {
    pthread_detach(thread);
    return;
  }

  hen_log(ERROR, "[Database] Could not start the request: %s",
          sce_error(result).c_str());
  delete request;
}

}

void repair_database() { change_database({(int32_t)ACTION_REPAIR_DATABASE}); }

void change_title_name(const std::string &id, const std::string &name) {
  change_database({(int32_t)ACTION_RENAME_TITLE, id, name});
}

void post_database_changes() {
  static const int64_t names_at = uptime_ms() + kNamesDelay;
  static bool names_checked = false;

  if (!names_checked && uptime_ms() >= names_at) {
    names_checked = true;
    change_database({(int32_t)ACTION_RENAME_TITLE});
  }

  if (!tables_changed.exchange(false))
    return;

  std::vector<std::string> tables;

  {
    std::lock_guard<std::mutex> guard(tables_lock);

    tables.swap(changed_tables);
  }

  MonoImage *image = get_dll_image("Sce.Vsh.Accessor.Db.Notify.dll");
  MonoClass *notifier =
      image ? mono_class_from_name(image, "Sce.Vsh.Accessor.Db.Notify",
                                   "DbNotify")
            : nullptr;
  MonoMethod *post = find_method(notifier, "Post", 2);

  for (const std::string &line : tables) {
    const size_t space = line.find(' ');

    if (space == std::string::npos)
      continue;

    const std::string path = std::string("/") +
                             sceKernelGetFsSandboxRandomWord() + "/priv/mms/" +
                             line.substr(0, space);
    const std::string table = line.substr(space + 1);
    MonoRoot database((MonoObject *)mono_string_new(Root_Domain, path.c_str()));
    MonoRoot name((MonoObject *)mono_string_new(Root_Domain, table.c_str()));
    void *arguments[] = {database.get(), name.get()};
    int ok = 0;

    invoke_managed(post, nullptr, arguments, &ok);
    hen_log(ok ? DEBUG : WARN, "[Database] %s %s",
            ok ? "Refreshed" : "Could not refresh", table.c_str());
  }
}
