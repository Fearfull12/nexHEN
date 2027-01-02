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

#include "log.h"
#include "system_includes.h"

#include "defs.h"
#include "funcs.h"
#include "helpers.h"
#include "hooks_internal.h"
#include "shellui_hooks.h"
#include "ui.h"
#include "utilities.h"

#include <cmath>

#ifdef __ORBIS__

static constexpr char quickmenu_namespace[] = "Sce.Vsh.ShellUI.QuickMenu";
static constexpr char quickmenu_id[] = "nexhen_quickmenu";
static constexpr char impose_namespace[] = "Sce.Vsh.ShellUI.PsImpose";
constexpr int kImposeRow = 0x4e48;

struct QuickMenuEntry {
  const char *id, *title, *section, *page;
};

static constexpr QuickMenuEntry quickmenu_entries[] = {
    {"nexhen_quickmenu_toolbox", "Toolbox", "toolbox", "id_nexhen_toolbox"},
    {"nexhen_quickmenu_payloads", "Payloads", "payloads", "id_payloads"},
    {"nexhen_quickmenu_plugins", "Plugins", "plugins", "id_plugins"},
    {"nexhen_quickmenu_cheats", "Cheats & Patches", "cheats", "id_cheats"},
    {"nexhen_quickmenu_pkg", "Package Installer", "pkg", "id_pkg_installer"},
    {"nexhen_quickmenu_config", "Configuration", "config", "id_config"},
};

static unsigned quickmenu_list_hook, quickmenu_submenu_hook;
static unsigned quickmenu_select_hook, quickmenu_text_hook;
static unsigned impose_build_hook, impose_select_hook, impose_draw_hook;
static bool quickmenu_enabled, quickmenu_impose;
static int quickmenu_customize_type, quickmenu_separator_type = -1;
static uint32_t quickmenu_panel;
static const QuickMenuEntry *quickmenu_pending;
static unsigned quickmenu_close_frames;
static MonoClass *quickmenu_data_class, *quickmenu_main_data_class;

const char *toolbox_page(const std::string &section) {
  for (const auto &entry : quickmenu_entries)
    if (section == entry.section)
      return entry.page;

  return "id_nexhen_toolbox";
}

static bool quick_menu_toolbox_focused(MonoObject *panel) {
  MonoRoot data(call_method(panel, "get_FocusedData", 0));

  return get_property_value(data.get(), "MsgId") == quickmenu_id;
}

static MonoString *quick_menu_text_detour(MonoString *prefix, MonoString *id) {
  MonoHookScope active;

  if (!stopping()) {
    auto name = Mono_to_String(id);

    if (name == quickmenu_id)
      return mono_string_new(Root_Domain, NAME_SYM);

    for (const auto &entry : quickmenu_entries)
      if (name == entry.id)
        return mono_string_new(Root_Domain, entry.title);
  }

  return original<MonoString *(*)(MonoString *, MonoString *)>(
      quickmenu_text_hook)(prefix, id);
}

