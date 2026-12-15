#pragma once

// User-visible text that names the operating system, one wording per system: MAICORD_OS_TEXT("Windows ...", "Your
// desktop ...") is the first literal in the Windows build and the second in the Linux and Android builds, as a
// Utf8View, and the other literal is not compiled in. Windows keeps its words exactly; Linux says "your desktop" or
// "the system" where Windows names itself, and keeps the sentence as short. Log values that name the system or its
// backend ("system=windows", "backend=gles") use it too; `.data` is the literal, terminated. Where the Linux words are
// wrong on a phone, MAICORD_OS_TEXT3("Windows ...", "Your desktop ...", "Android ...") gives Android a third text
// (tools/check_linux_ui_text.py --android finds a desktop or Linux word in the Android image).
#if defined(_WIN32)
#define MAICORD_OS_TEXT(windows_text, other_text) ::maicord::utf8_literal(windows_text)
#define MAICORD_OS_TEXT3(windows_text, linux_text, android_text) ::maicord::utf8_literal(windows_text)
#elif defined(__ANDROID__)
#define MAICORD_OS_TEXT(windows_text, other_text) ::maicord::utf8_literal(other_text)
#define MAICORD_OS_TEXT3(windows_text, linux_text, android_text) ::maicord::utf8_literal(android_text)
#else
#define MAICORD_OS_TEXT(windows_text, other_text) ::maicord::utf8_literal(other_text)
#define MAICORD_OS_TEXT3(windows_text, linux_text, android_text) ::maicord::utf8_literal(linux_text)
#endif
