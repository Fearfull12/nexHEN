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
#include "log.h"
#include "system_includes.h"

#include "defs.h"
#include "funcs.h"
#include "helpers.h"
#include "hooks_internal.h"
#include "ui.h"
#include "utilities.h"

#include <array>
#include <vector>

#ifdef __ORBIS__

static constexpr const char *kTopMenu = "Sce.Vsh.ShellUI.TopMenu";

static uint32_t shortcut_handle;

unsigned system_tile_hook = ~0u;
static uint32_t tile_area, tile_icon, tile_voice;
static bool tile_failed;

static bool dress_icon(MonoObject *icon) {
  MonoRoot image(get_field_value(icon, "m_iconImage"));
  MonoRoot label(get_field_value(icon, "m_iconLabel"));

  if (!image.get() || !label.get())
    return false;

  MonoRoot uri((MonoObject *)mono_string_new(Root_Domain, LOGO_URI));
  MonoRoot title((MonoObject *)mono_string_new(Root_Domain, TOOLBOX_TITLE));
  MonoClass *klass =
      mono_class_from_name(AppSystem_img, kTopMenu, "TopMenuPlugin");
  MonoMethod *load = find_method(klass, "SetImageForSystemArea", 5);

  if (!load)
    load = find_method(klass, "SetImage", 5);

  if (!load)
    load = find_method(klass, "SetImage", 4);

  void *args[] = {image.get(), uri.get(), uri.get(), nullptr, nullptr};
  int ok = 0;

  invoke_managed(load, nullptr, args, &ok);

  if (!ok || !set_property_value(label.get(), "Text", title.get()))
    return false;

  MonoClass *label_class = mono_object_get_class(label.get());
  MonoClass *image_class = mono_object_get_class(image.get());
  const float fitted = Call<float>(
      nullptr, find_method(label_class, "GetTextWidth", 0), label.get());
  const float center =
      Get_Property<float>(image_class, image.get(), "X") +
      Get_Property<float>(image_class, image.get(), "Width") / 2.0f;

  if (fitted > 0.0f) {
    Set_Property(label_class, label.get(), "Width", fitted);
    Set_Property(label_class, label.get(), "X", center - fitted / 2.0f);
  }

  return true;
}

static MonoObject *copy_widget(MonoObject *source) {
  static const char *const properties[] = {"Name",
                                           "X",
                                           "Y",
                                           "Width",
                                           "Height",
                                           "Pivot",
                                           "ImageScaleType",
                                           "Font",
                                           "TextColor",
                                           "TextShadow",
                                           "HorizontalAlignment",
                                           "VerticalAlignment",
                                           "LineBreak",
                                           "TextTrimming"};
  MonoClass *klass = mono_object_get_class(source);
  MonoRoot copy(new_instance(klass));

  if (!copy.get())
    return nullptr;

  for (const char *property : properties)
    if (MonoObject *value = get_property_object(klass, source, property))
      Set_Property_Invoke(klass, copy.get(), property, value);

  return copy.get();
}

static MonoObject *voice_list(MonoObject *area) {
  MonoObject *guides = get_field_value(area, "m_voiceGuideList");

  return guides ? guides : get_field_value(area, "m_voiceLabelList");
}

static bool number_voices(MonoObject *voices) {
  const int count = list_count(voices);

  for (int i = 0; i < count; ++i) {
    MonoRoot voice(list_item(voices, i));
    MonoRoot action(get_field_value(voice.get(), "VoiceActionEvent"));

    if (!action.get())
      continue;

    MonoRoot target(get_field_value(action.get(), "m_target"));
    MonoClassField *number =
        target.get() ? mono_class_get_field_from_name(
                           mono_object_get_class(target.get()), "num")
                     : nullptr;

    if (!number)
      return false;

    mono_field_set_value(target.get(), number, &i);
  }

  return true;
}

static bool place_first(MonoObject *list, MonoObject *item, bool keep = true) {
  const int count = list_count(list);
  std::vector<uint32_t> others;
  void *args[] = {item};

  for (int i = 0; i < count; ++i)
    if (MonoObject *other = list_item(list, i); other != item)
      others.push_back(mono_gchandle_new(other, 0));

  call_method(list, "Clear", 0);

  if (keep)
    call_method(list, "Add", 1, args);

  for (auto &handle : others) {
    args[0] = handle_target(handle);
    call_method(list, "Add", 1, args);
    release_handle(&handle);
  }

  return list_count(list) == (int)others.size() + keep;
}