static MonoObject *quick_menu_list_detour(MonoObject *instance) {
  MonoHookScope active;
  MonoRoot panel(instance);
  MonoRoot list(original<MonoObject *(*)(MonoObject *)>(quickmenu_list_hook)(
      panel.get()));

  if (stopping() || !list.get())
    return list.get();

  drop_psn_menu_items(list.get());

  auto *klass = mono_object_get_class(list.get());
  int count = Get_Property<int>(klass, list.get(), "Count");

  if (count < 1 || count > 64)
    return list.get();

  int place = 0;

  for (int i = 0; i < count; ++i) {
    void *index[] = {&i};
    MonoRoot item(call_method(list.get(), "get_Item", 1, index));

    if (!item.get())
      continue;

    if (get_property_value(item.get(), "MsgId") == quickmenu_id)
      return list.get();

    if (Get_Property<int>(mono_object_get_class(item.get()), item.get(),
                          "MainMenuType") == quickmenu_separator_type) {
      place = i;
      break;
    }
  }

  for (int i = 0; i < count; ++i) {
    void *index[] = {&i};
    MonoRoot item(call_method(list.get(), "get_Item", 1, index));

    if (!item.get())
      continue;

    if (get_property_value(item.get(), "MsgId") == quickmenu_id)
      return list.get();

    if (Get_Property<int>(mono_object_get_class(item.get()), item.get(),
                          "MainMenuType") != quickmenu_customize_type)
      continue;

    MonoRoot copy(new_object(quickmenu_main_data_class));
    MonoRoot id((MonoObject *)mono_string_new(Root_Domain, quickmenu_id));
    MonoRoot icon((MonoObject *)mono_string_new(Root_Domain, LOGO_URI));

    if (!copy.get() || !id.get() || !icon.get())
      break;

    int ok = 0;
    void *ctor_args[] = {item.get()};

    invoke_managed(find_method(quickmenu_main_data_class, ".ctor", 1),
                   copy.get(), ctor_args, &ok);

    if (!ok || !set_property_value(copy.get(), "MsgId", id.get()) ||
        !set_property_value(copy.get(), "IconPath", icon.get()) ||
        (property_accessor(quickmenu_main_data_class, "DefaultIconPath",
                           true) &&
         !set_property_value(copy.get(), "DefaultIconPath", icon.get())) ||
        !set_property_value(copy.get(), "InfoMsgId", nullptr) ||
        !set_property_value(copy.get(), "SelectedAction", nullptr))
      break;

    void *insert_args[] = {&place, copy.get()};

    invoke_managed(find_method(klass, "Insert", 2), list.get(), insert_args,
                   &ok);

    if (ok) {
      release_handle(&quickmenu_panel);
      quickmenu_panel = mono_gchandle_new(panel.get(), 0);
    }

    break;
  }

  return list.get();
}

static MonoMethod *quick_menu_row_constructor() {
  MonoMethod *method = find_method(quickmenu_data_class, ".ctor", 3);

  return method ? method : find_method(quickmenu_data_class, ".ctor", 2);
}

static MonoObject *quick_menu_submenu_detour(MonoObject *instance) {
  MonoHookScope active;
  MonoRoot panel(instance);
  MonoRoot list(original<MonoObject *(*)(MonoObject *)>(quickmenu_submenu_hook)(
      panel.get()));

  if (stopping() || !list.get())
    return list.get();

  MonoRoot parent(call_method(panel.get(), "get_ParentMenu", 0));

  if (!quick_menu_toolbox_focused(parent.get()))
    return list.get();

  auto *klass = mono_object_get_class(list.get());

  uint32_t rows[sizeof(quickmenu_entries) / sizeof(*quickmenu_entries)]{};
  bool ready = true;

  for (unsigned i = 0; i < sizeof(rows) / sizeof(*rows); ++i) {
    MonoRoot row(new_object(quickmenu_data_class));
    MonoRoot id(
        (MonoObject *)mono_string_new(Root_Domain, quickmenu_entries[i].id));
    MonoRoot icon((MonoObject *)mono_string_new(Root_Domain, LOGO_URI));
    int ok = 0;
    void *args[] = {id.get(), icon.get(), icon.get()};

    if (row.get() && id.get() && icon.get())
      invoke_managed(quick_menu_row_constructor(), row.get(), args, &ok);

    if (!ok || !(rows[i] = mono_gchandle_new(row.get(), 0))) {
      ready = false;
      break;
    }
  }

  int ok = 0;
  auto *add = find_method(klass, "Add", 1);

  if (ready && add)
    invoke_managed(find_method(klass, "Clear", 0), list.get(), nullptr, &ok);

  if (ok) {
    for (auto handle : rows) {
      void *args[] = {handle_target(handle)};

      invoke_managed(add, list.get(), args, &ok);

      if (!ok)
        break;
    }
  }

  for (auto &handle : rows)
    release_handle(&handle);

  if (!ok) {
    hen_log(ERROR, "[QuickMenu] Submenu construction failed");
    return original<MonoObject *(*)(MonoObject *)>(quickmenu_submenu_hook)(
        panel.get());
  }

  return list.get();
}

