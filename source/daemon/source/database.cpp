/* Copyright (C) 2026 ItsJokerZz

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

#include "daemon.h"
#include "json.h"

#include "globals.h"
#include "log.h"
#include "process.h"
#include "sdk_defs.h"
#include "system.h"
#include "system_includes.h"

#include <ctime>
#include <functional>
#include <memory>
#include <sqlite3.h>
#include <variant>

namespace {

constexpr char kDatabases[] = "/system_data/priv/mms/";
constexpr char kMetadata[] = "/system_data/priv/appmeta/";
constexpr char kGames[] = "/user/app/";
constexpr char kAddons[] = "/user/addcont/";
constexpr int kBusyWait = 15000;
constexpr int64_t kAddonInstalled = 0x20000000;
constexpr char kStockNamesFile[] = BACKUPS_DIRECTORY "title_names.json";
constexpr size_t kTitleNameBytes = 128;

using Value = std::variant<std::monostate, int64_t, std::string>;
using Row = std::map<std::string, Value>;
using Texts = std::vector<std::string>;
using Names = std::map<std::string, std::string>;
using NameChange =
    std::function<std::string(const std::string &, const std::string &)>;

std::mutex database_lock;
std::mutex changes_lock;
std::string changed_tables;
std::atomic_int jobs_running{0};

class Database {
public:
  explicit Database(const char *file) : name(file) {
    if (sqlite3_open_v2((std::string(kDatabases) + file).c_str(), &handle,
                        SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK)
      sqlite3_busy_timeout(handle, kBusyWait);
    else
      failed = true;
  }

  ~Database() { sqlite3_close(handle); }

  Database(const Database &) = delete;
  Database &operator=(const Database &) = delete;

  bool ready() const { return !failed; }

  std::string error() const {
    return std::string(name) + ": " + sqlite3_errmsg(handle);
  }

  bool run(const std::string &sql, const std::vector<Value> &values = {},
           std::vector<Texts> *rows = nullptr) {
    sqlite3_stmt *statement = nullptr;

    if (sqlite3_prepare_v2(handle, sql.c_str(), -1, &statement, nullptr)) {
      hen_log(ERROR, "[Database] %s", error().c_str());
      return false;
    }

    for (size_t i = 0; i < values.size(); ++i) {
      const int at = (int)i + 1;

      if (auto *number = std::get_if<int64_t>(&values[i]))
        sqlite3_bind_int64(statement, at, *number);
      else if (auto *text = std::get_if<std::string>(&values[i]))
        sqlite3_bind_text(statement, at, text->data(), (int)text->size(),
                          SQLITE_TRANSIENT);
    }

    int result;

    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
      if (!rows)
        continue;

      Texts &row = rows->emplace_back();

      for (int i = 0; i < sqlite3_column_count(statement); ++i) {
        const auto *text = (const char *)sqlite3_column_text(statement, i);

        row.push_back(text ? text : "");
      }
    }

    sqlite3_finalize(statement);

    if (result != SQLITE_DONE)
      hen_log(ERROR, "[Database] %s", error().c_str());

    return result == SQLITE_DONE;
  }

  std::map<std::string, std::string> columns(const std::string &table) {
    std::map<std::string, std::string> found;
    std::vector<Texts> rows;

    run("pragma table_info(" + table + ")", {}, &rows);

    for (const Texts &row : rows)
      found[row[1]] = row[2];

    return found;
  }

  Texts tables(const char *pattern) {
    Texts found;
    std::vector<Texts> rows;

    run("select name from sqlite_master where type = 'table' and name glob ?",
        {pattern}, &rows);

    for (const Texts &row : rows)
      found.push_back(row[0]);

    return found;
  }

  bool holds(const std::string &table, const Row &wanted) {
    std::vector<Value> values;
    std::vector<Texts> rows;
    std::string sql = "select 1 from " + table + " where ";

    for (const auto &[column, value] : wanted) {
      sql += (values.empty() ? "" : " and ") + column + " = ?";
      values.push_back(value);
    }

    return run(sql + " limit 1", values, &rows) && !rows.empty();
  }

  bool insert(const std::string &table, const Row &row) {
    const std::map<std::string, std::string> known = columns(table);
    std::vector<Value> values;
    std::string names, marks;

    for (const auto &[column, value] : row) {
      if (!known.count(column))
        continue;

      names += (values.empty() ? "" : ", ") + column;
      marks += values.empty() ? "?" : ", ?";
      values.push_back(value);
    }

    return run("insert or ignore into " + table + " (" + names + ") values (" +
                   marks + ")",
               values);
  }

  bool save_copy() {
    mkdir(BACKUPS_DIRECTORY, 0777);

    sqlite3 *copy = nullptr;
    const std::string path = std::string(BACKUPS_DIRECTORY) + name;
    bool saved = false;

    unlink(path.c_str());

    if (sqlite3_open(path.c_str(), &copy) == SQLITE_OK)
      if (sqlite3_backup *job =
              sqlite3_backup_init(copy, "main", handle, "main")) {
        saved = sqlite3_backup_step(job, -1) == SQLITE_DONE;
        saved = sqlite3_backup_finish(job) == SQLITE_OK && saved;
      }

    if (!saved)
      hen_log(ERROR, "[Database] Could not save %s: %s", path.c_str(),
              sqlite3_errmsg(copy));

    sqlite3_close(copy);

    return saved;
  }

  bool change(const std::function<bool()> &work) {
    if (!run("begin immediate"))
      return false;

    if (work() && run("commit"))
      return true;

    run("rollback");

    return false;
  }

private:
  const char *name;
  sqlite3 *handle = nullptr;
  bool failed = false;
};

Row sfo_values(const std::string &sfo) {
  Row values;
  uint32_t header[5];

  if (sfo.size() < sizeof(header) || memcmp(sfo.data(), "\0PSF", 4))
    return values;

  memcpy(header, sfo.data(), sizeof(header));

  for (size_t i = 0; i < header[4]; ++i) {
    struct {
      uint16_t key, format;
      uint32_t length, space, offset;
    } entry;
    const size_t at = sizeof(header) + i * sizeof(entry);

    if (at + sizeof(entry) > sfo.size())
      break;

    memcpy(&entry, sfo.data() + at, sizeof(entry));

    const size_t key = (size_t)header[2] + entry.key;
    const size_t value = (size_t)header[3] + entry.offset;

    if (key >= sfo.size() || value + entry.length > sfo.size())
      continue;

    const std::string name(sfo.data() + key,
                           strnlen(sfo.data() + key, sfo.size() - key));
    const char *data = sfo.data() + value;

    if (entry.format == 0x404 && entry.length == 4) {
      uint32_t number;

      memcpy(&number, data, sizeof(number));
      values[name] = (int64_t)number;
    } else {
      values[name] = std::string(data, strnlen(data, entry.length));
    }
  }

  return values;
}

std::string text_of(const Row &values, const std::string &key) {
  auto found = values.find(key);
  auto *text = found == values.end() ? nullptr
                                     : std::get_if<std::string>(&found->second);

  return text ? *text : std::string();
}

int64_t number_of(const Row &values, const std::string &key) {
  auto found = values.find(key);
  auto *number =
      found == values.end() ? nullptr : std::get_if<int64_t>(&found->second);

  return number ? *number : 0;
}

std::string title_key(int language) {
  char key[16];

  snprintf(key, sizeof(key), "TITLE_%02d", language);

  return key;
}

std::string local_title(const Row &sfo) {
  int32_t language = -1;
  std::string title;

  if (!sceSystemServiceParamGetInt(SYSTEM_SERVICE_PARAM_ID_LANGUAGE, &language))
    title = text_of(sfo, title_key(language));

  return title.empty() ? text_of(sfo, "TITLE") : title;
}

std::string timestamp(time_t when) {
  struct tm parts {};
  char text[32];

  gmtime_r(&when, &parts);
  strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S.000", &parts);

  return text;
}

struct Game {
  std::string id, category;
  Row sfo;
  int64_t size = 0;
  std::string date;

  bool app() const { return category == "gde"; }
};

std::vector<Game> installed_games() {
  std::vector<Game> games;
  Texts ids;

  list_dir(kGames, ids);

  for (const std::string &id : ids) {
    const std::string package = kGames + id + "/app.pkg";
    struct stat file {};

    if (!valid_title_id(id) || stat(package.c_str(), &file))
      continue;

    Game game;

    game.id = id;
    game.sfo = sfo_values(read_text_file(kMetadata + id + "/param.sfo"));

    if (text_of(game.sfo, "TITLE_ID") != id)
      game.sfo = sfo_values(read_package_sfo(package));

    game.category = text_of(game.sfo, "CATEGORY");

    if (text_of(game.sfo, "TITLE_ID") != id || !game.category.starts_with('g'))
      continue;

    if (game.category == "gp" || game.category == "gpe")
      game.category[1] = 'd';

    game.size = file.st_size;
    game.date = timestamp(file.st_mtime);
    games.push_back(game);
  }

  return games;
}

bool add_game_details(Database &db, const Game &game) {
  Row values{{"#_access_index", (int64_t)0},
             {"#_contents_status", (int64_t)0},
             {"#_last_access_time", game.date},
             {"#_mtime", game.date},
             {"#_promote_time", game.date},
             {"#_size", game.size},
             {"#_update_index", (int64_t)0},
             {"#exit_type", (int64_t)0},
             {"ATTRIBUTE_INTERNAL", (int64_t)0},
             {"DISP_LOCATION_1", (int64_t)0},
             {"DISP_LOCATION_2", (int64_t)0},
             {"PT_PARAM", (int64_t)0},
             {"SELF_2MIB_PAGE_AMOUNT", (int64_t)0},
             {"USER_DEFINED_PARAM_1", (int64_t)0},
             {"USER_DEFINED_PARAM_2", (int64_t)0},
             {"USER_DEFINED_PARAM_3", (int64_t)0},
             {"USER_DEFINED_PARAM_4", (int64_t)0},
             {"_contents_ext_type", (int64_t)0},
             {"_contents_location", (int64_t)0},
             {"_current_slot", (int64_t)0},
             {"_disable_live_detail", (int64_t)0},
             {"_hdd_location", (int64_t)0},
             {"_metadata_path", "/user/appmeta/" + game.id},
             {"_org_path", kGames + game.id},
             {"_path_info", (int64_t)0},
             {"_path_info_2", (int64_t)0},
             {"_size_other_hdd", (int64_t)0},
             {"_sort_priority", (int64_t)100},
             {"_uninstallable", (int64_t)1},
             {"_view_category", (int64_t)game.app()},
             {"_working_status", (int64_t)0}};

  for (const auto &[key, value] : game.sfo) {
    if (key == "DEV_FLAG" || key.starts_with("PUBTOOL"))
      continue;

    values[key] = key.starts_with("SERVICE_ID_ADDCONT_ADD_") &&
                          text_of(game.sfo, key).empty()
                      ? Value((int64_t)0)
                      : value;
  }

  values["CATEGORY"] = game.category;

  for (const auto &[key, value] : values)
    if (!db.insert("tbl_appinfo",
                   {{"titleId", game.id}, {"key", key}, {"val", value}}))
      return false;

  return true;
}

bool list_game(Database &db, const std::string &table, const Game &game) {
  Row row{{"titleId", game.id},
          {"contentId", text_of(game.sfo, "CONTENT_ID")},
          {"titleName", local_title(game.sfo)},
          {"metaDataPath", "/user/appmeta/" + game.id},
          {"lastAccessTime", game.date},
          {"contentStatus", (int64_t)0},
          {"onDisc", (int64_t)0},
          {"parentalLevel", number_of(game.sfo, "PARENTAL_LEVEL")},
          {"visible", (int64_t)1},
          {"sortPriority", (int64_t)100},
          {"pathInfo", (int64_t)0},
          {"lastAccessIndex", (int64_t)0},
          {"dispLocation", 5 | number_of(game.sfo, "DISP_LOCATION_1")},
          {"canRemove", (int64_t)1},
          {"category", game.category},
          {"contentType", (int64_t)0},
          {"pathInfo2", (int64_t)0},
          {"presentBoxStatus", (int64_t)0},
          {"entitlement", (int64_t)0},
          {"contentSize", game.size},
          {"installDate", game.date},
          {"platform", (int64_t)0},
          {"uiCategory", game.app() ? "app" : "game"},
          {"disableLiveDetail", (int64_t)0},
          {"linkType", (int64_t)0},
          {"folderType", (int64_t)0},
          {"hddLocation", (int64_t)0},
          {"externalHddAppStatus", (int64_t)0},
          {"mTime", game.date},
          {"freePsPlusContent", (int64_t)0},
          {"entitlementActiveFlag", (int64_t)0},
          {"sizeOtherHdd", (int64_t)0},
          {"entitlementHidden", (int64_t)0},
          {"preorderPlaceholderFlag", (int64_t)0},
          {"entitlementStatusServiceType", (int64_t)0}};

  for (int i = 1; i <= 7; ++i) {
    const std::string number = std::to_string(i);
    const std::string service =
        text_of(game.sfo, "SERVICE_ID_ADDCONT_ADD_" + number);

    if (service.size() > 16)
      row["serviceIdAddCont" + number] = service.substr(7, 9);
  }

  return db.insert(table, row);
}

void tell_changed(const char *database, const Texts &tables) {
  std::lock_guard<std::mutex> guard(changes_lock);

  for (const std::string &table : tables)
    changed_tables += std::string(database) + " " + table + "\n";
}

struct Repair {
  bool checks_games = false;
  size_t games = 0;
  size_t addons = 0;
  std::string error;
};

void repair_games(Repair &repair) {
  Database db("app.db");

  if (!db.ready()) {
    repair.error = db.error();
    return;
  }

  const Texts tables = db.tables("tbl_appbrowse_[0-9]*");
  std::vector<Game> missing;

  if (tables.empty())
    return;

  repair.checks_games = true;

  for (const Game &game : installed_games())
    if (!db.holds("tbl_appinfo", {{"titleId", game.id}, {"key", "TITLE_ID"}}) ||
        std::any_of(tables.begin(), tables.end(), [&](const std::string &t) {
          return !db.holds(t, {{"titleId", game.id}});
        }))
      missing.push_back(game);

  if (missing.empty())
    return;

  const bool saved = db.save_copy() && db.change([&] {
    for (const Game &game : missing) {
      if (!add_game_details(db, game))
        return false;

      for (const std::string &table : tables)
        if (!list_game(db, table, game))
          return false;

      hen_log(INFO, "[Database] Listed %s, %s", game.id.c_str(),
              local_title(game.sfo).c_str());
    }

    return true;
  });

  if (!saved) {
    repair.error = db.error();
    return;
  }

  repair.games = missing.size();
  tell_changed("app.db", tables);
}

std::vector<Row> installed_addons() {
  std::vector<Row> addons;
  Texts ids;

  list_dir(kAddons, ids);

  for (const std::string &id : ids) {
    Texts folders;

    if (valid_title_id(id))
      list_dir(kAddons + id, folders);

    for (const std::string &folder : folders) {
      const std::string package = kAddons + id + "/" + folder + "/ac.pkg";
      struct stat file {};

      if (stat(package.c_str(), &file))
        continue;

      const Row sfo = sfo_values(read_package_sfo(package));
      const std::string content = text_of(sfo, "CONTENT_ID");

      if (content.empty()) {
        hen_log(WARN, "[Database] No details in %s", package.c_str());
        continue;
      }

      Row addon{{"title_id", id},
                {"dir_name", folder},
                {"content_id", content},
                {"title", text_of(sfo, "TITLE")},
                {"version", text_of(sfo, "VERSION")},
                {"attribute", number_of(sfo, "ATTRIBUTE")},
                {"size", (int64_t)file.st_size}};

      for (const auto &[key, value] : sfo)
        if (key.starts_with("TITLE_") && key != "TITLE_ID")
          addon[key] = value;

      addons.push_back(addon);
    }
  }

  return addons;
}

bool list_addon(Database &db, Row addon) {
  std::vector<Texts> columns;
  int language = 0;

  if (!db.run("pragma table_info(addcont)", {}, &columns))
    return false;

  for (const Texts &column : columns) {
    if (column[1].starts_with("titles_"))
      addon[column[1]] = text_of(addon, title_key(language++));

    if (column[1] != "version" || column[2] != "INTEGER")
      continue;

    const Value version = addon["version"];

    addon["version"] = number_of(addon, "attribute") | kAddonInstalled;
    addon["attribute"] = version;
    addon["status"] = (int64_t)0;
  }

  addon.insert(
      {{"status", kAddonInstalled},
       {"iro_tag", (int64_t)0},
       {"ac_version", text_of(addon, "version")},
       {"format_type", (int64_t)0},
       {"option", (int64_t)0},
       {"tool_version", ""},
       {"install_version", (int64_t)kernel_get_fw_version() >> 16 << 48 | 1}});

  return db.insert("addcont", addon);
}

void repair_addons(Repair &repair) {
  std::vector<Row> missing;
  Database db("addcont.db");

  if (!db.ready()) {
    repair.error = db.error();
    return;
  }

  for (const Row &addon : installed_addons())
    if (!db.holds("addcont", {{"content_id", addon.at("content_id")}}))
      missing.push_back(addon);

  if (missing.empty())
    return;

  const bool saved = db.save_copy() && db.change([&] {
    for (const Row &addon : missing) {
      if (!list_addon(db, addon))
        return false;

      hen_log(INFO, "[Database] Listed the DLC %s, %s",
              text_of(addon, "content_id").c_str(),
              text_of(addon, "title").c_str());
    }

    return true;
  });

  if (!saved) {
    repair.error = db.error();
    return;
  }

  repair.addons = missing.size();
  tell_changed("addcont.db", {"addcont"});
}

std::string counted(size_t count, const char *one, const char *many) {
  return std::to_string(count) + " " + (count == 1 ? one : many);
}

void run_repair() {
  Repair repair;

  repair_games(repair);

  if (repair.error.empty())
    repair_addons(repair);

  const bool failed = !repair.error.empty();
  const std::string games = counted(repair.games, "game", "games") + " and ";
  std::string message = repair.checks_games
                            ? "Nothing to repair. Every installed game and DLC "
                              "is in the database"
                            : "Nothing to repair. Every installed DLC is in "
                              "the database";

  if (failed)
    message = "The database could not be repaired";
  else if (repair.games || repair.addons)
    message = "Database repaired. Added " +
              (repair.checks_games ? games : std::string()) +
              std::to_string(repair.addons) + " DLC";

  hen_log(failed ? ERROR : PASS, "[Database] %s%s%s", message.c_str(),
          failed ? ": " : "", repair.error.c_str());
  notify("%s", message.c_str());
}

bool rename_fields(std::string &text, const NameChange &change) {
  nlohmann::json root = nlohmann::json::parse(text, nullptr, false);

  if (!root.is_object() || !root["field_list"].is_array())
    return false;

  bool changed = false;

  for (nlohmann::json &field : root["field_list"]) {
    if (!field.is_object() || !field["key"].is_string() ||
        !field["data"].is_string())
      continue;

    const std::string key = field["key"].get<std::string>();
    const std::string value = field["data"].get<std::string>();

    if (key != "TITLE" && (key.size() != 8 || !key.starts_with("TITLE_") ||
                           !isdigit((unsigned char)key[6])))
      continue;

    const std::string name = change("AppInfoJson." + key, value);

    if (name == value)
      continue;

    field["data"] = name;
    field["size"] = name.size();
    changed = true;
  }

  if (changed)
    text = root.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

  return changed;
}

class NameTable {
public:
  NameTable(Database &database, const std::string &name, const std::string &id,
            const NameChange &function)
      : db(database), table(name), title(id), change(function) {}

  bool update(const char *column, const char *label, const std::string &where) {
    std::vector<Texts> rows;

    if (!db.run(std::string("select rowid, ") + column + ", " + label +
                    " from " + table + " where " + where,
                {title}, &rows))
      return false;

    for (const Texts &row : rows) {
      const std::string place = table + "." + row[2];
      std::string value = row[1];

      if (row[2] == "AppInfoJson")
        rename_fields(value,
                      [&](const std::string &key, const std::string &name) {
                        return change(table + "." + key, name);
                      });
      else if (!value.empty())
        value = change(place, value);

      if (value == row[1])
        continue;

      if (!db.run("update " + table + " set " + column + " = ? where rowid = ?",
                  {value, (int64_t)strtoll(row[0].c_str(), nullptr, 10)}))
        return false;

      touched = true;
    }

    return true;
  }

  bool touched = false;

private:
  Database &db;
  const std::string &table;
  const std::string &title;
  const NameChange &change;
};

bool change_names(Database &db, const std::string &id, const NameChange &change,
                  Texts &changed) {
  const Texts icons = db.tables("tbl_concepticoninfo_*");

  for (const std::string &table : db.tables("tbl_*")) {
    const std::map<std::string, std::string> columns = db.columns(table);
    NameTable names(db, table, id, change);
    bool ok = true;

    if (columns.count("titleId") && columns.count("titleName"))
      ok = names.update("titleName", "'titleName'", "titleId = ?");

    if (columns.count("titleId") && columns.count("AppInfoJson"))
      ok = ok && names.update("AppInfoJson", "'AppInfoJson'", "titleId = ?");

    if (columns.count("titleId") && columns.count("key") &&
        columns.count("val"))
      ok = ok && names.update("val", "key",
                              "titleId = ? and (key = 'TITLE' or key glob "
                              "'TITLE_[0-9][0-9]')");

    if (columns.count("primaryTitleId"))
      for (const char *column : {"primaryTitleName", "conceptName"})
        if (columns.count(column))
          ok = ok &&
               names.update(column, (std::string("'") + column + "'").c_str(),
                            "primaryTitleId = ?");

    if (!columns.count("primaryTitleId") && columns.count("localConceptId") &&
        columns.count("conceptName") && !icons.empty())
      ok = ok && names.update("conceptName", "'conceptName'",
                              "localConceptId in (select localConceptId from " +
                                  icons[0] + " where primaryTitleId = ?)");

    if (columns.count("local_concept_id") && columns.count("key") &&
        columns.count("val"))
      ok = ok &&
           names.update("val", "key",
                        "local_concept_id in (select local_concept_id from " +
                            table +
                            " where key = 'primary_title_id' and val = ?) and "
                            "(key = 'concept_name' or key glob "
                            "'concept_name_[0-9][0-9]')");

    if (!ok)
      return false;

    if (names.touched)
      changed.push_back(table);
  }

  return true;
}

nlohmann::json read_names(const char *path) {
  nlohmann::json names =
      nlohmann::json::parse(read_text_file(path), nullptr, false);

  return names.is_object() ? names : nlohmann::json::object();
}

bool save_names(const char *path, const nlohmann::json &names) {
  const std::string text =
      names.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) +
      "\n";

  return write_asset(path, (const uint8_t *)text.data(), text.size());
}

std::string stock_name(const nlohmann::json &stock, const std::string &id) {
  if (stock.contains(id) && stock[id].is_object())
    for (const auto &[place, name] : stock[id].items())
      if (place.ends_with(".titleName") && name.is_string())
        return name.get<std::string>();

  return {};
}

bool apply_name(const std::string &id, const std::string &previous,
                const std::string &name, nlohmann::json &stock) {
  const nlohmann::json saved =
      stock.contains(id) ? stock[id] : nlohmann::json::object();
  nlohmann::json kept = saved;

  const NameChange change = [&](const std::string &place,
                                const std::string &value) -> std::string {
    if (value != previous && value != name)
      kept[place] = value;

    if (!name.empty())
      return name;

    return value == previous && saved.contains(place) &&
                   saved[place].is_string()
               ? saved[place].get<std::string>()
               : value;
  };

  for (const char *file : {"appinfo.db", "app.db"}) {
    if (!path_exists((std::string(kDatabases) + file).c_str()))
      continue;

    Database db(file);
    Texts changed;

    if (!db.ready()) {
      hen_log(ERROR, "[Rename] %s", db.error().c_str());
      return false;
    }

    bool differs = false;

    change_names(
        db, id,
        [&](const std::string &place, const std::string &value) {
          differs |= change(place, value) != value;
          return value;
        },
        changed);

    if (!differs)
      continue;

    if (!db.change([&] {
          if (!change_names(db, id, change, changed))
            return false;

          if (kept == saved)
            return true;

          stock[id] = kept;
          mkdir(BACKUPS_DIRECTORY, 0777);

          return save_names(kStockNamesFile, stock);
        }))
      return false;

    tell_changed(file, changed);
  }

  return true;
}

std::string shown_name(const std::string &id) {
  Database db("app.db");
  Texts changed;
  std::string shown;

  if (db.ready())
    change_names(
        db, id,
        [&](const std::string &place, const std::string &value) {
          if (place.ends_with(".titleName"))
            shown = value;

          return value;
        },
        changed);

  return shown;
}

void run_rename(const std::string &id, std::string name) {
  nlohmann::json names = read_names(TITLE_NAMES_FILE);
  nlohmann::json stock = read_names(kStockNamesFile);
  const std::string previous = names.contains(id) && names[id].is_string()
                                   ? names[id].get<std::string>()
                                   : std::string();

  const std::string own = stock_name(stock, id);

  if (name == (own.empty() ? shown_name(id) : own))
    name.clear();

  if (name == previous)
    return;

  if (!apply_name(id, previous, name, stock)) {
    notify("The name could not be changed");
    return;
  }

  if (name.empty()) {
    names.erase(id);
    stock.erase(id);
    save_names(kStockNamesFile, stock);
    hen_log(INFO, "[Rename] %s has its own name again", id.c_str());
  } else {
    names[id] = name;
    hen_log(INFO, "[Rename] %s is now called %s", id.c_str(), name.c_str());
  }

  save_names(TITLE_NAMES_FILE, names);
}

void restore_custom_names() {
  nlohmann::json stock = read_names(kStockNamesFile);

  for (const auto &[id, name] : title_names())
    apply_name(id, name, name, stock);
}

void *job_thread(void *argument) {
  const std::unique_ptr<std::function<void()>> work(
      static_cast<std::function<void()> *>(argument));

  {
    std::lock_guard<std::mutex> guard(database_lock);

    (*work)();
  }

  --jobs_running;

  return nullptr;
}

bool start_job(const std::function<void()> &work) {
  auto *job = new std::function<void()>(work);

  ++jobs_running;

  if (spawn_thread(job_thread, job))
    return true;

  --jobs_running;
  delete job;

  return false;
}

}

std::map<std::string, std::string> title_names() {
  const nlohmann::json saved = read_names(TITLE_NAMES_FILE);
  Names names;

  for (const auto &[id, name] : saved.items())
    if (valid_title_id(id) && name.is_string() &&
        !name.get<std::string>().empty())
      names[id] = name.get<std::string>();

  return names;
}

bool repair_database() { return start_job(run_repair); }

bool rename_title(const std::string &id, const std::string &text) {
  const std::string name = trim_text(clean_utf8(text, kTitleNameBytes));

  return valid_title_id(id) && start_job([=] { run_rename(id, name); });
}

bool refresh_title_names() {
  return !title_names().empty() && start_job(restore_custom_names);
}

bool database_changes(std::string &tables) {
  if (jobs_running)
    return false;

  std::lock_guard<std::mutex> guard(changes_lock);

  tables.swap(changed_tables);
  changed_tables.clear();

  return true;
}
