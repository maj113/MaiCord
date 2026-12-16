#pragma once

// MaiCord compiles with -nostdinc, without any SDK or compiler header: the
// headers in maicord/sys (C library names in sys/libc) and core/win32_*.hpp
// declare the Windows SDK and compiler symbols it uses, exactly as those
// headers declare them, so the generated code is the same.

// A COM vtable slot MaiCord never calls, where the SDK's method of that name
// sits.
#define MAICORD_COM_UNUSED(name) virtual void __stdcall unused_##name() = 0
