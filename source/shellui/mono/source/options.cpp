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

// Mono/PUI features ported from OSM-Made/Orbis-Toolbox.

#include "json.h"

#include "config.h"
#include "ipc.h"
#include "log.h"
#include "payload.h"
#include "playtime.h"
#include "process.h"
#include "sdk_defs.h"
#include "system.h"
#include "system_includes.h"
#include "version.h"

#include "defs.h"
#include "folders.h"
#include "funcs.h"
#include "helpers.h"
#include "hooks_internal.h"
#include "nav_patch.h"
#include "overlay.h"
#include "shellui_hooks.h"
#include "toolbox_internal.h"
#include "ui.h"
#include "utilities.h"

#include <cmath>
#include <deque>
#include <sys/syscall.h>

namespace {

struct title_name_cache {
  std::mutex lock;
  bool loaded = false;
  std::map<std::string, std::string> names;
};

title_name_cache &cached_title_names() {
  static title_name_cache cache;

  return cache;
}

void forget_title_names() {
  title_name_cache &cache = cached_title_names();
  std::lock_guard<std::mutex> guard(cache.lock);

  cache.loaded = false;
}

std::string custom_title_name(const std::string &id) {
  title_name_cache &cache = cached_title_names();
  std::lock_guard<std::mutex> guard(cache.lock);

  if (!cache.loaded) {
    cache.names = load_title_names();
    cache.loaded = true;
  }

  auto found = cache.names.find(id);

  return found == cache.names.end() ? std::string() : found->second;
}

constexpr size_t kTitleNameBytes = 128;
constexpr char kRenameUri[] = NAME "?Rename";

bool rename_target(const std::string &id) {
  return id.size() == 9 && std::all_of(id.begin(), id.end(), [](char c) {
           return isalnum((unsigned char)c);
         });
}

std::string stock_title_name(const std::string &id) {
  for (const InstalledTitle &title : read_title_list(false))
    if (title.id == id)
      return title.name;

  return {};
}

std::string clean_title_name(const std::string &text) {
  std::string name;

  for (unsigned char c : text)
    if (c >= 0x20 && c != 0x7f)
      name += (char)c;

  size_t first = name.find_first_not_of(' ');

  if (first == std::string::npos)
    return {};

  name = name.substr(first, name.find_last_not_of(' ') - first + 1);

  if (name.size() > kTitleNameBytes) {
    name.resize(kTitleNameBytes);

    while (!name.empty() && ((unsigned char)name.back() & 0xC0) == 0x80)
      name.pop_back();

    if (!name.empty() && (unsigned char)name.back() >= 0xC0)
      name.pop_back();
  }

  return name;
}

bool save_title_names(const std::map<std::string, std::string> &names) {
  std::string text = nlohmann::json(names).dump(2) + "\n";
  std::string temp = std::string(TITLE_NAMES_FILE) + ".tmp";
  FILE *file = fopen(temp.c_str(), "wb");

  if (!file) {
    hen_log(ERROR, "[Rename] Could not create %s: %s", temp.c_str(),
            sce_error(errno).c_str());
    return false;
  }

  bool written = fwrite(text.data(), 1, text.size(), file) == text.size();

  written = fclose(file) == 0 && written;

  if (!written || rename(temp.c_str(), TITLE_NAMES_FILE) != 0) {
    hen_log(ERROR, "[Rename] Could not write %s: %s", TITLE_NAMES_FILE,
            sce_error(errno).c_str());
    remove(temp.c_str());
    return false;
  }

  return true;
}

void set_title_name(const std::string &id, const std::string &text) {
  std::map<std::string, std::string> names = load_title_names();
  std::string name = clean_title_name(text);

  if (name.empty() || name == stock_title_name(id)) {
    if (!names.erase(id))
      return;

    hen_log(INFO, "[Rename] %s has its own name again", id.c_str());
  } else if (names[id] == name) {
    return;
  } else {
    names[id] = name;
    hen_log(INFO, "[Rename] %s is now shown as %s", id.c_str(), name.c_str());
  }

  if (!save_title_names(names))
    return;

  forget_title_names();

#ifdef __ORBIS__
  refresh_home_titles();
#endif
#ifdef __PROSPERO__
  refresh_home_folders();
  push_title_names();
#endif
}
}

