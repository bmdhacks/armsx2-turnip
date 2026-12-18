// SPDX-License-Identifier: MIT

#include "tu_kgsl_ubwc.h"

#include <stdio.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "failed: %s\n", #cond); return 1; } } while (0)

int
main()
{
   using namespace tu_ubwc;
   CHECK(should_probe(0x43050a01, nullptr));
   CHECK(should_probe(0x43050a01, "has_fs_tex_prefetch=0"));
   CHECK(!should_probe(0x43050a00, nullptr)); // A32
   CHECK(!should_probe(0x43050b00, nullptr)); // Quest 3
   CHECK(!should_probe(0x43050a01, "enable_tp_ubwc_flag_hint=0"));
   CHECK(!should_probe(0x43050a01, "foo=0:enable_tp_ubwc_flag_hint=1:bar=1"));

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
