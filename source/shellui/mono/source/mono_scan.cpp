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

#ifdef __ORBIS__

#include "mono_scan.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace {
enum Text {
  kTextToken,
  kTextFromType,
  kTextFromTypeOld,
  kTextRecursive,
  kTextConstructor,
  kTextSignature,
  kTextVtable,
  kTextSetValue,
  kTextFieldObject,
  kTextAotMissing,
  kTextAotFound,
  kTextCount,
};

constexpr const char *kTexts[kTextCount] = {
    "unknown token type %x",
    "MonoClass::FromType: implement me 0x%02x\n",
    "mono_class_from_mono_type: implement me 0x%02x\n",
    "Recursive type definition detected",
    ".ctor",
    "Could not load signature of %s:%s due to: %s",
    "!(field->type->attrs & FIELD_ATTRIBUTE_HAS_DEFAULT)",
    "got type %x",
    "Could not retrieve the vtable for type %s in mono_field_get_value_object",
    "AOT NOT FOUND: %s.\n",
    "AOT FOUND method %s [%p - %p %p]\n",
};

constexpr struct {
  MonoFunction function;
  const char *name;
} kRegistered[] = {
    {kHandleTarget, "mono_gchandle_get_target"},
    {kObjectNew, "mono_object_new"},
    {kArrayNew, "mono_array_new"},
    {kTypeFromHandle, "type_from_handle"},
};

constexpr const char *kNames[kScannedCount] = {
    "mono_class_get",           "mono_class_from_mono_type",
    "mono_class_init",          "mono_class_setup_methods",
    "mono_loader_clear_error",  "mono_gchandle_get_target",
    "GCHandle.GetTargetHandle", "mono_gchandle_free",
    "mono_method_signature",    "mono_class_vtable",
    "mono_copy_value",          "mono_field_get_value_object",
    "mono_object_new",          "mono_array_new",
    "mono_aot_get_method",      "type_from_handle",
};

constexpr size_t kCallSize = 5, kLeaSize = 7;
constexpr int kAny = -1;

using Functions = std::vector<uintptr_t>;

void add(Functions &list, uintptr_t function) {
  if (function && std::find(list.begin(), list.end(), function) == list.end())
    list.push_back(function);
}

bool contains(const Functions &list, uintptr_t function) {
  return std::find(list.begin(), list.end(), function) != list.end();
}

uintptr_t only(const Functions &list) {
  return list.size() == 1 ? list.front() : 0;
}

class Scanner {
public:
  Scanner(uintptr_t text, size_t size)
      : text_(reinterpret_cast<const uint8_t *>(text)), size_(size) {}

  bool run(uintptr_t get_method, MonoScan &scan) {
    if (!find_functions())
      return false;

    find_texts(scan);

    const Functions called = callees(body_of(get_method));
    uintptr_t *found = scan.functions;
    Functions from_type = users_[kTextFromType], aot, constructors, signatures;

    for (uintptr_t function : users_[kTextFromTypeOld])
      add(from_type, function);

    found[kClassGet] = only(users_[kTextToken]);
    found[kClassFromType] = only(from_type);
    found[kClassInit] = only(users_[kTextRecursive]);
    found[kSetValue] = only(users_[kTextSetValue]);
    found[kFieldObject] = only(users_[kTextFieldObject]);

    for (uintptr_t function : users_[kTextAotMissing])
      if (!contains(users_[kTextAotFound], function))
        add(aot, function);

    for (uintptr_t function : called) {
      if (function != found[kClassInit] &&
          contains(users_[kTextConstructor], function))
        add(constructors, function);

      if (contains(users_[kTextSignature], function))
        add(signatures, function);
    }

    found[kAotMethod] = only(aot);
    found[kSetupMethods] = only(constructors);
    found[kSignature] = only(signatures);
    found[kClearLoadError] = find_clear_error();

    if (found[kObjectNew]) {
      const uintptr_t vtable = only(users_[kTextVtable]);

      if (contains(callees(found[kObjectNew]), vtable))
        found[kClassVtable] = vtable;
    }

    if (found[kTypeFromHandle]) {
      const Functions used = callees(found[kTypeFromHandle]);

      if (!contains(used, found[kClassFromType]))
        found[kClassFromType] = 0;

      if (!contains(used, found[kClassInit]))
        found[kClassInit] = 0;
    }

    find_handles(found);

    for (size_t i = 0; i < kScannedCount; ++i)
      if (!found[i])
        scan.missing = kNames[i];

    if (!scan.missing && !find_root_domain(scan))
      scan.missing = "mono_get_root_domain";

    if (!scan.missing && !find_method_layout(body_of(get_method), scan))
      scan.missing = "MonoMethod";

    return !scan.missing;
  }

private:
  const uint8_t *text_;
  size_t size_;
  Functions starts_;
  Functions users_[kTextCount];
  uintptr_t attach_ = 0;