std::map<std::string, std::string> load_title_names() {
  std::map<std::string, std::string> names;
  nlohmann::json root =
      nlohmann::json::parse(read_text_file(TITLE_NAMES_FILE), nullptr, false);

  if (!root.is_object())
    return names;

  for (auto &[id, name] : root.items())
    if (rename_target(id) && name.is_string() &&
        !name.get<std::string>().empty())
      names[id] = name.get<std::string>();

  return names;
}

void rename_title(const std::string &id, std::function<void()> finished) {
  if (!rename_target(id)) {
    hen_log(WARN, "[Rename] No title to rename");

    if (finished)
      finished();

    return;
  }

  std::map<std::string, std::string> names = load_title_names();
  auto custom = names.find(id);
  std::string initial =
      custom != names.end() ? custom->second : stock_title_name(id);

  hen_log(INFO, "[Rename] Asking for a new name for %s (now %s)", id.c_str(),
          initial.c_str());
  request_keyboard("Rename", initial, kTitleNameBytes, 0, true,
                   [id, finished](bool accepted, const std::string &text) {
                     if (accepted)
                       set_title_name(id, text);

                     if (finished)
                       finished();
                   });
}

bool handle_rename_uri(const std::string &uri) {
  size_t at = uri.find(kRenameUri);

  if (at == std::string::npos)
    return false;

  size_t key = uri.find("titleid=", at);

  rename_title(key == std::string::npos ? "" : uri.substr(key + 8, 9));

  return true;
}

std::string rename_option_uri(const std::string &id) {
  return std::string(kRenameUri) + "&titleid=" + id;
}

#ifdef __ORBIS__

unsigned option_quit_hook, option_build_hook, option_add_hook;
unsigned title_name_hook;
static MonoObject *option_cheats_owner;
void (*option_add)(MonoObject *, MonoString *, uint64_t, uint64_t, MonoString *,
                   MonoString *);
unsigned option_press_hook, option_titles_hook;
MonoClass *option_item_class;

constexpr char kCheatsOption[] = "★ Cheats & Patches";
constexpr char kDeleteUpdateOption[] = "★ Delete Update";
constexpr size_t kOptionLinks = 32;

struct OptionLink {
  uint32_t item;
  std::string target;
};

static std::deque<OptionLink> option_links;

static void link_option(MonoObject *item, const std::string &target) {
  if (!item)
    return;

  if (option_links.size() == kOptionLinks) {
    release_handle(&option_links.front().item);
    option_links.pop_front();
  }

  option_links.push_back({mono_gchandle_new(item, 0), target});
}

void release_option_links() {
  for (OptionLink &link : option_links)
    release_handle(&link.item);

  option_links.clear();
}

static bool new_option(MonoObject *factory, MonoString *title, const char *text,
                       const std::string &target) {
  MonoRoot label((MonoObject *)mono_string_new(Root_Domain, text));

  if (!label.get())
    return false;

  if (option_add) {
    MonoRoot uri((MonoObject *)mono_string_new(Root_Domain, target.c_str()));

    if (!uri.get())
      return false;

    option_add(factory, (MonoString *)label.get(), 0, 0, title,
               (MonoString *)uri.get());

    return true;
  }

  MonoRoot item(new_instance(option_item_class));
  MonoObject *list = get_field_value(factory, "m_menuItemList");

  if (!item.get() || !list ||
      !set_property_value(item.get(), "Text", label.get()))
    return false;

  void *args[] = {item.get()};
  int ok = 0;

  invoke_managed(find_method(mono_object_get_class(list), "Add", 1), list, args,
                 &ok);

  if (ok)
    link_option(item.get(), target);

  return ok;
}

static bool game_title(const std::string &id) {
  static constexpr const char *games[] = {"CUSA", "SCES", "SCUS", "SLES",
                                          "SLPM", "SLPS", "SLUS"};

  for (const char *prefix : games)
    if (id.compare(0, 4, prefix) == 0)
      return true;

  return false;
}

static std::string cheats_target(const std::string &id) {
  return "pssettings:play?mode=settings&function=nexhen_toolbox&section=cheats&"
         "titleid=" +
         id;
}

