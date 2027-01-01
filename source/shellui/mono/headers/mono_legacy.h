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

#pragma once

#ifdef __ORBIS__

// Not exported by libMonoVirtualMachine.sprx on 4.73 and 4.74.
#define MONO_OPTIONAL_FUNCTIONS(X)                                             \
  X(aot_get_method)                                                            \
  X(array_new)                                                                 \
  X(class_from_mono_type)                                                      \
  X(class_get)                                                                 \
  X(class_get_field_from_name)                                                 \
  X(class_get_methods)                                                         \
  X(class_get_name)                                                            \
  X(class_get_namespace)                                                       \
  X(class_get_parent)                                                          \
  X(class_get_property_from_name)                                              \
  X(class_is_valuetype)                                                        \
  X(class_value_size)                                                          \
  X(class_vtable)                                                              \
  X(field_get_value)                                                           \
  X(field_get_value_object)                                                    \
  X(field_set_value)                                                           \
  X(field_static_get_value)                                                    \
  X(gc_wbarrier_set_arrayref)                                                  \
  X(gchandle_free)                                                             \
  X(gchandle_get_target)                                                       \
  X(gchandle_new)                                                              \
  X(gchandle_new_weakref)                                                      \
  X(get_byte_class)                                                            \
  X(get_corlib)                                                                \
  X(get_root_domain)                                                           \
  X(image_get_table_info)                                                      \
  X(method_desc_free)                                                          \
  X(method_desc_new)                                                           \
  X(method_desc_search_in_class)                                               \
  X(method_get_flags)                                                          \
  X(method_get_name)                                                           \
  X(method_signature)                                                          \
  X(object_new)                                                                \
  X(object_unbox)                                                              \
  X(property_get_get_method)                                                   \
  X(property_get_set_method)                                                   \
  X(signature_get_param_count)                                                 \
  X(table_info_get_rows)                                                       \
  X(type_get_object)

#define X(name)                                                                \
  extern "C" __typeof__(mono_##name) mono_##name __attribute__((weak));        \
  extern __typeof__(mono_##name) *mono_call_##name;
MONO_OPTIONAL_FUNCTIONS(X)
#undef X

extern "C" __typeof__(mono_class_get_fields) mono_class_get_fields
    __attribute__((weak));
extern "C" void mono_gc_wbarrier_generic_store(void *slot, MonoObject *value)
    __attribute__((weak));

bool mono_runtime_ready();
bool mono_runtime_is_legacy();

#ifndef MONO_LEGACY_SOURCE
#define mono_aot_get_method mono_call_aot_get_method
#define mono_array_new mono_call_array_new
#define mono_class_from_mono_type mono_call_class_from_mono_type
#define mono_class_get mono_call_class_get
#define mono_class_get_field_from_name mono_call_class_get_field_from_name
#define mono_class_get_methods mono_call_class_get_methods
#define mono_class_get_name mono_call_class_get_name
#define mono_class_get_namespace mono_call_class_get_namespace
#define mono_class_get_parent mono_call_class_get_parent
#define mono_class_get_property_from_name mono_call_class_get_property_from_name
#define mono_class_is_valuetype mono_call_class_is_valuetype
#define mono_class_value_size mono_call_class_value_size
#define mono_class_vtable mono_call_class_vtable
#define mono_field_get_value mono_call_field_get_value
#define mono_field_get_value_object mono_call_field_get_value_object
#define mono_field_set_value mono_call_field_set_value
#define mono_field_static_get_value mono_call_field_static_get_value
#define mono_gc_wbarrier_set_arrayref mono_call_gc_wbarrier_set_arrayref
#define mono_gchandle_free mono_call_gchandle_free
#define mono_gchandle_get_target mono_call_gchandle_get_target
#define mono_gchandle_new mono_call_gchandle_new
#define mono_gchandle_new_weakref mono_call_gchandle_new_weakref
#define mono_get_byte_class mono_call_get_byte_class
#define mono_get_corlib mono_call_get_corlib
#define mono_get_root_domain mono_call_get_root_domain
#define mono_image_get_table_info mono_call_image_get_table_info
#define mono_method_desc_free mono_call_method_desc_free
#define mono_method_desc_new mono_call_method_desc_new
#define mono_method_desc_search_in_class mono_call_method_desc_search_in_class
#define mono_method_get_flags mono_call_method_get_flags
#define mono_method_get_name mono_call_method_get_name
#define mono_method_signature mono_call_method_signature
#define mono_object_new mono_call_object_new
#define mono_object_unbox mono_call_object_unbox
#define mono_property_get_get_method mono_call_property_get_get_method
#define mono_property_get_set_method mono_call_property_get_set_method
#define mono_signature_get_param_count mono_call_signature_get_param_count
#define mono_table_info_get_rows mono_call_table_info_get_rows
#define mono_type_get_object mono_call_type_get_object

#define X(name)                                                                \
  static_assert(__is_pointer(decltype(mono_##name)),                           \
                #name " is not redirected");
MONO_OPTIONAL_FUNCTIONS(X)
#undef X
#endif

#endif
