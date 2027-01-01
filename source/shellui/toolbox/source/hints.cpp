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
#include "folders.h"
#include "funcs.h"
#include "helpers.h"
#include "nav_patch.h"
#include "shellui_hooks.h"
#include "ui.h"
#include "utilities.h"

#include <sys/syscall.h>

#ifdef __PROSPERO__

static std::vector<uint32_t> hint_widgets;
static uint32_t hint_right = 0;
static float hint_right_width = 0.0f;
static int hint_right_checks = 0;

struct HintItem {
  int guide_type;
  const char *text;
};

static std::string widget_name(MonoObject *widget) {
  MonoClass *klass = find_property_class(widget, "Name");

  if (!klass)
    return "";

  MonoString *name = Get_Property<MonoString *>(klass, widget, "Name");

  return name ? Mono_to_String(name) : "";
}

static int widget_child_count(MonoObject *widget) {
  MonoClass *klass = find_property_class(widget, "ChildrenCount");

  if (!klass)
    return 0;

  return Get_Property<int>(klass, widget, "ChildrenCount");
}

MonoObject *widget_child_at(MonoObject *widget, int index) {
  MonoClass *klass = find_method_class(widget, "GetChildAt", 1);

  if (!klass)
    return nullptr;

  return Invoke<MonoObject *>(pui_img, klass, widget, "GetChildAt", index);
}

MonoObject *find_descendant(MonoObject *widget, const char *name, int depth) {
  if (!widget || depth > 6)
    return nullptr;

  if (widget_name(widget) == name)
    return widget;

  int count = widget_child_count(widget);

  for (int i = 0; i < count; i++)
    if (MonoObject *found =
            find_descendant(widget_child_at(widget, i), name, depth + 1))
      return found;

  return nullptr;
}

void drop_hint_strip() {
  for (uint32_t handle : hint_widgets) {
    if (!handle)
      continue;

    if (MonoObject *w = mono_gchandle_get_target(handle)) {
      if (MonoClass *klass = find_method_class(w, "RemoveFromParent", 0))
        Invoke<void>(pui_img, klass, w, "RemoveFromParent");
    }

    mono_gchandle_free(handle);
  }

  hint_widgets.clear();

  if (hint_right)
    mono_gchandle_free(hint_right);

  hint_right = 0;
  hint_right_width = 0.0f;
  hint_right_checks = 0;
}

static MonoObject *build_hint_guide(MonoObject *root, const char *name,
                                    const HintItem *items, size_t count,
                                    float x) {
  MonoObject *guide = create_key_guide(name, x, kHintTop, kHintWidth);

  if (!guide)
    return nullptr;

  size_t added = 0;

  for (size_t i = 0; i < count; i++)
    if (key_guide_add(guide, items[i].guide_type, items[i].text))
      added++;

  if (added != count || key_guide_count(guide) != (int)count) {
    hen_log(WARN, "[Footer] %s took %lu of %lu hints, not showing it", name,
            (unsigned long)added, (unsigned long)count);
    return nullptr;
  }

  widget_append_child(root, guide);
  scale_widget(guide, kHintScale);
  key_guide_show(guide);
  hint_widgets.push_back(mono_gchandle_new(guide, 1));

  return guide;
}

static MonoObject *page_root(MonoObject *page) {
  MonoClass *klass = find_property_class(page, "RootWidget");

  return klass ? Get_Property<MonoObject *>(klass, page, "RootWidget")
               : nullptr;
}

static MonoObject *child_by_name(MonoObject *root, const char *name) {
  MonoClass *finder = find_method_class(root, "FindChildByName", 1);

  return finder ? Invoke<MonoObject *>(pui_img, finder, root, "FindChildByName",
                                       mono_string_new(Root_Domain, name))
                : nullptr;
}

static const HintItem *shoulder_hints(size_t &count) {
  static const HintItem order[] = {{kGuideL1, "Move Up"},
                                   {kGuideR1, "Move Down"}};
  static const HintItem tabs[] = {{kGuideL1, "Previous File"},
                                  {kGuideR1, "Next File"}};
  static const HintItem removal[] = {{kGuideSquare, "Remove"}};

  count = ARRAY_COUNT(order);

  if (open_page == "auto_payloads" || open_page == "overlay_order" ||
      open_page == kFolderSortKey)
    return order;

  if (open_page == "cheats" && cheat_tab_count() > 1)
    return tabs;

  count = ARRAY_COUNT(removal);

  return open_page == "pkg_queue" && !pkg_queue_rows.empty() ? removal
                                                             : nullptr;
}

static void spawn_right_hint(MonoObject *root) {
  size_t count = 0;
  const HintItem *shoulder = shoulder_hints(count);

  if (!shoulder)
    return;

  MonoObject *guide =
      build_hint_guide(root, kHintRightName, shoulder, count, kHintRightStart);

  if (!guide)
    return;

  if (hint_right)
    mono_gchandle_free(hint_right);

  hint_right = mono_gchandle_new(guide, 1);
  hint_right_width = 0.0f;
  hint_right_checks = kHintRightSettle;
}

void sync_right_hint(MonoObject *page) {
  size_t count = 0;
  MonoObject *root = page_root(page);
  MonoObject *shown = root ? child_by_name(root, kHintRightName) : nullptr;

  if (!root || (shown != nullptr) == (shoulder_hints(count) != nullptr))
    return;

  if (!shown) {
    spawn_right_hint(root);
    return;
  }

  for (auto handle = hint_widgets.begin(); handle != hint_widgets.end();
       ++handle)
    if (handle_target(*handle) == shown) {
      remove_widget(&*handle);
      hint_widgets.erase(handle);
      return;
    }
}

void spawn_hint_strip(MonoObject *page) {
  MonoObject *root = page_root(page);

  if (!root || child_by_name(root, kHintName))
    return;

  static const HintItem left[] = {{kGuideEnter, "Select"},
                                  {kGuideBack, "Back"},
                                  {kGuideTriangle, "Refresh"}};

  static const HintItem confirm[] = {{kGuideEnter, "Confirm"},
                                     {kGuideBack, "Back"}};

  const bool sorting = open_page == kFolderSortKey;
  size_t count = sorting             ? ARRAY_COUNT(confirm)
                 : open_page.empty() ? ARRAY_COUNT(left) - 1
                                     : ARRAY_COUNT(left);

  build_hint_guide(root, kHintName, sorting ? confirm : left, count, kHintLeft);

  spawn_right_hint(root);
}

void align_right_hints() {
  if (!hint_right || hint_right_checks <= 0)
    return;

  hint_right_checks--;

  MonoObject *guide = mono_gchandle_get_target(hint_right);

  if (!guide) {
    mono_gchandle_free(hint_right);
    hint_right = 0;
    return;
  }

  MonoClass *klass = find_property_class(guide, "Width");

  if (!klass)
    return;

  float width = Get_Property<float>(klass, guide, "Width");
  float change = width - hint_right_width;

  if (width <= 1.0f || (change < 0.5f && change > -0.5f))
    return;

  float x = kHintRightEdge - width * kHintScale;

  hint_right_width = width;
  Set_Property(klass, guide, "X", x);
}

#endif