static std::string delete_update_target(const std::string &id) {
  return "appinst:pat-uninstall?titleid=" + id;
}

static void add_cheats_option(MonoObject *factory, MonoString *title) {
  if (new_option(factory, title, kCheatsOption,
                 cheats_target(Mono_to_String(title))))
    option_cheats_owner = factory;
}

static void add_delete_update_option(MonoObject *factory, MonoString *title,
                                     const std::string &id) {
  if (id.size() != 9)
    return;

  for (char c : id)
    if (!isalnum((unsigned char)c))
      return;

  new_option(factory, title, kDeleteUpdateOption, delete_update_target(id));
}

static void add_rename_option(MonoObject *factory, MonoString *title,
                              const std::string &id) {
  const std::string target =
      "pssettings:play?mode=settings&function=nexhen_toolbox&section=rename&"
      "titleid=" +
      id;

  new_option(factory, title, "★ Rename", target);
}

constexpr int kInfoVersion = 2;
constexpr int kInfoSize = 3;
constexpr int kInfoDownload = 6;
constexpr int kInfoStarting = 7;
constexpr const char *kInfoSpace = "Sce.Vsh.ShellUI.ContentInformation";

static std::string shown_play_time(const std::string &id) {
  const std::map<std::string, play_record> records = load_play_time();
  auto found = records.find(id);

  return found == records.end() || !found->second.seconds
             ? "None yet"
             : play_time_text(found->second.seconds);
}

static std::string real_title_size(const std::string &id) {
  std::string blob;

  return ipc_send(LIST, {(int32_t)LIST_APP_SIZE, false, id}, &blob)
             ? human_size(strtoull(blob.c_str(), nullptr, 10))
             : "";
}

static void add_play_time_row(MonoObject *scene) {
  MonoObject *id = get_field_value(scene, "m_titleId");
  MonoObject *list = get_field_value(scene, "m_infoListPanel");

  if (!id || !list)
    return;

  const std::string key = Mono_to_String((MonoString *)id);

  if (!rename_target(key))
    return;

  const std::string text = shown_play_time(key);
  MonoClass *panel_class =
      mono_class_from_name(AppSystem_img, kInfoSpace, "ContentInfoPanel");
  MonoClass *list_class =
      mono_class_from_name(AppSystem_img, kInfoSpace, "ScrollPanelExtender");
  MonoRoot panel(panel_class ? new_instance(panel_class) : nullptr);
  MonoRoot title((MonoObject *)mono_string_new(Root_Domain, "Play time"));
  MonoRoot value((MonoObject *)mono_string_new(Root_Domain, text.c_str()));
  int type = 0, ok = 0;
  void *ctor_args[] = {&type, title.get(), value.get()};

  if (!panel.get() || !list_class)
    return;

  invoke_by_desc(panel_class,
                 ":.ctor(Sce.Vsh.ShellUI.ContentInformation.ItemType,string,"
                 "string)",
                 panel.get(), ctor_args, &ok);

  if (!ok) {
    hen_log(WARN, "[PlayTime] Could not build the Information row");
    return;
  }

  void *append_args[] = {list, panel.get()};

  invoke_managed(find_method(list_class, "AppendBottom", 2), nullptr,
                 append_args, &ok);

  if (!ok)
    hen_log(WARN, "[PlayTime] Could not add the Information row");
}

static void drop_info_rows() {
  MonoClass *scene =
      mono_class_from_name(AppSystem_img, kInfoSpace, "ContentInfoScene");
  MonoClass *type = mono_class_from_name(AppSystem_img, kInfoSpace, "ItemType");
  MonoClassField *field =
      scene ? mono_class_get_field_from_name(scene, "s_showItemList") : nullptr;
  MonoVTable *vtable = field ? mono_class_vtable(Root_Domain, scene) : nullptr;
  MonoArray *lists = nullptr;

  if (!type || !vtable)
    return;

  mono_field_static_get_value(vtable, field, &lists);

  const uintptr_t count = lists ? mono_array_length(lists) : 0;

  for (uintptr_t i = 0; i < count; ++i) {
    MonoArray *items =
        *(MonoArray **)mono_array_addr_with_size(lists, sizeof(void *), i);
    const uintptr_t length = items ? mono_array_length(items) : 0;
    std::vector<int32_t> kept;

    for (uintptr_t j = 0; j < length; ++j) {
      const int32_t item =
          *(int32_t *)mono_array_addr_with_size(items, sizeof(int32_t), j);

      if (item != kInfoDownload && item != kInfoStarting)
        kept.push_back(item);
    }

    if (kept.size() == length)
      continue;

    MonoArray *filtered = mono_array_new(Root_Domain, type, kept.size());

    if (!filtered)
      continue;

    for (uintptr_t j = 0; j < kept.size(); ++j)
      *(int32_t *)mono_array_addr_with_size(filtered, sizeof(int32_t), j) =
          kept[j];

    mono_array_setref(lists, i, (MonoObject *)filtered);
  }
}