  uintptr_t address(size_t offset) const {
    return reinterpret_cast<uintptr_t>(text_ + offset);
  }

  size_t offset(uintptr_t pointer) const {
    return pointer - reinterpret_cast<uintptr_t>(text_);
  }

  template <typename T> T read(size_t at) const {
    T value;

    memcpy(&value, text_ + at, sizeof(value));

    return value;
  }

  uintptr_t relative(size_t at) const {
    return address(at + sizeof(int32_t)) + read<int32_t>(at);
  }

  bool matches(size_t at, std::initializer_list<int> bytes) const {
    if (at > size_ || size_ - at < bytes.size())
      return false;

    for (int byte : bytes)
      if (const uint8_t value = text_[at++]; byte != kAny && byte != value)
        return false;

    return true;
  }

  bool text_is(uintptr_t pointer, const char *wanted) const {
    const size_t at = offset(pointer), length = strlen(wanted) + 1;

    return at && at < size_ && size_ - at >= length && !text_[at - 1] &&
           !memcmp(text_ + at, wanted, length);
  }

  bool find_functions() {
    for (size_t at = 0; at + 12 < size_; at += 4) {
      if (!matches(at, {0x01, 0x1b, 0x03, 0x3b}))
        continue;

      const uint32_t count = read<uint32_t>(at + 8);

      if (count < 2 || count > (size_ - at - 12) / 8)
        continue;

      Functions starts(count);
      bool sorted = true;

      for (uint32_t i = 0; sorted && i < count; ++i) {
        starts[i] = address(at) + read<int32_t>(at + 12 + i * 8);
        sorted = offset(starts[i]) < size_ && (!i || starts[i] > starts[i - 1]);
      }

      if (sorted) {
        starts_ = std::move(starts);
        return true;
      }
    }

    return false;
  }

  uintptr_t owner(uintptr_t pointer) const {
    auto next = std::upper_bound(starts_.begin(), starts_.end(), pointer);

    return next == starts_.begin() ? 0 : *(next - 1);
  }

  uintptr_t after(uintptr_t function) const {
    auto next = std::upper_bound(starts_.begin(), starts_.end(), function);

    return next == starts_.end() ? address(size_) : *next;
  }

  bool is_function(uintptr_t pointer) const {
    return std::binary_search(starts_.begin(), starts_.end(), pointer);
  }

  Functions callees(uintptr_t function) const {
    Functions list;

    if (!function)
      return list;

    for (size_t at = offset(function), end = offset(after(function));
         at + kCallSize <= end; ++at)
      if ((text_[at] == 0xe8 || text_[at] == 0xe9) &&
          is_function(relative(at + 1)))
        add(list, relative(at + 1));

    return list;
  }

  uintptr_t body_of(uintptr_t function) const {
    for (int depth = 0; depth < 3; ++depth) {
      if (!is_function(function) || after(function) - function > 0x20)
        break;

      const Functions next = callees(function);

      if (next.size() != 1)
        break;

      function = next.front();
    }

    return function;
  }

