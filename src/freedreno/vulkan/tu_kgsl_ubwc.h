// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <string.h>

namespace tu_ubwc {

enum class result { pending, unknown, off, on };
constexpr unsigned max_tries = 32;

inline bool
should_probe(uint32_t chip, const char *features)
{
   // A32 and the Quest 3 have separate defaults despite the similar GPU name.
   return chip == 0x43050a01 &&
          !(features && strstr(features, "enable_tp_ubwc_flag_hint="));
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
