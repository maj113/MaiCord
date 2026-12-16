#pragma once

/* <limits.h> for -nostdinc builds, as the compiler declares it; see maicord/sys/sdk.hpp. */

#define INT_MAX __INT_MAX__
#define UINT_MAX (__INT_MAX__ *2U +1U)