  void find_texts(MonoScan &scan) {
    Functions registered[std::size(kRegistered)], attach;

    for (size_t at = kLeaSize; at + kLeaSize <= size_; ++at) {
      if (text_[at + 1] != 0x8d || (text_[at] & 0xfb) != 0x48 ||
          (text_[at + 2] & 0xc7) != 0x05)
        continue;

      const uintptr_t target = relative(at + 3);

      if (offset(target) >= size_)
        continue;

      for (size_t i = 0; i < kTextCount; ++i)
        if (text_is(target, kTexts[i]))
          add(users_[i], owner(address(at)));

      if (!matches(at - kLeaSize, {0x48, 0x8d, 0x3d, kAny, kAny, kAny, kAny,
                                   0x48, 0x8d, 0x35}))
        continue;

      const uintptr_t function = relative(at - kLeaSize + 3);

      if (!is_function(function))
        continue;

      for (size_t i = 0; i < std::size(kRegistered); ++i)
        if (text_is(target, kRegistered[i].name))
          add(registered[i], function);

      if (text_is(target, "mono_jit_thread_attach"))
        add(attach, function);
    }

    for (size_t i = 0; i < std::size(kRegistered); ++i)
      scan.functions[kRegistered[i].function] = only(registered[i]);

    attach_ = only(attach);
  }

  uintptr_t find_clear_error() const {
    Functions found;

    for (size_t at = 0; at + 31 <= size_; ++at) {
      if (!matches(at, {0x48, 0x8b, 0x7b, 0x08, 0xe8, kAny, kAny, kAny,
                        kAny, 0x48, 0x8b, 0x7b, 0x10, 0xe8, kAny, kAny,
                        kAny, kAny, 0x48, 0x8b, 0x7b, 0x30, 0xe8, kAny,
                        kAny, kAny, kAny, 0x48, 0x89, 0xdf, 0xe8}))
        continue;

      const uintptr_t function = owner(address(at));

      if (function && after(function) - function <= 0x80)
        add(found, function);
    }

    return only(found);
  }

  void find_handles(uintptr_t *found) const {
    if (!found[kHandleTarget])
      return;

    const uintptr_t create = after(found[kHandleTarget]);
    uintptr_t function = create;

    for (size_t at = offset(create); at < offset(create) + 0x40; ++at)
      if (matches(at, {0x83, 0xfa, 0xff}) ||
          (matches(at, {0xff, 0xc2}) && compares_type(at, create)))
        found[kHandleNew] = create;

    for (int i = 0; i < 6; ++i) {
      function = after(function);

      const size_t at = offset(function);
      const size_t jump =
          matches(at, {0x55, 0x48, 0x89, 0xe5, 0x5d}) ? at + 5 : at;

      if (matches(jump, {0xe9, kAny, kAny, kAny, kAny}) &&
          relative(jump + 1) == after(function)) {
        found[kHandleFree] = after(function);
        return;
      }
    }
  }

  bool compares_type(size_t at, uintptr_t function) const {
    for (; at < offset(function) + 0x40; ++at)
      if (matches(at, {0x83, 0xfa, 0x04}))
        return true;

    return false;
  }

  bool find_root_domain(MonoScan &scan) const {
    if (!attach_)
      return false;

    for (size_t at = offset(attach_), end = at + 0x30; at < end; ++at) {
      if (matches(at, {0x48, 0x0f, 0x44, 0x1d})) {
        scan.root_domain = relative(at + 4);
        return true;
      }

      if (!matches(at, {0x75, kAny, 0xe8}))
        continue;

      const size_t getter = offset(relative(at + 3));

      if (getter < size_ &&
          matches(getter, {0x48, 0x8b, 0x05, kAny, kAny, kAny, kAny, 0xc3})) {
        scan.root_domain = relative(getter + 3);
        return true;
      }
    }

    return false;
  }

  bool find_method_layout(uintptr_t function, MonoScan &scan) const {
    for (size_t at = offset(function), end = offset(after(function)); at < end;
         ++at) {
      if (!matches(at,
                   {0xe8, kAny, kAny, kAny, kAny, 0x0f, 0xb7, 0x40, 0x08}) ||
          relative(at + 1) != scan.functions[kSignature])
        continue;

      for (size_t next = at + 9; next < at + 0x40; ++next) {
        if (matches(next, {0x0f, 0xb7, 0x43, 0x10}))
          return true;

        if (matches(next, {0x0f, 0xb7, 0x03})) {
          scan.first_method_layout = true;
          return true;
        }
      }
    }

    return false;
  }
};
} // namespace

bool scan_mono_runtime(uintptr_t text, size_t size, uintptr_t get_method,
                       MonoScan &scan) {
  scan = {};

  if (!Scanner(text, size).run(get_method, scan)) {
    if (!scan.missing)
      scan.missing = "function table";

    return false;
  }

  return true;
}

#endif
