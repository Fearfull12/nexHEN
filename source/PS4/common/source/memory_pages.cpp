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

#include <elf.h>
#include <string.h>

#include <vector>

#include <ps4/kernel.h>

#include "sdk_defs.h"
#include "shellui.h"

namespace {
constexpr uint32_t kGamePages = 0x1800, kSharedPages = 0x2000;
constexpr size_t kHeaderLimit = 16;

template <typename T> bool kernel_read(uintptr_t address, T &value) {
  return !kernel_copyout(address, &value, sizeof(value));
}

uintptr_t kernel_symbol(const char *name) {
  const uintptr_t base = KERNEL_ADDRESS_IMAGE_BASE;
  Elf64_Ehdr header;

  if (!kernel_read(base, header) || memcmp(header.e_ident, ELFMAG, SELFMAG) ||
      header.e_phnum > kHeaderLimit)
    return 0;

  Elf64_Phdr programs[kHeaderLimit];

  if (kernel_copyout(base + header.e_phoff, programs,
                     header.e_phnum * sizeof(Elf64_Phdr)))
    return 0;

  uintptr_t linked = 0, dynamic = 0;
  size_t entries = 0;

  for (size_t i = 0; i < header.e_phnum; ++i)
    if (programs[i].p_type == PT_LOAD && !programs[i].p_offset) {
      linked = programs[i].p_vaddr;
    } else if (programs[i].p_type == PT_DYNAMIC) {
      dynamic = programs[i].p_vaddr;
      entries = programs[i].p_filesz / sizeof(Elf64_Dyn);
    }

  if (!linked || !dynamic)
    return 0;

  const uintptr_t slide = base - linked;
  uintptr_t hash = 0, strings = 0, symbols = 0;

  for (size_t i = 0; i < entries; ++i) {
    Elf64_Dyn entry;

    if (!kernel_read(dynamic + slide + i * sizeof(entry), entry) ||
        entry.d_tag == DT_NULL)
      break;

    if (entry.d_tag == DT_HASH)
      hash = entry.d_un.d_ptr + slide;
    else if (entry.d_tag == DT_STRTAB)
      strings = entry.d_un.d_ptr + slide;
    else if (entry.d_tag == DT_SYMTAB)
      symbols = entry.d_un.d_ptr + slide;
  }

  uint32_t counts[2];

  if (!hash || !strings || !symbols || !kernel_read(hash, counts) || !counts[0])
    return 0;

  uint32_t key = 0;

  for (const char *c = name; *c; ++c) {
    key = (key << 4) + (uint8_t)*c;
    key ^= (key & 0xf0000000) >> 24;
    key &= 0x0fffffff;
  }

  const uintptr_t buckets = hash + sizeof(counts);
  const uintptr_t chains = buckets + counts[0] * sizeof(uint32_t);
  std::vector<char> found(strlen(name) + 1);
  uint32_t index = 0;

  if (!kernel_read(buckets + key % counts[0] * sizeof(index), index))
    return 0;

  for (uint32_t step = 0; index && index < counts[1] && step < counts[1];
       ++step) {
    Elf64_Sym symbol;

    if (!kernel_read(symbols + index * sizeof(symbol), symbol) ||
        kernel_copyout(strings + symbol.st_name, found.data(), found.size()))
      return 0;

    if (!memcmp(found.data(), name, found.size()))
      return symbol.st_value + slide;

    if (!kernel_read(chains + index * sizeof(index), index))
      return 0;
  }

  return 0;
}
}

void read_memory_pages(uint32_t pages[2]) {
  if (sceKernelGetPageTableStats || get_page_table_stats)
    return;

  static const uintptr_t available = kernel_symbol("available_page_count");
  static const uintptr_t in_use =
      available ? 0 : kernel_symbol("pmap_in_use_page_table_count");
  uint32_t used = 0, free[2] = {};

  if (available && kernel_read(available, free) && free[1] <= kGamePages) {
    pages[0] = kGamePages;
    pages[1] = free[1];
  } else if (in_use && kernel_read(in_use, used) && used <= kSharedPages) {
    pages[0] = kSharedPages;
    pages[1] = kSharedPages - used;
  }
}
