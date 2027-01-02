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

#ifdef __ORBIS__

#define X(name) __typeof__(mono_##name) *mono_call_##name = nullptr;
MONO_OPTIONAL_FUNCTIONS(X)
#undef X

namespace {
// Offsets into libMonoVirtualMachine.sprx of firmwares 4.73 and 4.74.
enum : uintptr_t {
  kClassGet = 0x1a830,
  kClassFromType = 0x1b4d0,
  kClassInit = 0x203b0,
  kSetupMethods = 0x223e0,
  kClearLoadError = 0x823d0,
  kSetupProperties = 0x2e7a0,
  kDescNew = 0x31640,
  kDescMatch = 0x317a0,
  kHandleTarget = 0x3d4c0,
  kHandleNew = 0x3d560,
  kHandleFree = 0x3db90,
  kSignature = 0x83fa0,
  kClassVtable = 0xc8a20,
  kSetValue = 0xcc8b0,
  kFieldObject = 0xccc60,
  kStaticValue = 0xcd3b0,
  kObjectNew = 0xcfab0,
  kArrayNew = 0xd0450,
  kObjectClass = 0xd06e0,
  kTypeObject = 0xd7ae0,
  kCurrentThread = 0x140200,
  kAotMethod = 0x159230,
  kRootDomain = 0x2a7ab8,
  kCorlib = 0x2a7d80,
  kByteClass = 0x2a7d90,
};

// FNV-1a of 64 bytes each; the last three reference the globals above.
constexpr size_t kCheckedBytes = 64;
constexpr struct {
  uintptr_t offset;
  uint64_t hash;
} kFunctions[] = {
    {kClassGet, 0xf83a889709195333ULL},
    {kClassFromType, 0x5887b4dfb9cdc916ULL},
    {kClassInit, 0x34a418f641dba938ULL},
    {kSetupMethods, 0x042e49777579db5eULL},
    {kSetupProperties, 0x6a74fe6f10aa45a5ULL},
    {kDescNew, 0xa4ca62c249544c05ULL},
    {kDescMatch, 0xd0ae0c943ca62be4ULL},
    {kHandleTarget, 0xa8613494b7a68232ULL},
    {kHandleNew, 0xf026be1a0d454006ULL},
    {kHandleFree, 0x45826229857ac88fULL},
    {kSignature, 0xbe8cc89869fe44abULL},
    {kClassVtable, 0x00830c60324e9255ULL},
    {kSetValue, 0x914c5c59198d7bb0ULL},
    {kFieldObject, 0x11d4c7c29d93c905ULL},
    {kStaticValue, 0x56716407b57e5e83ULL},
    {kObjectNew, 0x7d5157ce76dae456ULL},
    {kArrayNew, 0xd627e0d8440c1376ULL},
    {kObjectClass, 0xe5f5d81ed72985a1ULL},
    {kTypeObject, 0x793b14beb3ca2411ULL},
    {kCurrentThread, 0xfad5d0c7903fffa9ULL},
    {kAotMethod, 0x3b244ed10dc2a153ULL},
    {kClearLoadError, 0x04dfa58f9b67a416ULL},
    {0x34dd0, 0xd7c80b73c6129ce1ULL},
    {0x33dd0, 0x42950baa66425b3dULL},
    {0x33e20, 0x7d4292fcd431c06bULL},
};

constexpr size_t kClassMinAlign = 0x1b, kClassInstanceSize = 0x1c,
                 kClassBits = 0x20, kClassParent = 0x28, kClassName = 0x40,
                 kClassSpace = 0x48, kClassMethodCount = 0x94,
                 kClassMethods = 0xb0, kClassExtension = 0x108;
constexpr size_t kExtPropertyCount = 0x4, kExtProperties = 0x10;
constexpr size_t kMethodClass = 0x0, kMethodName = 0x8, kMethodFlags = 0x10,
                 kMethodImplFlags = 0x12;
constexpr size_t kFieldName = 0x8, kFieldOffset = 0x18;
constexpr size_t kTypeAttributes = 0x8;
constexpr uint8_t kAttributeStatic = 0x10;
constexpr size_t kPropertyName = 0x8, kPropertyGet = 0x10, kPropertySet = 0x18,
                 kPropertySize = 0x28;
constexpr size_t kImageTables = 0xc0, kTableSize = 0x10, kTableRows = 0x8;
constexpr size_t kSignatureParamCount = 0x8, kObjectHeader = 0x10;
constexpr uint8_t kClassValueType = 0x8;
constexpr int kTableCount = 0x2d;

enum { kHandleWeak, kHandleWeakTrack, kHandleNormal, kHandlePinned };

uintptr_t base;

template <typename T> T &at(const void *object, size_t offset) {
  return *reinterpret_cast<T *>(reinterpret_cast<uintptr_t>(object) + offset);
}

template <typename T> T global(uintptr_t offset) {
  return *reinterpret_cast<T *>(base + offset);
}

template <typename R, typename... Args> R call(uintptr_t offset, Args... args) {
  return reinterpret_cast<R (*)(Args...)>(base + offset)(args...);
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
  return at<const char *>(method, kMethodName);
}

uint32_t legacy_method_get_flags(MonoMethod *method, uint32_t *iflags) {
  if (iflags)
    *iflags = at<uint16_t>(method, kMethodImplFlags);

  return at<uint16_t>(method, kMethodFlags);
}

MonoMethodSignature *legacy_method_signature(MonoMethod *method) {
  return call<MonoMethodSignature *>(kSignature, method, (void *)nullptr);
}

uint32_t legacy_signature_get_param_count(MonoMethodSignature *signature) {
  return at<uint16_t>(signature, kSignatureParamCount);
}

gpointer legacy_aot_get_method(MonoDomain *domain, MonoMethod *method) {
  if (!call<int>(kClassInit, at<MonoClass *>(method, kMethodClass)))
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
  return global<MonoDomain *>(kRootDomain);
}

void *legacy_image_get_table_info(MonoImage *image, int table) {
  return table >= 0 && table < kTableCount
             ? &at<char>(image, kImageTables + table * kTableSize)
             : nullptr;
}

int legacy_table_info_get_rows(const void *table) {
  return at<uint32_t>(table, kTableRows) & 0xffffff;
}

bool find_legacy_runtime() {
  const uintptr_t found =
      reinterpret_cast<uintptr_t>(&mono_object_get_class) - kObjectClass;

  if (found & 0x3fff)
    return false;

  for (const auto &function : kFunctions) {
    const auto *code =
        reinterpret_cast<const uint8_t *>(found) + function.offset;
    uint64_t hash = 0xcbf29ce484222325ULL;

    for (size_t i = 0; i < kCheckedBytes; ++i)
      hash = (hash ^ code[i]) * 0x100000001b3ULL;

    if (hash != function.hash) {
      hen_log(ERROR, "[Mono] Unexpected code at runtime offset %#lx",
              (unsigned long)function.offset);
      return false;
    }
  }

  base = found;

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

  if (missing != total || !find_legacy_runtime()) {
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
  hen_log(INFO, "[Mono] Using the 4.73/4.74 runtime at %#lx",
          (unsigned long)base);

  return true;
}

#endif