struct info_size {
  std::string id, text;
};

static info_size &shown_size() {
  static info_size size;

  return size;
}

static void set_info_value(MonoObject *scene, int type,
                           const std::string &text) {
  MonoRoot value((MonoObject *)mono_string_new(Root_Domain, text.c_str()));
  void *args[] = {&type, value.get()};

  invoke_managed(
      find_method(mono_object_get_class(scene), "updateInfoItemValue", 2),
      scene, args);
}

static void fix_info_rows(MonoObject *scene) {
  MonoObject *id = get_field_value(scene, "m_titleId");

  if (!id)
    return;

  const std::string key = Mono_to_String((MonoString *)id);

  if (!rename_target(key))
    return;

  std::string version = installed_title_version(key);

  if (version.size() > 1 && version[0] == '0' && version[1] != '.')
    version.erase(0, 1);

  if (!version.empty())
    set_info_value(scene, kInfoVersion, version);

  info_size &size = shown_size();
  const std::string text = real_title_size(key);

  size = {};

  if (!text.empty()) {
    size = {key, text};
    set_info_value(scene, kInfoSize, text);
  }
}

static MonoObject *new_info_row(int type, MonoObject *title,
                                const std::string &text) {
  MonoClass *klass =
      mono_class_from_name(AppSystem_img, kInfoSpace, "ItemInformation");
  MonoRoot row(klass ? new_instance(klass) : nullptr);
  MonoRoot value((MonoObject *)mono_string_new(Root_Domain, text.c_str()));
  bool ready = true;

  if (!set_property_value(row.get(), "ItemInfoParam", &type) ||
      !set_property_value(row.get(), "TitleValue", title) ||
      !set_property_value(row.get(), "DataValue", value.get()) ||
      !set_property_value(row.get(), "IsChanged", &ready))
    return nullptr;

  if (property_accessor(klass, "AcquiredTextFotTTS", true))
    set_property_value(row.get(), "AcquiredTextFotTTS", &ready);

  return row.get();
}

static void show_real_size(MonoObject *list, const std::string &id) {
  const int type = app_enum(kInfoSpace, "ItemInfoParam", "Size");
  const int count = list_count(list);

  for (int i = 0; i < count; ++i) {
    MonoRoot row(list_item(list, i));

    if (Get_Property<int>(mono_object_get_class(row.get()), row.get(),
                          "ItemInfoParam") != type)
      continue;

    const std::string text = real_title_size(id);
    MonoRoot title(get_property_object(mono_object_get_class(row.get()),
                                       row.get(), "TitleValue"));
    MonoRoot real(text.empty() ? nullptr
                               : new_info_row(type, title.get(), text));
    void *args[] = {&i, real.get()};

    if (real.get())
      call_method(list, "set_Item", 2, args);

    return;
  }
}

unsigned content_items_hook, info_value_hook, info_list_hook;

