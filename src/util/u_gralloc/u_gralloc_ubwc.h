/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

static inline bool
qcom_handle_ubwc(const int *ints, int count, int byte_stride, int pixel_stride)
{
   const int gmsm = ('g' << 24) | ('m' << 16) | ('s' << 8) | 'm';
   const int ubwc_aligned = 0x08000000;
   if (count < 2)
      return false;
   if (ints[0] == gmsm || count == 2)
      return ints[1] & ubwc_aligned;

   /* The Galaxy A36 starts with flags, byte stride and pixel stride.
    * Match both strides before treating the first word as flags.
    */
   if (ints[1] == byte_stride && ints[2] == pixel_stride)
      return ints[0] & ubwc_aligned;

   /* Other untagged handles put flags second or, on the Duo, third. */
   return (ints[1] | ints[2]) & ubwc_aligned;
}
