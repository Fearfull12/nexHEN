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

#define MONO_LEGACY_SOURCE
#include "defs.h"
#include "funcs.h"
#include "mono_scan.h"
#include "sdk_defs.h"

#ifdef __ORBIS__

void operator delete(void *memory, size_t) noexcept { operator delete(memory); }

#define X(name) __typeof__(mono_##name) *mono_call_##name = nullptr;
MONO_OPTIONAL_FUNCTIONS(X)
#undef X

namespace {
constexpr uintptr_t kObjectClass = 0xd06e0, kRootDomain = 0x2a7ab8,
                    kCorlib = 0x2a7d80, kByteClass = 0x2a7d90;

constexpr size_t kCheckedBytes = 64;
constexpr struct {
  MonoFunction function;
  uintptr_t offset;
  uint64_t hash;
} kFunctions[] = {
    {kClassGet, 0x1a830, 0xf83a889709195333ULL},
    {kClassFromType, 0x1b4d0, 0x5887b4dfb9cdc916ULL},
    {kClassInit, 0x203b0, 0x34a418f641dba938ULL},
    {kSetupMethods, 0x223e0, 0x042e49777579db5eULL},
    {kSetupProperties, 0x2e7a0, 0x6a74fe6f10aa45a5ULL},
    {kDescNew, 0x31640, 0xa4ca62c249544c05ULL},
    {kDescMatch, 0x317a0, 0xd0ae0c943ca62be4ULL},
    {kHandleTarget, 0x3d4c0, 0xa8613494b7a68232ULL},
    {kHandleNew, 0x3d560, 0xf026be1a0d454006ULL},
    {kHandleFree, 0x3db90, 0x45826229857ac88fULL},
    {kSignature, 0x83fa0, 0xbe8cc89869fe44abULL},
    {kClassVtable, 0xc8a20, 0x00830c60324e9255ULL},
    {kSetValue, 0xcc8b0, 0x914c5c59198d7bb0ULL},
    {kFieldObject, 0xccc60, 0x11d4c7c29d93c905ULL},
    {kStaticValue, 0xcd3b0, 0x56716407b57e5e83ULL},
    {kObjectNew, 0xcfab0, 0x7d5157ce76dae456ULL},
    {kArrayNew, 0xd0450, 0xd627e0d8440c1376ULL},
    {kFunctionCount, kObjectClass, 0xe5f5d81ed72985a1ULL},
    {kTypeObject, 0xd7ae0, 0x793b14beb3ca2411ULL},
    {kCurrentThread, 0x140200, 0xfad5d0c7903fffa9ULL},
    {kAotMethod, 0x159230, 0x3b244ed10dc2a153ULL},
    {kClearLoadError, 0x823d0, 0x04dfa58f9b67a416ULL},
    {kFunctionCount, 0x34dd0, 0xd7c80b73c6129ce1ULL},
    {kFunctionCount, 0x33dd0, 0x42950baa66425b3dULL},
    {kFunctionCount, 0x33e20, 0x7d4292fcd431c06bULL},
};

constexpr size_t kClassMinAlign = 0x1b, kClassInstanceSize = 0x1c,
                 kClassBits = 0x20, kClassParent = 0x28, kClassImage = 0x38,
                 kClassName = 0x40, kClassSpace = 0x48,
                 kClassMethodCount = 0x94, kClassMethods = 0xb0,
                 kClassExtension = 0x108;
constexpr size_t kExtPropertyCount = 0x4, kExtProperties = 0x10;
constexpr size_t kFieldName = 0x8, kFieldOffset = 0x18;
constexpr size_t kTypeAttributes = 0x8;
constexpr uint8_t kAttributeStatic = 0x10;
constexpr size_t kPropertyName = 0x8, kPropertyGet = 0x10, kPropertySet = 0x18,
                 kPropertySize = 0x28;
constexpr size_t kImageTables = 0xc0, kTableSize = 0x10, kTableRows = 0x8;
constexpr size_t kSignatureParamCount = 0x8, kSignatureParams = 0x10,
                 kObjectHeader = 0x10;
constexpr uint8_t kClassValueType = 0x8;
constexpr int kTableCount = 0x2d;

enum { kHandleWeak, kHandleWeakTrack, kHandleNormal, kHandlePinned };

struct MethodLayout {
  size_t klass, name, flags, impl_flags;
};

constexpr MethodLayout kMethod = {0x0, 0x8, 0x10, 0x12},
                       kFirstMethod = {0x8, 0x18, 0x0, 0x2};

uintptr_t base;
uintptr_t functions[kFunctionCount];
uintptr_t root_domain;
MethodLayout method_layout = kMethod;

template <typename T> T &at(const void *object, size_t offset) {
  return *reinterpret_cast<T *>(reinterpret_cast<uintptr_t>(object) + offset);
}

template <typename T> T global(uintptr_t offset) {
  return *reinterpret_cast<T *>(base + offset);
}

template <typename R, typename... Args>
R call(MonoFunction function, Args... args) {
  return reinterpret_cast<R (*)(Args...)>(functions[function])(args...);
}

MonoClass *legacy_class_get_parent(MonoClass *klass) {
  return at<MonoClass *>(klass, kClassParent);
}

const char *legacy_class_get_name(MonoClass *klass) {
  return at<const char *>(klass, kClassName);
}

const char *legacy_class_get_namespace(MonoClass *klass) {
  return at<const char *>(klass, kClassSpace);
}

gboolean legacy_class_is_valuetype(MonoClass *klass) {
  return (at<uint8_t>(klass, kClassBits) & kClassValueType) != 0;
}

int32_t legacy_class_value_size(MonoClass *klass, uint32_t *align) {
  call<int>(kClassInit, klass);

  if (align)
    *align = at<uint8_t>(klass, kClassMinAlign);

  return at<int32_t>(klass, kClassInstanceSize) - (int32_t)kObjectHeader;
}

MonoClass *legacy_class_from_mono_type(MonoType *type) {
  return call<MonoClass *>(kClassFromType, type);
}

MonoClass *legacy_class_get(MonoImage *image, uint32_t token) {
  MonoClass *klass =
      call<MonoClass *>(kClassGet, image, token, (void *)nullptr);

  if (!klass)
    call<void>(kClearLoadError);

  return klass;
}

MonoVTable *legacy_class_vtable(MonoDomain *domain, MonoClass *klass) {
  return call<MonoVTable *>(kClassVtable, domain, klass, (gboolean) false);
}

MonoClassField *legacy_class_get_field_from_name(MonoClass *klass,
                                                 const char *name) {
  for (; klass; klass = legacy_class_get_parent(klass)) {
    void *iterator = nullptr;

    while (MonoClassField *field = mono_class_get_fields(klass, &iterator)) {
      const char *found = at<const char *>(field, kFieldName);

      if (found && !strcmp(found, name))
        return field;
    }
  }

  return nullptr;
}

MonoMethod *legacy_class_get_methods(MonoClass *klass, void **iter) {
  if (!klass || !iter)
    return nullptr;

  MonoMethod **slot = static_cast<MonoMethod **>(*iter);

  if (slot)
    ++slot;
  else {
    call<int>(kClassInit, klass);
    call<void>(kSetupMethods, klass);
    slot = at<MonoMethod **>(klass, kClassMethods);
  }

  MonoMethod **first = at<MonoMethod **>(klass, kClassMethods);

  if (!first || slot >= first + at<uint32_t>(klass, kClassMethodCount))
    return nullptr;

  *iter = slot;

  return *slot;
}

MonoProperty *legacy_class_get_property_from_name(MonoClass *klass,
                                                  const char *name) {
  for (; klass; klass = legacy_class_get_parent(klass)) {
    call<int>(kClassInit, klass);
    call<void>(kSetupProperties, klass);

    const void *extension = at<void *>(klass, kClassExtension);

    if (!extension)
      continue;

    const auto first = at<uintptr_t>(extension, kExtProperties);
    const uint32_t count = at<uint32_t>(extension, kExtPropertyCount);

    for (uint32_t i = 0; first && i < count; ++i) {
      auto *property =
          reinterpret_cast<MonoProperty *>(first + i * kPropertySize);
      const char *found = at<const char *>(property, kPropertyName);

      if (found && !strcmp(found, name))
        return property;
    }
  }

  return nullptr;
}

MonoMethod *legacy_property_get_get_method(MonoProperty *property) {
  return at<MonoMethod *>(property, kPropertyGet);
}

MonoMethod *legacy_property_get_set_method(MonoProperty *property) {
  return at<MonoMethod *>(property, kPropertySet);
}

const char *legacy_method_get_name(MonoMethod *method) {
  return at<const char *>(method, method_layout.name);
}

uint32_t legacy_method_get_flags(MonoMethod *method, uint32_t *iflags) {
  if (iflags)
    *iflags = at<uint16_t>(method, method_layout.impl_flags);

  return at<uint16_t>(method, method_layout.flags);
}

MonoMethodSignature *legacy_method_signature(MonoMethod *method) {
  return call<MonoMethodSignature *>(kSignature, method, (void *)nullptr);
}

uint32_t legacy_signature_get_param_count(MonoMethodSignature *signature) {
  return at<uint16_t>(signature, kSignatureParamCount);
}

gpointer legacy_aot_get_method(MonoDomain *domain, MonoMethod *method) {
  if (!call<int>(kClassInit, at<MonoClass *>(method, method_layout.klass)))
    return nullptr;

  return call<gpointer>(kAotMethod, domain, method);
}

MonoMethodDesc *legacy_method_desc_new(const char *name, int include_space) {
  return call<MonoMethodDesc *>(kDescNew, name, include_space);
}

MonoMethod *legacy_method_desc_search_in_class(MonoMethodDesc *desc,
                                               MonoClass *klass) {
  void *iterator = nullptr;

  while (MonoMethod *method = legacy_class_get_methods(klass, &iterator))
    if (call<int>(kDescMatch, desc, method))
      return method;

  return nullptr;
}

void legacy_method_desc_free(MonoMethodDesc *desc) {
  void *names = at<void *>(desc, 0) ? at<void *>(desc, 0) : at<void *>(desc, 8);

  if (names)
    mono_free(names);

  mono_free(desc);
}

MonoObject *legacy_field_get_value_object(MonoDomain *domain,
                                          MonoClassField *field,
                                          MonoObject *object) {
  return call<MonoObject *>(kFieldObject, domain, field, object);
}

bool instance_field(MonoObject *object, MonoClassField *field) {
  return object && !(at<uint8_t>(mono_field_get_type(field), kTypeAttributes) &
                     kAttributeStatic);
}

void *field_address(MonoObject *object, MonoClassField *field) {
  return &at<char>(object, at<int32_t>(field, kFieldOffset));
}

void legacy_field_get_value(MonoObject *object, MonoClassField *field,
                            void *value) {
  if (instance_field(object, field))
    call<void>(kSetValue, mono_field_get_type(field), value,
               field_address(object, field), (int)true);
}

void legacy_field_set_value(MonoObject *object, MonoClassField *field,
                            void *value) {
  if (instance_field(object, field))
    call<void>(kSetValue, mono_field_get_type(field),
               field_address(object, field), value, (int)false);
}

void legacy_field_static_get_value(MonoVTable *table, MonoClassField *field,
                                   void *value) {
  call<void>(kStaticValue, call<void *>(kCurrentThread), table, field, value);
}

MonoObject *legacy_object_new(MonoDomain *domain, MonoClass *klass) {
  return call<MonoObject *>(kObjectNew, domain, klass);
}

void *legacy_object_unbox(MonoObject *object) {
  return &at<char>(object, kObjectHeader);
}

MonoArray *legacy_array_new(MonoDomain *domain, MonoClass *klass,
                            uintptr_t length) {
  return length <= INT32_MAX
             ? call<MonoArray *>(kArrayNew, domain, klass, length)
             : nullptr;
}

void legacy_gc_wbarrier_set_arrayref(MonoArray *, void *slot,
                                     MonoObject *value) {
  mono_gc_wbarrier_generic_store(slot, value);
}

uint32_t new_handle(MonoObject *object, int type) {
  return call<uint32_t>(kHandleNew, object, 0U, type);
}

uint32_t legacy_gchandle_new(MonoObject *object, gboolean pinned) {
  return new_handle(object, pinned ? kHandlePinned : kHandleNormal);
}

uint32_t legacy_gchandle_new_weakref(MonoObject *object, gboolean track) {
  return new_handle(object, track ? kHandleWeakTrack : kHandleWeak);
}

MonoObject *legacy_gchandle_get_target(uint32_t handle) {
  return call<MonoObject *>(kHandleTarget, handle);
}

void legacy_gchandle_free(uint32_t handle) { call<void>(kHandleFree, handle); }

MonoReflectionType *legacy_type_get_object(MonoDomain *domain, MonoType *type) {
  return call<MonoReflectionType *>(kTypeObject, domain, type);
}

MonoClass *legacy_get_byte_class() { return global<MonoClass *>(kByteClass); }

MonoImage *legacy_get_corlib() { return global<MonoImage *>(kCorlib); }

MonoDomain *legacy_get_root_domain() {
  return *reinterpret_cast<MonoDomain **>(root_domain);
}

void *legacy_image_get_table_info(MonoImage *image, int table) {
  return table >= 0 && table < kTableCount
             ? &at<char>(image, kImageTables + table * kTableSize)
             : nullptr;
}

int legacy_table_info_get_rows(const void *table) {
  return at<uint32_t>(table, kTableRows) & 0xffffff;
}

struct Property {
  MonoClass *parent;
  const char *name;
  MonoMethod *get, *set;
  Property *next;
};

static_assert(offsetof(Property, name) == kPropertyName &&
              offsetof(Property, get) == kPropertyGet &&
              offsetof(Property, set) == kPropertySet);

Property *properties;

MonoProperty *scanned_class_get_property_from_name(MonoClass *klass,
                                                   const char *name) {
  for (; klass; klass = legacy_class_get_parent(klass)) {
    Property *first = __atomic_load_n(&properties, __ATOMIC_ACQUIRE);

    for (Property *known = first; known; known = known->next)
      if (known->parent == klass && !strcmp(known->name, name))
        return reinterpret_cast<MonoProperty *>(known);

    const std::string wanted(name);
    MonoMethod *get =
        mono_class_get_method_from_name(klass, ("get_" + wanted).c_str(), -1);
    MonoMethod *set =
        mono_class_get_method_from_name(klass, ("set_" + wanted).c_str(), -1);

    if (!get && !set)
      continue;

    auto *property = new Property{klass, strdup(name), get, set, first};

    while (!__atomic_compare_exchange_n(&properties, &property->next, property,
                                        false, __ATOMIC_RELEASE,
                                        __ATOMIC_ACQUIRE))
      ;

    return reinterpret_cast<MonoProperty *>(property);
  }

  return nullptr;
}

struct MethodDesc {
  std::string name;
  std::vector<std::string> parameters;
};

std::string full_type_name(const std::string &name) {
  static constexpr const char *kAliases[][2] = {
      {"bool", "System.Boolean"},  {"int", "System.Int32"},
      {"uint", "System.UInt32"},   {"string", "System.String"},
      {"object", "System.Object"}, {"byte[]", "System.Byte[]"},
  };

  for (const auto &alias : kAliases)
    if (name == alias[0])
      return alias[1];

  return name;
}

MonoMethodDesc *scanned_method_desc_new(const char *name, int) {
  const std::string text(name);
  const size_t colon = text.rfind(':'), open = text.find('('),
               close = text.rfind(')');

  if (colon == std::string::npos || open == std::string::npos ||
      close == std::string::npos || open < colon || close < open)
    return nullptr;

  auto *desc = new MethodDesc{text.substr(colon + 1, open - colon - 1), {}};

  for (size_t at = open + 1; at < close;) {
    const size_t end = std::min(text.find(',', at), close);

    desc->parameters.push_back(full_type_name(text.substr(at, end - at)));
    at = end + 1;
  }

  return reinterpret_cast<MonoMethodDesc *>(desc);
}

void scanned_method_desc_free(MonoMethodDesc *desc) {
  delete reinterpret_cast<MethodDesc *>(desc);
}

bool desc_matches(const MethodDesc &desc, MonoMethod *method) {
  const char *name = legacy_method_get_name(method);

  if (!name || desc.name != name)
    return false;

  MonoMethodSignature *signature = legacy_method_signature(method);

  if (!signature ||
      legacy_signature_get_param_count(signature) != desc.parameters.size())
    return false;

  for (size_t i = 0; i < desc.parameters.size(); ++i) {
    MonoClass *klass = legacy_class_from_mono_type(
        at<MonoType *>(signature, kSignatureParams + i * sizeof(MonoType *)));

    if (!klass ||
        desc.parameters[i] != std::string(legacy_class_get_namespace(klass)) +
                                  "." + legacy_class_get_name(klass))
      return false;
  }

  return true;
}

MonoMethod *scanned_method_desc_search_in_class(MonoMethodDesc *desc,
                                                MonoClass *klass) {
  void *iterator = nullptr;

  while (MonoMethod *method = legacy_class_get_methods(klass, &iterator))
    if (desc_matches(*reinterpret_cast<MethodDesc *>(desc), method))
      return method;

  return nullptr;
}

void scanned_field_static_get_value(MonoVTable *, MonoClassField *field,
                                    void *value) {
  MonoObject *object =
      legacy_field_get_value_object(legacy_get_root_domain(), field, nullptr);
  MonoClass *klass = legacy_class_from_mono_type(mono_field_get_type(field));

  if (!klass || !legacy_class_is_valuetype(klass))
    *static_cast<MonoObject **>(value) = object;
  else if (object)
    memcpy(value, legacy_object_unbox(object),
           legacy_class_value_size(klass, nullptr));
}

MonoReflectionType *scanned_type_get_object(MonoDomain *, MonoType *type) {
  return call<MonoReflectionType *>(kTypeFromHandle, type);
}

MonoImage *scanned_get_corlib() {
  static MonoImage *image = nullptr;

  if (!image) {
    auto *text = reinterpret_cast<MonoObject *>(
        mono_string_new(legacy_get_root_domain(), ""));

    if (text)
      image = at<MonoImage *>(mono_object_get_class(text), kClassImage);
  }

  return image;
}

MonoClass *scanned_get_byte_class() {
  static MonoClass *klass = nullptr;

  if (!klass)
    klass = mono_class_from_name(scanned_get_corlib(), "System", "Byte");

  return klass;
}

struct Region {
  uintptr_t start, end;
  uint8_t unused[0x38];
};

int find_region(uintptr_t address, Region &region) {
  return sceKernelVirtualQuery(reinterpret_cast<const void *>(address), 0,
                               &region, sizeof(region));
}

bool match_known_runtime() {
  const uintptr_t found =
      reinterpret_cast<uintptr_t>(&mono_object_get_class) - kObjectClass;

  if (found & 0x3fff)
    return false;

  for (const auto &function : kFunctions) {
    Region region = {};

    if (find_region(found + function.offset, region))
      return false;

    const auto *code =
        reinterpret_cast<const uint8_t *>(found) + function.offset;
    uint64_t hash = 0xcbf29ce484222325ULL;

    for (size_t i = 0; i < kCheckedBytes; ++i)
      hash = (hash ^ code[i]) * 0x100000001b3ULL;

    if (hash != function.hash)
      return false;
  }

  for (const auto &function : kFunctions)
    if (function.function != kFunctionCount)
      functions[function.function] = found + function.offset;

  base = found;
  root_domain = base + kRootDomain;

  return true;
}

bool scan_runtime() {
  Region region = {};
  MonoScan scan;

  if (const int result = find_region(
          reinterpret_cast<uintptr_t>(&mono_object_get_class), region)) {
    hen_log(ERROR, "[Mono] Could not find the runtime in memory: %s",
            sce_error(result).c_str());
    return false;
  }

  if (!scan_mono_runtime(
          region.start, region.end - region.start,
          reinterpret_cast<uintptr_t>(&mono_class_get_method_from_name),
          scan)) {
    hen_log(ERROR, "[Mono] Could not find %s in this runtime", scan.missing);
    return false;
  }

  memcpy(functions, scan.functions, sizeof(functions));
  root_domain = scan.root_domain;
  method_layout = scan.first_method_layout ? kFirstMethod : kMethod;
  base = region.start;

  return true;
}
} // namespace

