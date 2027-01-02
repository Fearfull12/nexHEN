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

#include <cstddef>
#include <cstdint>

enum MonoFunction : size_t {
  kClassGet,
  kClassFromType,
  kClassInit,
  kSetupMethods,
  kClearLoadError,
  kHandleTarget,
  kHandleNew,
  kHandleFree,
  kSignature,
  kClassVtable,
  kSetValue,
  kFieldObject,
  kObjectNew,
  kArrayNew,
  kAotMethod,
  kTypeFromHandle,
  kScannedCount,
  kSetupProperties = kScannedCount,
  kDescNew,
  kDescMatch,
  kStaticValue,
  kTypeObject,
  kCurrentThread,
  kFunctionCount,
};

struct MonoScan {
  uintptr_t functions[kFunctionCount];
  uintptr_t root_domain;
  bool first_method_layout;
  const char *missing;
};

bool scan_mono_runtime(uintptr_t text, size_t size, uintptr_t get_method,
                       MonoScan &scan);

#endif