void info_list_detour(MonoObject *scene) {
  MonoHookScope active;
  MonoRoot page(scene);

  original<void (*)(MonoObject *)>(info_list_hook)(page.get());

  MonoRoot id(stopping() ? nullptr : get_field_value(page.get(), "m_titleId"));
  MonoRoot list(get_field_value(page.get(), "m_dispInfoList"));
  const std::string key = Mono_to_String((MonoString *)id.get());

  if (!list.get() || !rename_target(key))
    return;

  show_real_size(list.get(), key);

  int place = 0, ok = 0;
  MonoRoot title((MonoObject *)mono_string_new(Root_Domain, "Play time"));
  MonoRoot row(new_info_row(app_enum(kInfoSpace, "ItemInfoParam", "Unknown"),
                            title.get(), shown_play_time(key)));
  void *args[] = {&place, row.get()};

  if (row.get())
    invoke_managed(find_method(mono_object_get_class(list.get()), "Insert", 2),
                   list.get(), args, &ok);

  if (!ok) {
    hen_log(WARN, "[PlayTime] Could not add the Information row");
    return;
  }

  int count = list_count(list.get());
  MonoRoot panel(get_field_value(page.get(), "m_infoListPanel"));
  MonoRoot sections(
      panel.get() ? get_property_object(mono_object_get_class(panel.get()),
                                        panel.get(), "Sections")
                  : nullptr);
  MonoRoot section(list_item(sections.get(), 0));

  if (!set_property_value(section.get(), "ItemCount", &count))
    hen_log(WARN, "[PlayTime] Could not resize the Information page");
}

void content_items_detour(MonoObject *scene) {
  MonoHookScope active;

  if (scene && !stopping()) {
    drop_info_rows();
    add_play_time_row(scene);
  }

  original<void (*)(MonoObject *)>(content_items_hook)(scene);

  if (scene && !stopping())
    fix_info_rows(scene);
}

void info_value_detour(MonoObject *scene, int type, MonoString *value) {
  MonoHookScope active;
  const info_size &size = shown_size();

  if (type == kInfoSize && scene && !size.text.empty()) {
    MonoObject *id = get_field_value(scene, "m_titleId");

    if (id && Mono_to_String((MonoString *)id) == size.id)
      value = mono_string_new(Root_Domain, size.text.c_str());
  }

  original<void (*)(MonoObject *, int, MonoString *)>(info_value_hook)(
      scene, type, value);
}

uint64_t option_quit_detour(MonoObject *factory, MonoString *title) {
  MonoHookScope active;
  const bool add = !stopping() && factory && title &&
                   factory != option_cheats_owner &&
                   game_title(Mono_to_String(title));
  uint64_t result = original<uint64_t (*)(MonoObject *, MonoString *)>(
      option_quit_hook)(factory, title);

  if (add && !stopping())
    add_cheats_option(factory, title);

  return result;
}

static bool dropped_option(const std::string &msg) {
  if (msg == "msg_health_safety" || msg == "msg_intellectual_property_notices")
    return true;

  return (shellui_options() & SHELLUI_OPTION_HIDE_PSN) &&
         (msg == "msg_upload_download_savedata" ||
          msg == "msg_check_for_update");
}

static void drop_options(MonoObject *list) {
  if (!list)
    return;

  auto *klass = mono_object_get_class(list);
  auto *remove = find_method(klass, "RemoveAt", 1);
  int count = Get_Property<int>(klass, list, "Count");

  if (!remove || count < 1 || count > 64)
    return;

  for (int i = count - 1; i >= 0; --i) {
    void *index[] = {&i};
    MonoRoot item(call_method(list, "get_Item", 1, index));
    MonoObject *msg = get_field_value(item.get(), "MsgId");
    int ok = 0;

    if (msg && dropped_option(Mono_to_String((MonoString *)msg)))
      invoke_managed(remove, list, index, &ok);
  }
}

MonoString *title_name_detour(MonoObject *item) {
  MonoHookScope active;
  MonoString *name =
      original<MonoString *(*)(MonoObject *)>(title_name_hook)(item);
  MonoObject *id =
      item ? get_property_object(mono_object_get_class(item), item, "TitleId")
           : nullptr;

  if (!id)
    return name;

  const std::string custom = custom_title_name(Mono_to_String((MonoString *)id));

  return custom.empty() ? name : mono_string_new(Root_Domain, custom.c_str());
}