bool mono_runtime_is_legacy() { return base != 0; }

bool mono_runtime_ready() {
  unsigned missing = 0, total = 0;

#define X(name) missing += &mono_##name == nullptr, ++total;
  MONO_OPTIONAL_FUNCTIONS(X)
#undef X

  if (!missing) {
#define X(name) mono_call_##name = mono_##name;
    MONO_OPTIONAL_FUNCTIONS(X)
#undef X
    return true;
  }

  const bool known = missing == total && match_known_runtime();

  if (!known && (missing != total || !scan_runtime())) {
#define X(name)                                                                \
  if (!&mono_##name)                                                           \
    hen_log(FAIL, "[Mono] Missing export: mono_" #name);
    MONO_OPTIONAL_FUNCTIONS(X)
#undef X
    return false;
  }

#define X(name) mono_call_##name = legacy_##name;
  MONO_OPTIONAL_FUNCTIONS(X)
#undef X

  if (!known) {
#define X(name) mono_call_##name = scanned_##name;
    X(class_get_property_from_name)
    X(field_static_get_value)
    X(get_byte_class)
    X(get_corlib)
    X(method_desc_free)
    X(method_desc_new)
    X(method_desc_search_in_class)
    X(type_get_object)
#undef X
  }

  hen_log(INFO, "[Mono] Using the %s runtime at %#lx",
          known ? "4.73/4.74" : "old", (unsigned long)base);

  return true;
}

#endif
