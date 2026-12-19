// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <string.h>

namespace tu_ubwc {

enum class result { pending, unknown, off, on };
constexpr unsigned max_tries = 32;

template <typename Info>
inline bool
should_probe(const Info &info, uint32_t hint_reg, const char *features)
{
   if (info.chip != 7 || (features && strstr(features, "enable_tp_ubwc_flag_hint=")))
      return false;

   // Only probe where the command buffer writes the hint from magic_raw.
   for (const auto &entry : info.magic_raw) {
      if (!entry.reg)
         break;
      if (entry.reg == hint_reg)
         return true;
   }
   return false;
}

struct samples {
   unsigned tries = 0;
   uint32_t first = 0;

   result add(uint32_t word)
   {
      // Both zero and 0xc0700 occur after idle. Testing just bit 18 would
      // mistake the latter for an instruction to enable the hint.
      tries++;
      if (word != 0 && word != 0xc0700) {
         if (word != 0x700 && word != 0x40700)
            return result::unknown;
         if (first && first != word)
            return result::unknown;
         if (first)
            return word == 0x40700 ? result::on : result::off;
         first = word;
      }
      return tries < max_tries ? result::pending : result::unknown;
   }
};

bool select_hint(int fd, bool fallback);

} // namespace tu_ubwc