uint64_t option_build_detour(MonoObject *factory) {
  MonoHookScope active;
  const bool ours = !stopping() && factory && factory != option_cheats_owner;
  const std::string id =
      ours ? get_property_value(factory, "TitleId") : std::string();
  MonoRoot title(game_title(id)
                     ? (MonoObject *)mono_string_new(Root_Domain, id.c_str())
                     : nullptr);

  const bool running =
      title.get() &&
      Get_Property<bool>(mono_object_get_class(factory), factory, "AppRunning");

  if (title.get() && !running)
    add_cheats_option(factory, (MonoString *)title.get());

  uint64_t result =
      original<uint64_t (*)(MonoObject *)>(option_build_hook)(factory);

  if (title.get() && !stopping() && factory != option_cheats_owner)
    add_cheats_option(factory, (MonoString *)title.get());

  if (title.get() && !stopping())
    add_delete_update_option(factory, (MonoString *)title.get(), id);

  if (title.get() && !stopping())
    add_rename_option(factory, (MonoString *)title.get(), id);

  if (!stopping())
    drop_options((MonoObject *)result);

  option_cheats_owner = nullptr;

  return result;
}

static bool add_menu_title(MonoObject *titles, int at, const std::string &id,
                           const char *text) {
  int type = app_enum("Sce.Vsh.ShellUI", "MenuTitles/TitleType", "ThisGame");
  MonoRoot entry(new_instance(
      mono_class_from_name(AppSystem_img, "Sce.Vsh.ShellUI", "MenuTitles")));
  MonoRoot label((MonoObject *)mono_string_new(Root_Domain, text));
  MonoRoot title((MonoObject *)mono_string_new(Root_Domain, id.c_str()));

  if (type < 0 || !entry.get() || !label.get() || !title.get() ||
      !set_property_value(entry.get(), "Titles", label.get()) ||
      !set_property_value(entry.get(), "Types", &type) ||
      !set_property_value(entry.get(), "TitleID", title.get()))
    return false;

  void *args[] = {&at, entry.get()};
  int ok = 0;

  invoke_managed(find_method(mono_object_get_class(titles), "Insert", 2),
                 titles, args, &ok);

  return ok;
}

MonoObject *option_titles_detour(MonoObject *pane, MonoObject *titles) {
  MonoHookScope active;
  MonoRoot first(titles && !stopping() && list_count(titles) > 0
                     ? list_item(titles, 0)
                     : nullptr);
  const std::string id =
      first.get() ? get_property_value(first.get(), "TitleID") : std::string();
  int cheats = -1, update = -1;

  if (rename_target(id) && game_title(id)) {
    const int quit =
        app_enum("Sce.Vsh.ShellUI", "MenuTitles/TitleType", "Exit");
    const int at = Get_Property<int>(mono_object_get_class(first.get()),
                                     first.get(), "Types") == quit;

    if (add_menu_title(titles, at, id, kCheatsOption))
      cheats = at;

    if (add_menu_title(titles, list_count(titles), id, kDeleteUpdateOption))
      update = list_count(titles) - 1;
  }

  MonoRoot items(original<MonoObject *(*)(MonoObject *, MonoObject *)>(
      option_titles_hook)(pane, titles));

  if (items.get() && cheats >= 0)
    link_option(list_item(items.get(), cheats), cheats_target(id));

  if (items.get() && update >= 0)
    link_option(list_item(items.get(), update), delete_update_target(id));

  return items.get();
}

void option_press_detour(MonoObject *item, MonoObject *sender,
                         MonoObject *args) {
  MonoHookScope active;
  std::string target;

  if (!stopping())
    for (const OptionLink &link : option_links)
      if (handle_target(link.item) == item)
        target = link.target;

  MonoRoot uri(target.empty() ? nullptr
                              : (MonoObject *)mono_string_new(Root_Domain,
                                                              target.c_str()));

  if (uri.get() && !boot_and_add((MonoString *)uri.get(), nullptr, nullptr))
    hen_log(FAIL, "[Options] Could not open %s", target.c_str());

  original<void (*)(MonoObject *, MonoObject *, MonoObject *)>(
      option_press_hook)(item, sender, args);
}

static bool foreign_option_label(const std::string &label) {
  std::string lower = label;

  for (char &c : lower)
    c = (char)tolower((unsigned char)c);

  return lower.find("goldhen") != std::string::npos;
}