static void open_menu_entry(const QuickMenuEntry *entry) {
  if (quickmenu_pending)
    return;

  quickmenu_pending = entry;
  quickmenu_close_frames = 0;
}

static bool quick_menu_selected_detour(MonoObject *instance) {
  MonoHookScope active;

  if (!stopping()) {
    MonoRoot item(instance);
    auto id = get_property_value(item.get(), "MsgId");

    for (const auto &entry : quickmenu_entries) {
      if (id != entry.id)
        continue;

      open_menu_entry(&entry);

      return true;
    }
  }

  return original<bool (*)(MonoObject *)>(quickmenu_select_hook)(instance);
}

static MonoArray *impose_lists(MonoObject *scene) {
  MonoClassField *field = mono_class_get_field_from_name(
      mono_object_get_class(scene), "s_array_menu_items");

  return field ? (MonoArray *)mono_field_get_value_object(Root_Domain, field,
                                                          nullptr)
               : nullptr;
}

static MonoObject *new_impose_row(MonoArray *lists) {
  const uintptr_t count = mono_array_length(lists);

  for (uintptr_t i = 0; i < count; ++i) {
    MonoRoot list(mono_array_get(lists, MonoObject *, i));
    const int length = list_count(list.get());

    for (int j = 0; j < length; ++j) {
      MonoRoot known(list_item(list.get(), j));
      MonoRoot name(get_field_value(known.get(), "m_name"));

      if (Mono_to_String((MonoString *)name.get()).compare(0, 4, "msg_"))
        continue;

      MonoClass *klass = mono_object_get_class(known.get());
      MonoRoot row(new_object(klass));
      MonoClassField *type = mono_class_get_field_from_name(klass, "m_type");
      int value = kImposeRow;

      if (!row.get() || !type)
        return nullptr;

      mono_field_set_value(row.get(), type, &value);
      mono_field_set_value(row.get(),
                           mono_class_get_field_from_name(klass, "m_name"),
                           name.get());

      return row.get();
    }
  }

  return nullptr;
}

static void impose_build_detour(MonoObject *instance, MonoObject *target) {
  MonoHookScope active;
  MonoRoot scene(instance), rows(target);
  MonoRoot lists(stopping() ? nullptr : (MonoObject *)impose_lists(instance));
  const uintptr_t count =
      lists.get() ? mono_array_length((MonoArray *)lists.get()) : 0;
  MonoRoot list(
      count ? mono_array_get((MonoArray *)lists.get(), MonoObject *, count - 1)
            : nullptr);
  MonoRoot row(list.get() ? new_impose_row((MonoArray *)lists.get()) : nullptr);
  int place = list_count(list.get()), ok = 0;

  if (row.get()) {
    void *args[] = {row.get()};

    invoke_managed(find_method(mono_object_get_class(list.get()), "Add", 1),
                   list.get(), args, &ok);
  }

  if (!ok && !stopping())
    hen_log(WARN, "[QuickMenu] Could not add the PS button menu row");

  original<void (*)(MonoObject *, MonoObject *)>(impose_build_hook)(scene.get(),
                                                                    rows.get());

  if (ok) {
    void *args[] = {&place};

    call_method(list.get(), "RemoveAt", 1, args);
  }
}

static bool impose_row_at(MonoObject *items, MonoObject *sender, int index) {
  MonoMethod *lookup = find_method(mono_object_get_class(items), "GetItem", 2);
  void *args[] = {sender, &index};
  MonoRoot rows(lookup ? nullptr : call_method(items, "get_Items", 0));
  MonoRoot row(lookup ? invoke_managed(lookup, items, args)
                      : list_item(rows.get(), index));
  MonoRoot type(get_field_value(row.get(), "m_type"));

  return MonoResult<int>(type.get()) == kImposeRow;
}

