// SPDX-License-Identifier: MIT

#include "tu_kgsl_ubwc.h"

#include <stdio.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "failed: %s\n", #cond); return 1; } } while (0)

int
main()
{
   using namespace tu_ubwc;
   constexpr uint32_t hint_reg = 0xb602;
   struct {
      unsigned chip;
      struct { uint32_t reg, value; } magic_raw[4];
   } info = {7, {{0xb601, 0}, {hint_reg, 0x40700}}};
   CHECK(should_probe(info, hint_reg, nullptr));
   info.magic_raw[1].value = 0x724;
   CHECK(should_probe(info, hint_reg, "has_fs_tex_prefetch=0"));
   CHECK(!should_probe(info, hint_reg, "enable_tp_ubwc_flag_hint=0"));
   CHECK(!should_probe(info, hint_reg, "foo=0:enable_tp_ubwc_flag_hint=1:bar=1"));
   info.chip = 6;
   CHECK(!should_probe(info, hint_reg, nullptr));
   info.chip = 8;
   CHECK(!should_probe(info, hint_reg, nullptr));
   info.chip = 7;
   info.magic_raw[1].reg = 0;
   CHECK(!should_probe(info, hint_reg, nullptr));
   info.magic_raw[2].reg = hint_reg;
   CHECK(!should_probe(info, hint_reg, nullptr));

   samples s;
   CHECK(s.add(0x40700) == result::pending);
   CHECK(s.add(0) == result::pending);
   CHECK(s.add(0x40700) == result::on);
   s = {};
   CHECK(s.add(0xc0700) == result::pending);
   CHECK(s.add(0x700) == result::pending);
   CHECK(s.add(0xc0700) == result::pending);
   CHECK(s.add(0x700) == result::off);
   s = {};
   CHECK(s.add(0x700) == result::pending);
   CHECK(s.add(0x40700) == result::unknown);
   s = {};
   CHECK(s.add(0x40724) == result::unknown); // Turnip's own programming
   s = {};
   CHECK(s.add(0x724) == result::unknown);
   s = {};
   for (unsigned i = 1; i < max_tries; i++)
      CHECK(s.add(0) == result::pending);
   CHECK(s.add(0x40700) == result::unknown);
   s = {};
   CHECK(s.add(0x40700) == result::pending);
   for (unsigned i = 2; i < max_tries; i++)
      CHECK(s.add(0xc0700) == result::pending);
   CHECK(s.add(0x40700) == result::on);
   return 0;
}