static MonoObject *add_voice_entry(MonoObject *area, MonoObject *base) {
  MonoClass *klass = mono_object_get_class(area);
  MonoMethod *guide = find_method(klass, "createVoiceGuide", 1);
  MonoMethod *create =
      guide ? guide : find_method(klass, "createVoiceLabel", 1);
  MonoRoot key((MonoObject *)mono_string_new(Root_Domain, "msg_settings"));
  MonoRoot title((MonoObject *)mono_string_new(Root_Domain, TOOLBOX_TITLE));
  void *key_args[] = {key.get()};
  void *title_args[] = {title.get()};
  int ok = 0;

  invoke_managed(create, area, key_args, &ok);

  MonoRoot voices(voice_list(area));
  MonoRoot voice(ok ? list_item(voices.get(), list_count(voices.get()) - 1)
                    : nullptr);

  if (!voice.get())
    return nullptr;

  if (guide) {
    call_method(voice.get(), "SetLabel", 1, title_args);
    return voice.get();
  }

  MonoRoot id((MonoObject *)mono_string_new(Root_Domain, "nexhen_toolbox"));

  set_property_value(voice.get(), "ID", id.get());
  set_property_value(voice.get(), "VoiceText", title.get());

  return widget_append_child(base, voice.get()) ? voice.get() : nullptr;
}

static bool add_tile(MonoObject *area, MonoObject *icons,
                     MonoObject *settings) {
  using Pair = std::array<float, 2>;

  MonoRoot base(get_field_value(area, "m_baseWidget"));
  MonoRoot voices(voice_list(area));
  MonoRoot stock_panel(get_field_value(settings, "m_basePanel"));
  MonoRoot stock_image(get_field_value(settings, "m_iconImage"));
  MonoRoot stock_label(get_field_value(settings, "m_iconLabel"));
  const Pair place =
      MonoResult<Pair>(get_field_value(settings, "m_defaultPos"));
  const Pair size =
      MonoResult<Pair>(get_field_value(settings, "m_defaultSize"));

  if (!base.get() || !stock_panel.get() || !stock_image.get() ||
      !stock_label.get() || size[0] <= 0.0f || size[1] <= 0.0f ||
      !number_voices(voices.get()))
    return false;

  MonoRoot panel(copy_widget(stock_panel.get()));
  MonoRoot stock_copy(copy_widget(stock_image.get()));
  MonoRoot image(copy_widget(stock_image.get()));
  MonoRoot label(copy_widget(stock_label.get()));

  if (!panel.get() || !stock_copy.get() || !image.get() || !label.get())
    return false;

  MonoClass *panel_class = mono_object_get_class(panel.get());
  MonoClass *klass = mono_object_get_class(settings);
  MonoRoot name((MonoObject *)mono_string_new(Root_Domain, "m_nexhenPanel"));

  set_property_value(panel.get(), "Name", name.get());
  Set_Property(panel_class, panel.get(), "X", place[0]);
  Set_Property(panel_class, panel.get(), "Y", place[1]);
  Set_Property(panel_class, panel.get(), "Width", size[0]);
  Set_Property(panel_class, panel.get(), "Height", size[1]);

  if (!widget_append_child(panel.get(), stock_copy.get()) ||
      !widget_append_child(panel.get(), label.get()))
    return false;

  MonoRoot icon(new_object(klass));
  void *panel_args[] = {panel.get()};
  void *no_animation[] = {nullptr};
  int ok = 0;

  invoke_managed(find_method(klass, ".ctor", 1), icon.get(), panel_args, &ok);

  if (!ok)
    return false;

  call_method(stock_copy.get(), "RemoveFromParent", 0);

  if (!widget_append_child(panel.get(), image.get()) ||
      !set_property_value(icon.get(), "SettingImage", image.get()) ||
      !dress_icon(icon.get()))
    return false;

  MonoRoot voice(add_voice_entry(area, base.get()));

  if (!voice.get() || list_count(voices.get()) <= list_count(icons))
    return false;

  call_method(icon.get(), "IconClose", 1, no_animation);

  if (!widget_append_child(base.get(), panel.get()))
    return false;

  tile_area = mono_gchandle_new(area, 0);
  tile_icon = mono_gchandle_new(icon.get(), 0);
  tile_voice = mono_gchandle_new(voice.get(), 0);

  return place_first(icons, icon.get()) &&
         place_first(voices.get(), voice.get()) && number_voices(voices.get());
}