MonoObject *option_add_detour(MonoObject *factory, MonoString *label,
                              uint64_t first, uint64_t second,
                              MonoString *title, MonoString *uri) {
  MonoHookScope active;

  const std::string text = label ? Mono_to_String(label) : std::string();
  const bool foreign = !stopping() && foreign_option_label(text);

  if (foreign)
    return nullptr;

  return original<MonoObject *(*)(MonoObject *, MonoString *, uint64_t,
                                  uint64_t, MonoString *, MonoString *)>(
      option_add_hook)(factory, label, first, second, title, uri);
}

#endif

#ifdef __PROSPERO__

static std::string option_title_id(const std::string &url) {
  const size_t fragment = url.find('#');
  const size_t end = std::min(fragment, url.size());
  for (const char *key : {"titleid=", "id="}) {
    size_t at = url.find('?');
    while (at < end) {
      const size_t start = at + 1;
      at = std::min(url.find('&', start), end);
      const size_t n = strlen(key);
      if (at - start != n + 9 || strncasecmp(url.data() + start, key, n) != 0)
        continue;
      std::string title = url.substr(start + n, 9);
      if (std::all_of(title.begin(), title.end(),
                      [](unsigned char c) { return isalnum(c); }))
        return title;
    }
  }

  return {};
}

static bool option_contains_title(const std::string &url,
                                  const std::string &title) {
  if (title.empty())
    return false;

  const std::string key = "nexhenTitles=";
  size_t start = url.find(key);

  if (start == std::string::npos)
    return false;

  start += key.size();
  size_t end = url.find_first_of("&#", start);
  std::string titles = url.substr(start, end - start);

  for (size_t at = 0; at < titles.size(); ++at)
    if (titles[at] == '%' && at + 2 < titles.size() &&
        tolower((unsigned char)titles[at + 1]) == '2' &&
        tolower((unsigned char)titles[at + 2]) == 'c') {
      titles.replace(at, 3, ",");
    }

  size_t at = 0;
  while (at <= titles.size()) {
    size_t separator = titles.find(',', at);
    if (separator == std::string::npos)
      separator = titles.size();

    if (titles.compare(at, separator - at, title) == 0)
      return true;

    if (separator == titles.size())
      break;
    at = separator + 1;
  }

  return false;
}

static void add_option_entry(MonoObject *inst, MonoObject *array,
                             const char *id, const std::string &label,
                             const std::string &url, MonoString *actionId,
                             MonoObject *subMenu, bool enable) {
  MonoRoot id_root(
      reinterpret_cast<MonoObject *>(mono_string_new(Root_Domain, id)));
  MonoRoot label_root(reinterpret_cast<MonoObject *>(
      mono_string_new(Root_Domain, label.c_str())));
  MonoRoot url_root(reinterpret_cast<MonoObject *>(
      mono_string_new(Root_Domain, url.c_str())));

  createJson_orig(inst, array, reinterpret_cast<MonoString *>(id_root.get()),
                  reinterpret_cast<MonoString *>(label_root.get()),
                  reinterpret_cast<MonoString *>(url_root.get()), actionId,
                  nullptr, subMenu, enable);
}

static void rename_crashed_title(MonoObject *status) {
  MonoString *id = (MonoString *)get_field_value(status, "titleId");
  std::string name = id ? custom_title_name(Mono_to_String(id)) : std::string();

  if (name.empty())
    return;

  MonoClass *klass = mono_object_get_class(status);
  MonoClassField *field = mono_class_get_field_from_name(klass, "appName");

  if (find_method(klass, "EncodeString", 0)) {
    std::string wide;

    for (char letter : name)
      wide += letter == '&'   ? "＆"
              : letter == '=' ? "＝"
                              : std::string(1, letter);

    name = wide;
  }

  MonoRoot text((MonoObject *)mono_string_new(Root_Domain, name.c_str()));

  if (field && text.get())
    mono_field_set_value(status, field, text.get());
}

MonoObject *crash_status_detour(MonoObject *status) {
  rename_crashed_title(status);

  return CrashStatus_orig(status);
}

