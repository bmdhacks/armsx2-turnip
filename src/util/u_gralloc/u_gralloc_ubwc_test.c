/* SPDX-License-Identifier: MIT */
#include "u_gralloc_ubwc.h"

#include <assert.h>

int
main(void)
{
   const int magic[] = {0x676d736d, 0x08000000};
   const int magic_linear[] = {0x676d736d, 0x200, 0x08000000};
   const int second[] = {0, 0x08000000};
   const int duo[] = {0, 1, 0x0a000000, 0x1e00};
   const int duo_linear[] = {0, 1, 0x200, 0x1e00};
   const int a36[] = {0x0a000000, 0x1100, 0x440, 0x930};
   const int a36_linear[] = {0x200, 0x1100, 0x440, 0x940};

   assert(qcom_handle_ubwc(magic, 2, 7680, 1920));
   assert(!qcom_handle_ubwc(magic_linear, 3, 7680, 1920));
   assert(qcom_handle_ubwc(second, 2, 7680, 1920));
   assert(qcom_handle_ubwc(duo, 4, 7680, 1920));
   assert(!qcom_handle_ubwc(duo_linear, 4, 7680, 1920));
   assert(!qcom_handle_ubwc(duo, 2, 7680, 1920));
   assert(!qcom_handle_ubwc(a36, 1, 4352, 1088));
   assert(!qcom_handle_ubwc(a36, 2, 4352, 1088));
   assert(!qcom_handle_ubwc(a36, 4, 4320, 1088));
   assert(!qcom_handle_ubwc(a36, 4, 4352, 1080));
   assert(!qcom_handle_ubwc(a36_linear, 4, 4352, 1088));
   assert(qcom_handle_ubwc(a36, 4, 4352, 1088));
   return 0;
}
