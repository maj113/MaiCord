#include "maicord/app/account/login/acceptance_record.hpp"
#include "maicord/app/chat/composer/message_attachment_drafts.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/os/file.hpp"
#include "maicord/os/path.hpp"
#include "../support/test_check.hpp"

// The files seam's path policy (maicord/os/path.hpp) and the shared code that asks it: what is an absolute path on this
// system, where the last component starts, and that the update acceptance record and the attachment name take a path
// of the system they run on.
// The same source runs on Windows (drive and UNC paths) and Linux (rooted paths).

namespace maicord {
namespace {

u32 length_of(const wchar_t* text) noexcept { return wide_length(text, 1024); }

ConstSlice<wchar_t> view(const wchar_t* text) noexcept { return {text, length_of(text)}; }

PathRoot root_of(const wchar_t* text, u32 rules = 0) noexcept { return path_root(view(text), rules); }

void test_policy() noexcept {
    check(root_of(L"") == PathRoot::none && root_of(L"relative\\file") == PathRoot::none &&
              root_of(L"relative/file") == PathRoot::none && path_root({}, 0) == PathRoot::none,
          "a relative or empty path has no root");
#if defined(_WIN32)
    check(root_of(L"C:\\dir") == PathRoot::drive && root_of(L"c:\\") == PathRoot::drive &&
              root_of(L"Z:\\a\\b.txt") == PathRoot::drive,
          "a drive path is rooted");
    check(root_of(L"C:/dir") == PathRoot::none && root_of(L"C:/dir", kPathRootSlash) == PathRoot::drive &&
              root_of(L"C:\\dir", kPathRootSlash) == PathRoot::drive,
          "a forward slash after the drive is a root only when the caller allows it");
    check(root_of(L"1:\\dir") == PathRoot::none && root_of(L"C:dir") == PathRoot::none && root_of(L"C:") == PathRoot::none,
          "a drive path needs a letter and a separator");
    check(root_of(L"\\\\server\\share\\f") == PathRoot::none &&
              root_of(L"\\\\server\\share\\f", kPathRootUnc) == PathRoot::unc &&
              root_of(L"\\\\a\\b", kPathRootUnc) == PathRoot::unc && root_of(L"\\\\a\\", kPathRootUnc) == PathRoot::none,
          "a UNC path is rooted when the caller allows it and is long enough");
    check(root_of(L"\\\\?\\C:\\dir", kPathRootUnc) == PathRoot::none &&
              root_of(L"\\\\.\\COM1\\x", kPathRootUnc) == PathRoot::none,
          "a device path is never a root");
    check(root_of(L"/rooted") == PathRoot::none, "a slash-rooted path is not absolute on Windows");
    check(path_separator(L'\\') && !path_separator(L'/') && path_leaf_start(view(L"C:\\dir\\file.txt")) == 7 &&
              path_leaf_start(view(L"C:\\dir/file.txt")) == 3 && path_leaf_start(view(L"file.txt")) == 0 &&
              path_leaf_start(view(L"C:\\dir\\")) == 7,
          "the last component starts after the final backslash");
    check(path_plain(view(L"C:\\a?b")) && !path_plain(view(L"C:\\a\nb")),
          "only control characters make a Windows path not plain here (callers add the reserved ones)");
#else
    check(root_of(L"/") == PathRoot::rooted && root_of(L"/home/user/file") == PathRoot::rooted &&
              root_of(L"/home/user/file", kPathRootSlash | kPathRootUnc) == PathRoot::rooted,
          "a path starting with a slash is rooted");
    check(root_of(L"C:\\dir") == PathRoot::none && root_of(L"C:/dir", kPathRootSlash) == PathRoot::none &&
              root_of(L"\\\\server\\share\\f", kPathRootUnc) == PathRoot::none && root_of(L"\\rooted") == PathRoot::none,
          "a drive, UNC or backslash-rooted path is never absolute on Linux");
    check(path_separator(L'/') && path_separator(L'\\') && !path_separator(L'a') &&
              path_leaf_start(view(L"/dir/file.txt")) == 5 && path_leaf_start(view(L"/dir\\file.txt")) == 5 &&
              path_leaf_start(view(L"file.txt")) == 0 && path_leaf_start(view(L"/dir/")) == 5,
          "the last component starts after the final separator, either kind");
    check(path_plain(view(L"/a?b:c*d\"e")) && !path_plain(view(L"/a\nb")) && !path_plain(view(L"/a\\b")),
          "wildcards and colons are plain Linux names; controls and backslashes are not");
#endif
    wchar_t embedded[]{L'/', L'a', 0, L'b'};
#if defined(_WIN32)
    embedded[0] = L'C';
#endif
    check(!path_plain({embedded, 4}), "a NUL inside a path is not plain");
}

// A path of this system with one directory and a file in it, built the way the system names them.
struct Samples {
    wchar_t absolute[64];
    wchar_t mixed[64];
    wchar_t drive_like[64];
    wchar_t relative[32];
};

void set(wchar_t* output, const wchar_t* text) noexcept {
    copy_bytes(output, text, (length_of(text) + 1) * sizeof(wchar_t));
}

void build_samples(Samples* samples) noexcept {
#if defined(_WIN32)
    set(samples->absolute, L"C:\\Users\\mai\\photo.png");
    set(samples->mixed, L"D:\\a\\b\\report.txt");
    set(samples->drive_like, L"/home/mai/photo.png");
#else
    set(samples->absolute, L"/home/mai/photo.png");
    set(samples->mixed, L"/a\\b/report.txt");
    set(samples->drive_like, L"C:\\Users\\mai\\photo.png");
#endif
    set(samples->relative, L"dir\\photo.png");
}

bool name_is(const wchar_t* path, const char* expected) noexcept {
    MessageAttachmentFile file{};
    file.path = view(path);
    char name[64]{};
    const u32 bytes = message_attachment_file_name(file, {name, sizeof(name)});
    return bytes == c_string_length(expected) && bytes_equal(name, expected, bytes);
}

void test_attachment_names(const Samples& samples) noexcept {
    check(name_is(samples.absolute, "photo.png"), "an attachment from an absolute path is named after its last component");
    check(name_is(samples.mixed, "report.txt"), "an attachment name follows the last separator");
    check(name_is(samples.relative, "photo.png"), "an attachment from a relative path keeps its last component");
}

void test_acceptance(const Samples& samples, const wchar_t* data_file) noexcept {
    check(acceptance_record_path_valid(view(data_file)), "the acceptance record accepts a path under the profile");
    check(acceptance_record_path_valid(view(samples.absolute)), "the acceptance record accepts an absolute path of this system");
    check(!acceptance_record_path_valid(view(samples.drive_like)),
          "the acceptance record refuses the other system's absolute spelling");
    check(!acceptance_record_path_valid(view(samples.relative)) && !acceptance_record_path_valid(view(L"")),
          "the acceptance record refuses a relative path");
    wchar_t control[64];
    set(control, samples.absolute);
    control[length_of(control) - 3] = 7;
    check(!acceptance_record_path_valid(view(control)), "the acceptance record refuses a control character");
#if defined(_WIN32)
    // Windows reserves CON, PRN, AUX, NUL and COM or LPT with 0-9 or a superscript 1-3, with any extension.
    check(!acceptance_record_path_valid(view(L"C:\\Users\\nul\\a.bin")) &&
              !acceptance_record_path_valid(view(L"C:\\Users\\COM0.bin")) &&
              !acceptance_record_path_valid(view(L"C:\\Users\\com\u00b9.bin")) &&
              !acceptance_record_path_valid(view(L"C:\\Users\\Lpt\u00b3")) &&
              acceptance_record_path_valid(view(L"C:\\Users\\com10.bin")) &&
              acceptance_record_path_valid(view(L"C:\\Users\\lpt\u2074.bin")),
          "the acceptance record refuses a reserved device name, superscript digits included");
#endif
}

void join(wchar_t* output, const wchar_t* base, const wchar_t* leaf) noexcept {
    u32 length = length_of(base);
    copy_bytes(output, base, (length + 1) * sizeof(wchar_t));
    output[length++] = kPathSeparator;
    output[length] = 0;
    wide_append(output, 1024, &length, leaf);
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_path_policy_entry) {
    using namespace maicord;
    wchar_t directory[1024]{};
    const DataPathResult root = data_path(directory, 1024, L"path-policy-test", true);
    if (!root.ok() || !directory_ensure(directory)) {
        test_write_line("data path");
        test_process_exit(1);
    }
    test_policy();
    Samples samples{};
    build_samples(&samples);
    test_attachment_names(samples);
    wchar_t record[1024];
    join(record, directory, L"floor.record");
    test_acceptance(samples, record);
    dir_remove(directory);
    test_exit(g_failures, "path_policy");
}