void create_json_detour(MonoObject *inst, MonoObject *array, MonoString *id,
                        MonoString *label, MonoString *actionUrl,
                        MonoString *actionId, MonoString *messageId,
                        MonoObject *subMenu, bool enable) {
  std::string id_string = Mono_to_String(id);
  std::string url = Mono_to_String(actionUrl);
  std::string title = option_title_id(url);
  std::string label_text = Mono_to_String(label);
  bool play_label = label_text == "Play" || label_text == "Play Game" ||
                    label_text == "Start";
  bool play_uri = url.find("psgm:play") != std::string::npos;
  std::string running_title = (play_label || play_uri) ? app_tid() : "";

  bool close_running_game =
      (play_label || play_uri) && !title.empty() && title == running_title;
  bool close_running_folder =
      play_label && option_contains_title(url, running_title);
  close_running_game = close_running_game || close_running_folder;

  MonoRoot close_label(close_running_game
                           ? reinterpret_cast<MonoObject *>(
                                 mono_string_new(Root_Domain, "Close Game"))
                           : nullptr);

  if (close_running_game) {
    label = reinterpret_cast<MonoString *>(close_label.get());
    messageId = nullptr;
  }

  if (id_string.starts_with("MENU_ID_DEBUG_"))
    return;

  if (id_string == "MENU_ID_SAVE_DATA_MANAGEMENT_PS4_MANUAL" ||
      id_string == "MENU_ID_SAVE_DATA_MANAGEMENT_PS5_AUTO" ||
      id_string == "MENU_ID_INTELLECTUAL_PROPERTY_NOTICES")
    return;

  std::string folder_title;

  switch (folder_menu_step(title, &folder_title)) {
  case FolderMenuStep::Start: {
    MonoRoot array_root(array);
    MonoRoot no_action(
        reinterpret_cast<MonoObject *>(mono_string_new(Root_Domain, "")));
    MonoString *action = reinterpret_cast<MonoString *>(no_action.get());
    std::string suffix = "&titleid=" + folder_title;

    add_option_entry(inst, array, "MENU_ID_FOLDER_EDIT", "★ Edit Folder",
                     std::string(NAME) + "?FolderEdit" + suffix, action,
                     nullptr, true);

    add_option_entry(inst, array, "MENU_ID_FOLDER_RENAME", "★ Rename Folder",
                     std::string(NAME) + "?FolderRename" + suffix, action,
                     nullptr, true);
    add_option_entry(inst, array, "MENU_ID_FOLDER_DELETE", "★ Delete Folder",
                     std::string(NAME) + "?FolderDelete" + suffix, action,
                     nullptr, true);

    return;
  }
  case FolderMenuStep::Drop:
    return;
  case FolderMenuStep::None:
    break;
  }

  if (id_string == "MENU_ID_CHECK_PATCH") {
    MonoRoot array_root(array), sub_root(subMenu);
    MonoRoot action_root(reinterpret_cast<MonoObject *>(actionId));

    add_option_entry(inst, array, "MENU_ID_CHEATS", "★ Cheats & Patches",
                     std::string(NAME) + "?Cheats" +
                         (title.empty() ? "" : "&titleid=" + title),
                     actionId, subMenu, enable);

    if (!title.empty())
      add_option_entry(inst, array, "MENU_ID_RENAME_TITLE", "★ Rename",
                       rename_option_uri(title), actionId, subMenu, enable);

    if (!title.empty() && app_tid() != title) {
      add_option_entry(inst, array, "MENU_ID_REMOVE_UPDATE", "★ Delete Update",
                       "psappinst:pat-uninstall?titleid=" + title, actionId,
                       subMenu, enable);
    }

    if (!title.empty() && home_folders_active())
      for (const FolderOption &option : folder_options(title))
        add_option_entry(inst, array, option.id.c_str(), option.label,
                         option.url, actionId, subMenu, true);

    return;
  }

  if (id_string == "MENU_ID_GAME_DATA_MANAGEMENT" &&
      (title.starts_with("CUSA") || title.starts_with("PPSA"))) {
    MonoRoot array_root(array), sub_root(subMenu);
    MonoRoot action_root(reinterpret_cast<MonoObject *>(actionId));

    add_option_entry(inst, array, "MENU_ID_GAME_HUB", "Go to Game Hub",
                     "psgamehub:main?titleId=" + title, actionId, subMenu,
                     enable);
  }

  createJson_orig(inst, array, id, label, actionUrl, actionId, messageId,
                  subMenu, enable);
}

#endif