static void impose_draw_detour(MonoObject *instance, MonoObject *sender,
                               MonoObject *args) {
  MonoHookScope active;
  MonoRoot items(instance), panel(sender), event(args);

  original<void (*)(MonoObject *, MonoObject *, MonoObject *)>(
      impose_draw_hook)(instance, sender, args);

  MonoRoot item(get_property_object(mono_object_get_class(event.get()),
                                    event.get(), "Item"));

  if (!item.get() ||
      !impose_row_at(items.get(), panel.get(),
                     Get_Property<int>(mono_object_get_class(item.get()),
                                       item.get(), "Index")))
    return;

  MonoRoot name((MonoObject *)mono_string_new(Root_Domain, "MenuLabel"));
  MonoRoot text((MonoObject *)mono_string_new(Root_Domain, NAME));
  void *find_args[] = {name.get()};
  MonoRoot label(call_method(item.get(), "FindWidgetByName", 1, find_args));

  if (!set_property_value(label.get(), "Text", text.get()))
    hen_log(WARN, "[QuickMenu] Could not name the PS button menu row");
}

static void impose_select_detour(MonoObject *instance, MonoObject *sender,
                                 MonoObject *args) {
  MonoHookScope active;
  MonoRoot items(instance), panel(sender), event(args);

  if (impose_row_at(items.get(), panel.get(),
                    Get_Property<int>(mono_object_get_class(event.get()),
                                      event.get(), "Index"))) {
    if (!stopping())
      open_menu_entry(quickmenu_entries);

    return;
  }

  original<void (*)(MonoObject *, MonoObject *, MonoObject *)>(
      impose_select_hook)(items.get(), panel.get(), event.get());
}

static MonoObject *impose_data(MonoObject *panel) {
  return panel ? get_property_object(mono_object_get_class(panel), panel,
                                     "FormattedBindingData")
               : nullptr;
}

static void impose_data_detour(MonoObject *instance, MonoObject *target) {
  MonoHookScope active;
  MonoRoot scene(instance), panel(target);

  original<void (*)(MonoObject *, MonoObject *)>(impose_build_hook)(
      scene.get(), panel.get());

  MonoRoot rows(stopping() ? nullptr : impose_data(panel.get()));

  if (list_count(rows.get()) < 2)
    return;

  int type = kImposeRow, ok = 0;
  void *type_args[] = {&type};
  MonoRoot row(
      call_method(scene.get(), "createFormattedListItemData", 1, type_args));
  MonoRoot text((MonoObject *)mono_string_new(Root_Domain, NAME));
  MonoRoot icon((MonoObject *)mono_string_new(Root_Domain, LOGO_URI));
  void *args[] = {row.get()};

  if (set_property_value(row.get(), "FirstLineText", text.get()) &&
      set_property_value(row.get(), "LeftImageUri", icon.get()))
    invoke_managed(find_method(mono_object_get_class(rows.get()), "Add", 1),
                   rows.get(), args, &ok);

  if (!ok)
    hen_log(WARN, "[QuickMenu] Could not add the PS button menu row");
}

static void impose_data_select_detour(MonoObject *sender, MonoObject *args) {
  MonoHookScope active;
  MonoRoot panel(sender), event(args);
  MonoRoot rows(impose_data(panel.get()));
  MonoRoot key((MonoObject *)mono_string_new(Root_Domain, "type"));
  void *key_args[] = {key.get()};
  MonoRoot row(list_item(rows.get(),
                         Get_Property<int>(mono_object_get_class(event.get()),
                                           event.get(), "Index")));
  MonoRoot type(call_method(row.get(), "GetAdditionalData", 1, key_args));

  if (MonoResult<int>(type.get()) == kImposeRow) {
    if (!stopping())
      open_menu_entry(quickmenu_entries);

    return;
  }

  original<void (*)(MonoObject *, MonoObject *)>(impose_select_hook)(
      panel.get(), event.get());
}

static const char *impose_select_name(MonoClass *scene) {
  static constexpr char prefix[] = "<setupInitialFormattedData>";
  void *iterator = nullptr;

  while (MonoMethod *method = mono_class_get_methods(scene, &iterator)) {
    const char *name = mono_method_get_name(method);

    if (name && !strncmp(name, prefix, sizeof(prefix) - 1) &&
        find_method(scene, name, 2))
      return name;
  }

  return nullptr;
}