static void forget_tile() {
  release_handle(&tile_area);
  release_handle(&tile_icon);
  release_handle(&tile_voice);
}

static void refresh_tile(MonoObject *area, MonoObject *icons,
                         MonoObject *settings) {
  if (tile_failed || system_tile_hook >= api->feature_count ||
      !features()[system_tile_hook].code.hook.installed ||
      MonoResult<int>(get_field_value(area, "m_menuState")) == 1)
    return;

  MonoRoot icon(handle_target(tile_icon));

  if (icon.get() && handle_target(tile_area) == area) {
    if (list_item(icons, 0) != icon.get())
      place_first(icons, icon.get());

    return;
  }

  forget_tile();
  tile_failed = !add_tile(area, icons, settings);

  if (tile_failed)
    hen_log(WARN, "[Toolbox] The home screen tile could not be added; the "
                  "toolbox is in Settings only");
  else
    hen_log(INFO, "[Toolbox] Added a home screen tile");
}

void system_tile_key_detour(MonoObject *icon, MonoObject *sender,
                            MonoObject *event) {
  MonoHookScope active;

  if (stopping() || !icon || !event || icon != handle_target(tile_icon)) {
    original<void (*)(MonoObject *, MonoObject *, MonoObject *)>(
        system_tile_hook)(icon, sender, event);
    return;
  }

  MonoRoot icon_root(icon), sender_root(sender), event_root(event);
  MonoClass *klass = mono_object_get_class(event);
  constexpr int pressed = 1, enter = 5;

  if (Get_Property<int>(klass, event, "KeyEventType") == pressed &&
      Get_Property<int>(klass, event, "KeyType") == enter) {
    bool handled = true;

    ps_plus_launch_detour(nullptr);
    set_property_value(event, "Handled", &handled);
  }

  void *args[] = {sender, event};

  invoke_managed(find_method(mono_class_get_parent(mono_object_get_class(icon)),
                             "IconKeyEventReceived", 2),
                 icon, args);
}

void release_toolbox_shortcut() {
  MonoRoot area(handle_target(tile_area));
  MonoRoot icon(handle_target(tile_icon));
  MonoRoot voice(handle_target(tile_voice));

  if (icon.get() && area.get() == system_area_panel()) {
    MonoRoot icons(get_field_value(area.get(), "m_systemAreaIconList"));
    MonoRoot voices(voice_list(area.get()));
    MonoRoot panel(get_field_value(icon.get(), "m_basePanel"));

    place_first(icons.get(), icon.get(), false);
    place_first(voices.get(), voice.get(), false);
    number_voices(voices.get());
    call_method(icon.get(), "Dispose", 0);

    for (MonoObject *widget : {voice.get(), panel.get()}) {
      call_method(widget, "RemoveFromParent", 0);
      call_method(widget, "Dispose", 0);
    }
  }

  forget_tile();
  release_handle(&shortcut_handle);
}

void refresh_toolbox_shortcut() {
  MonoRoot area(system_area_panel());
  MonoRoot icons(get_field_value(area.get(), "m_systemAreaIconList"));
  const int count = list_count(icons.get());

  if (count < 1 || count > 32)
    return;

  for (int i = 0; i < count; ++i) {
    MonoRoot icon(list_item(icons.get(), i));
    const std::string name =
        icon.get() ? mono_class_get_name(mono_object_get_class(icon.get()))
                   : "";

    if (name == "SystemAreaIconSetting" && system_tile_hook != ~0u) {
      refresh_tile(area.get(), icons.get(), icon.get());
      return;
    }

    if (name != "SystemAreaIconPSPlus")
      continue;

    if (icon.get() == handle_target(shortcut_handle) || !dress_icon(icon.get()))
      return;

    release_handle(&shortcut_handle);
    shortcut_handle = mono_gchandle_new(icon.get(), 0);

    return;
  }
}

#endif
