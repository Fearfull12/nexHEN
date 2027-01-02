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

#include "log.h"
#include "system_includes.h"

#include "defs.h"
#include "funcs.h"
#include "helpers.h"
#include "hooks_internal.h"
#include "shellui_hooks.h"
#include "ui.h"
#include "utilities.h"

#ifdef __ORBIS__

static constexpr struct {
  const char *method;
  int argc;
} queries[] = {
    {"GetTitleListQuery", 2},       {"GetTitleQuery", 2},
    {"GetGroupListQuery", 3},       {"GetGroupQuery", 3},
    {"GetTitleTrophyListQuery", 3}, {"GetAddonTrophyListQuery", 4},
    {"GetTrophyQuery", 3},
};

static unsigned query_hooks[std::size(queries)];

static bool fill_missing_time(std::string &query, const std::string &column) {
  const std::string field = column + " as " + column;
  size_t start = query.find(field);

  if (start == std::string::npos)
    return false;

  size_t from = query.find("FROM ");
  std::string table =
      from == std::string::npos ? std::string{} : query.substr(from + 5);

  table.resize(std::min(table.find_first_of(" \r\n\t;"), table.size()));

  if (table.empty() || table[0] == '(') {
    static bool reported = false;

    if (!reported) {
      reported = true;
      hen_log(WARN, "[Trophies] No table in the query, missing dates stay: %s",
              query.c_str());
    }

    return false;
  }

  query.replace(start, field.size(),
                "CASE WHEN " + column + " > '0001-12-31' THEN " + column +
                    " ELSE (SELECT (SELECT " + column + "_uc FROM " + table +
                    " AS saved WHERE saved.id = item.item_id) FROM (SELECT id "
                    "AS item_id, " +
                    column + " AS " + column + "_uc) AS item) END AS " +
                    column);

  return true;
}

template <size_t Index>
static MonoString *query_detour(uint64_t a, uint64_t b, uint64_t c,
                                uint64_t d) {
  MonoHookScope active;
  MonoString *result =
      original<MonoString *(*)(uint64_t, uint64_t, uint64_t, uint64_t)>(
          query_hooks[Index])(a, b, c, d);
  std::string query = Mono_to_String(result);

  return fill_missing_time(query, "time_unlocked") ||
                 fill_missing_time(query, "time_last_update")
             ? mono_string_new(Root_Domain, query.c_str())
             : result;
}

template <size_t... Index>
static unsigned add_query_hooks(MonoImage *platform,
                                std::index_sequence<Index...>) {
  return (add_feature(platform, "Sce.Vsh.ShellUI.Trophy",
                      "TrophyStorageNativeCall", queries[Index].method,
                      queries[Index].argc, (void *)&query_detour<Index>,
                      &query_hooks[Index]) +
          ...);
}

void queue_trophy_hooks(MonoImage *platform) {
  unsigned added =
      add_query_hooks(platform, std::make_index_sequence<std::size(queries)>{});

  if (added != std::size(queries))
    hen_log(WARN,
            "[Trophies] Hooked %u of %zu trophy queries; trophies may show no "
            "date",
            added, std::size(queries));
}

#endif