static bool queue_impose_hooks() {
  auto *manager =
      mono_class_from_name(AppSystem_img, impose_namespace, "PSImposeManager");
  auto *scene =
      mono_class_from_name(AppSystem_img, impose_namespace, "ImposeMenuScene");

  if (!scene || !find_method(manager, "HideMenu", 0) ||
      !find_method(manager, "IsExist", 0) ||
      !property_accessor(manager, "Instance", false))
    return false;

  if (find_method(scene, "createFormattedListItemData", 1)) {
    const char *select = impose_select_name(scene);

    return select &&
           add_feature(AppSystem_img, impose_namespace, "ImposeMenuScene",
                       "createFormattedData", 1, (void *)&impose_data_detour,
                       &impose_build_hook) &&
           add_feature(AppSystem_img, impose_namespace, "ImposeMenuScene",
                       select, 2, (void *)&impose_data_select_detour,
                       &impose_select_hook);
  }

  return add_feature(AppSystem_img, impose_namespace, "ImposeMenuScene",
                     "BuildItemList", 1, (void *)&impose_build_detour,
                     &impose_build_hook) &&
         add_feature(AppSystem_img, impose_namespace,
                     "ImposeMenuScene/MenuItems", "ListItemScrollIn", 2,
                     (void *)&impose_draw_detour, &impose_draw_hook) &&
         add_feature(AppSystem_img, impose_namespace,
                     "ImposeMenuScene/MenuItems", "ListItemSelected", 2,
                     (void *)&impose_select_detour, &impose_select_hook);
}

static MonoObject *menu_manager() {
  return quickmenu_impose ? app_singleton(impose_namespace, "PSImposeManager")
                          : app_singleton(quickmenu_namespace, "MenuManager");
}

static bool menu_shown(MonoObject *manager) {
  if (quickmenu_impose) {
    MonoRoot shown(call_method(manager, "IsExist", 0));

    return MonoResult<bool>(shown.get());
  }

  return Get_Property<bool>(mono_object_get_class(manager), manager,
                            "Opened") ||
         MonoResult<bool>(get_field_value(manager, "m_closing"));
}

static bool close_quick_menu(MonoObject *manager) {
  if (!manager)
    return false;

  auto *klass = mono_object_get_class(manager);
  int ok = 0;

  if (quickmenu_impose) {
    invoke_managed(find_method(klass, "HideMenu", 0), manager, nullptr, &ok);

    return ok;
  }

  MonoRoot device(invoke_managed(property_accessor(klass, "DeviceId", false),
                                 manager, nullptr, &ok));

  if (!ok || !device.get())
    return false;

  int64_t id = MonoResult<int64_t>(device.get());
  void *args[] = {&id};

  invoke_managed(find_method(klass, "CloseByDeviceId", 1), manager, args, &ok);

  return ok;
}

void update_quick_menu() {
  if (!quickmenu_enabled || !quickmenu_pending)
    return;

  MonoRoot manager(menu_manager());

  if (!quickmenu_close_frames) {
    if (!close_quick_menu(manager.get())) {
      quickmenu_pending = nullptr;
      hen_log(ERROR, "[QuickMenu] Could not close menu");
      return;
    }

    ++quickmenu_close_frames;
    return;
  }

  if (!manager.get() || menu_shown(manager.get())) {
    if (++quickmenu_close_frames > 180) {
      quickmenu_pending = nullptr;
      hen_log(ERROR, "[QuickMenu] Close timed out; settings launch cancelled");
    }

    return;
  }

  char uri[192];

  snprintf(uri, sizeof(uri),
           "pssettings:play?mode=settings&function=nexhen_toolbox&section=%s",
           quickmenu_pending->section);
  quickmenu_pending = nullptr;

  MonoRoot link((MonoObject *)mono_string_new(Root_Domain, uri));
  bool ok =
      link.get() && boot_and_add((MonoString *)link.get(), nullptr, nullptr);

  if (!ok)
    hen_log(FAIL, "[QuickMenu] Settings launch failed");
}

void refresh_quick_menu(bool remove) {
  if (!quickmenu_enabled || (quickmenu_impose && !remove))
    return;

  MonoRoot manager(menu_manager());

  if (quickmenu_impose) {
    quickmenu_pending = nullptr;

    if (manager.get() && menu_shown(manager.get()))
      close_quick_menu(manager.get());

    return;
  }

  MonoRoot panel(get_field_value(manager.get(), "m_mainMenuPanelBase"));

  if (remove) {
    quickmenu_pending = nullptr;

    if (quick_menu_toolbox_focused(panel.get()))
      close_quick_menu(manager.get());
  }

  if (panel.get() &&
      !strcmp(mono_class_get_name(mono_object_get_class(panel.get())),
              "MainMenuPanel") &&
      (remove || panel.get() != handle_target(quickmenu_panel))) {
    bool animate = false;
    void *args[] = {&animate};

    call_method(panel.get(), "UpdateMenuItem", 1, args);

    if (remove)
      call_method(panel.get(), "ClearResumeData", 0);

    release_handle(&quickmenu_panel);

    if (!remove)
      quickmenu_panel = mono_gchandle_new(panel.get(), 0);
  }

  if (remove || !panel.get())
    release_handle(&quickmenu_panel);
}

int quick_menu_type(const char *name) {
  return app_enum(quickmenu_namespace, "MainMenuType", name);
}

void queue_quick_menu_hooks() {
  quickmenu_enabled = false;

  auto klass = [](const char *name) {
    return mono_class_from_name(AppSystem_img, quickmenu_namespace, name);
  };

  quickmenu_data_class = klass("BasicMenuData");
  quickmenu_main_data_class = klass("MainMenuData");
  quickmenu_customize_type = quick_menu_type("Customize");
  quickmenu_separator_type = quick_menu_type("Separator");

  auto *manager = klass("MenuManager");
  unsigned begin = api->feature_count;

  quickmenu_impose = !manager;

  if (quickmenu_impose) {
    quickmenu_enabled = queue_impose_hooks();

    if (!quickmenu_enabled) {
      api->feature_count = begin;
      hen_log(WARN, "[QuickMenu] PS button menu API unavailable; leaving it "
                    "unchanged");
    }

    return;
  }

  if (quickmenu_customize_type < 0 || !quick_menu_row_constructor() ||
      !find_method(quickmenu_main_data_class, ".ctor", 1) ||
      !find_method(manager, "CloseByDeviceId", 1) ||
      !property_accessor(manager, "DeviceId", false) ||
      !property_accessor(manager, "Opened", false) ||
      !mono_class_get_field_from_name(manager, "m_closing") ||
      !mono_class_get_field_from_name(manager, "m_mainMenuPanelBase") ||
      !property_accessor(klass("MenuPanelBase"), "ParentMenu", false) ||
      !property_accessor(klass("MenuPanelBase"), "FocusedData", false) ||
      !find_method(klass("BasicMenuPanel"), "UpdateMenuItem", 1) ||
      !find_method(klass("MainMenuPanel"), "ClearResumeData", 0)) {
    hen_log(WARN, "[QuickMenu] Required menu API unavailable");
    return;
  }

  bool ok = add_feature(AppSystem_img, quickmenu_namespace, "MainMenuPanel",
                        "CreateNormalMenuItemList", 0,
                        (void *)&quick_menu_list_detour, &quickmenu_list_hook);

  ok &= add_feature(AppSystem_img, quickmenu_namespace, "CustomMenuPanel",
                    "CreateMenuItemList", 0, (void *)&quick_menu_submenu_detour,
                    &quickmenu_submenu_hook);
  ok &= add_feature(AppSystem_img, quickmenu_namespace, "BasicMenuData",
                    "OnSelected", 0, (void *)&quick_menu_selected_detour,
                    &quickmenu_select_hook);

  ok &= add_feature(AppSystem_img, quickmenu_namespace, "ResourceAccessor",
                    "LoadTextAsset", 2, (void *)&quick_menu_text_detour,
                    &quickmenu_text_hook);

  if (!ok)
    api->feature_count = begin;

  quickmenu_enabled = ok;
  if (!ok)
    hen_log(WARN, "[QuickMenu] Incomplete hook set; leaving menu unchanged");
}

#endif
