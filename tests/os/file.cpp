#include "maicord/core/data_path.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_error.hpp"
#include "maicord/core/win32_process.hpp"
#include "maicord/os/file.hpp"
#include "../support/test_check.hpp"

// Files and mappings (maicord/os/file.hpp): open modes and sharing, reads, writes and sizes, atomic replace, mapped
// views and delete on close. The same expectations hold on Windows (the Win32 calls) and Linux (system calls).

namespace maicord {
namespace {

// The scratch directory and the names made under it, written with Windows separators on both systems.
struct Scratch {
    wchar_t directory[512];
    u32 length;
};
Scratch g_scratch;

// <scratch>\<name> in `path`.
void file_path(const wchar_t* name, wchar_t (&path)[512]) noexcept {
    u32 length = g_scratch.length;
    copy_bytes(path, g_scratch.directory, length * static_cast<u32>(sizeof(wchar_t)));
    path[length] = 0;
    wide_append(path, 512, &length, L"\\");
    wide_append(path, 512, &length, name);
}

constexpr FileOpen kReadShared{FileAccess::read, FileCreate::existing, kFileShareRead, 0};
constexpr FileOpen kCreateNew{FileAccess::write, FileCreate::create_new, 0, 0};

bool write_text(const wchar_t* name, const char* text) noexcept {
    wchar_t path[512];
    file_path(name, path);
    const FileHandle file = file_open(path, {FileAccess::write, FileCreate::create_always, 0, 0});
    if (file == INVALID_HANDLE_VALUE) return false;
    u32 written = 0;
    const u32 bytes = c_string_length(text);
    const bool ok = file_write(file, text, bytes, &written) && written == bytes;
    file_close(file);
    return ok;
}

// The whole content of the file into `output` (capacity 64); the byte count, or ~0u when it cannot be read.
u32 read_text(const wchar_t* name, char (&output)[64]) noexcept {
    wchar_t path[512];
    file_path(name, path);
    const FileHandle file = file_open(path, kReadShared);
    if (file == INVALID_HANDLE_VALUE) return ~0u;
    u32 count = 0;
    const bool ok = file_read(file, output, sizeof(output), &count);
    file_close(file);
    return ok ? count : ~0u;
}

bool content_is(const wchar_t* name, const char* expected) noexcept {
    char text[64];
    const u32 count = read_text(name, text);
    return count == c_string_length(expected) && bytes_equal(text, expected, count);
}

bool exists(const wchar_t* name) noexcept {
    wchar_t path[512];
    file_path(name, path);
    FileStat stat{};
    return file_path_stat(path, &stat);
}

bool remove_file(const wchar_t* name) noexcept {
    wchar_t path[512];
    file_path(name, path);
    return file_remove(path);
}

// Empties the scratch directory of what an earlier run left.
void clear_scratch() noexcept {
    DirIter iterator{};
    if (!dir_open(&iterator, g_scratch.directory)) return;
    DirEntry entry;
    while (dir_next(&iterator, &entry)) {
        wchar_t path[512];
        file_path(entry.name, path);
        if (entry.kind == FileKind::directory) {
            dir_remove(path);
        } else {
            file_remove(path);
        }
    }
    dir_close(&iterator);
}

void test_open_modes() noexcept {
    wchar_t path[512];
    file_path(L"modes.bin", path);
    const FileHandle created = file_open(path, kCreateNew);
    check(created != INVALID_HANDLE_VALUE && created != nullptr, "create_new creates");
    u32 count = 0;
    check(file_write(created, "hello", 5, &count) && count == 5, "write");
    file_close(created);
    check(file_open(path, kCreateNew) == INVALID_HANDLE_VALUE && thread_last_error() == ERROR_FILE_EXISTS,
          "create_new refuses an existing file with ERROR_FILE_EXISTS");

    wchar_t missing[512];
    file_path(L"missing.bin", missing);
    check(file_open(missing, kReadShared) == INVALID_HANDLE_VALUE && thread_last_error() == ERROR_FILE_NOT_FOUND,
          "existing refuses a missing file with ERROR_FILE_NOT_FOUND");

    const FileHandle kept = file_open(path, {FileAccess::write, FileCreate::open_always, 0, 0});
    check(kept != INVALID_HANDLE_VALUE, "open_always opens an existing file");
    file_close(kept);
    check(content_is(L"modes.bin", "hello"), "open_always keeps the content");
    const FileHandle truncated = file_open(path, {FileAccess::write, FileCreate::create_always, 0, 0});
    check(truncated != INVALID_HANDLE_VALUE, "create_always opens an existing file");
    file_close(truncated);
    check(content_is(L"modes.bin", ""), "create_always truncates");
    const FileHandle made = file_open(missing, {FileAccess::write, FileCreate::open_always, 0, 0});
    check(made != INVALID_HANDLE_VALUE && exists(L"missing.bin"), "open_always creates a missing file");
    file_close(made);
    check(remove_file(L"missing.bin") && !exists(L"missing.bin"), "remove");
    check(!remove_file(L"missing.bin") && thread_last_error() == ERROR_FILE_NOT_FOUND,
          "removing a missing file fails with ERROR_FILE_NOT_FOUND");
}

void test_read_write_seek() noexcept {
    wchar_t path[512];
    file_path(L"rw.bin", path);
    const FileHandle file = file_open(path, {FileAccess::read_write, FileCreate::create_always, 0, 0});
    check(file != INVALID_HANDLE_VALUE, "open read_write");
    u32 count = 0;
    check(file_write(file, "0123456789", 10, &count) && count == 10, "write 10");
    check(file_seek(file, 2), "seek");
    char text[16]{};
    check(file_read(file, text, 4, &count) && count == 4 && bytes_equal(text, "2345", 4), "read from the position");
    check(file_seek(file, 7), "seek again");
    check(file_read(file, text, 16, &count) && count == 3 && bytes_equal(text, "789", 3), "read stops at the end");
    check(file_read(file, text, 16, &count) && count == 0, "read at the end returns nothing");
    check(file_read_at(file, 1, text, 3, &count) && count == 3 && bytes_equal(text, "123", 3), "read_at");
    check(file_read_at(file, 100, text, 3, &count) && count == 0, "read_at past the end");
    u64 bytes = 0;
    check(file_size(file, &bytes) && bytes == 10, "size");
    check(file_flush(file), "flush");
    file_close(file);
    file_close(nullptr);
    file_close(INVALID_HANDLE_VALUE);
}

void test_sharing() noexcept {
    wchar_t path[512];
    file_path(L"share.bin", path);
    write_text(L"share.bin", "data");
    const FileHandle first = file_open(path, kReadShared);
    const FileHandle second = file_open(path, kReadShared);
    check(first != INVALID_HANDLE_VALUE && second != INVALID_HANDLE_VALUE, "two readers share");
    check(file_open(path, {FileAccess::write, FileCreate::existing, kFileShareRead, 0}) == INVALID_HANDLE_VALUE &&
              thread_last_error() == ERROR_SHARING_VIOLATION,
          "a writer is refused while readers deny writing");
    check(file_open(path, {FileAccess::write, FileCreate::create_always, kFileShareRead, 0}) == INVALID_HANDLE_VALUE,
          "create_always is refused too");
    file_close(first);
    file_close(second);
    check(content_is(L"share.bin", "data"), "a refused create_always leaves the data");

    const FileHandle exclusive = file_open(path, {FileAccess::write, FileCreate::existing, 0, 0});
    check(exclusive != INVALID_HANDLE_VALUE, "an exclusive writer opens");
    check(file_open(path, kReadShared) == INVALID_HANDLE_VALUE && thread_last_error() == ERROR_SHARING_VIOLATION,
          "a reader is refused while a writer is exclusive");
    file_close(exclusive);
    const FileHandle again = file_open(path, kReadShared);
    check(again != INVALID_HANDLE_VALUE, "the file opens again after the writer closed");
    file_close(again);
}

void test_replace() noexcept {
    wchar_t temporary[512];
    wchar_t target[512];
    file_path(L"replace.tmp", temporary);
    file_path(L"replace.bin", target);
    write_text(L"replace.bin", "old");
    write_text(L"replace.tmp", "new one");
    check(file_replace(temporary, target, false) && content_is(L"replace.bin", "new one") && !exists(L"replace.tmp"),
          "replace overwrites");
    write_text(L"replace.tmp", "durable");
    check(file_replace(temporary, target, true) && content_is(L"replace.bin", "durable") && !exists(L"replace.tmp"),
          "a durable replace overwrites");
    write_text(L"replace.tmp", "fresh");
    check(!file_rename_noreplace(temporary, target) && thread_last_error() == ERROR_ALREADY_EXISTS &&
              content_is(L"replace.bin", "durable") && exists(L"replace.tmp"),
          "rename_noreplace refuses an existing target");
    remove_file(L"replace.bin");
    check(file_rename_noreplace(temporary, target) && content_is(L"replace.bin", "fresh") &&
              !exists(L"replace.tmp"),
          "rename_noreplace moves to a free name");
    check(!file_replace(temporary, target, false), "replace of a missing source fails");
}

void test_mapping() noexcept {
    wchar_t path[512];
    file_path(L"map.bin", path);
    write_text(L"map.bin", "mapped file content");
    FileMap view{};
    {
        const FileHandle file = file_open(path, kReadShared);
        check(file_map(file, false, 0, &view) && view.bytes == 19 && bytes_equal(view.data, "mapped file content", 19),
              "map the whole file");
        FileMap prefix{};
        check(file_map(file, false, 6, &prefix) && prefix.bytes == 6 && bytes_equal(prefix.data, "mapped", 6),
              "map a prefix");
        file_unmap(&prefix);
        check(prefix.data == nullptr && prefix.bytes == 0, "unmap clears the view");
        FileMap too_long{};
        check(!file_map(file, false, 100, &too_long), "a read-only view cannot extend the file");
        file_close(file);
    }
    check(bytes_equal(view.data, "mapped file content", 19), "the view outlives the handle");
    file_unmap(&view);

    wchar_t empty[512];
    file_path(L"map-empty.bin", empty);
    const FileHandle empty_file = file_open(empty, {FileAccess::read_write, FileCreate::create_always, 0, 0});
    FileMap none{};
    check(!file_map(empty_file, false, 0, &none), "an empty file cannot be mapped");
    FileMap writable{};
    check(file_map(empty_file, true, 16, &writable) && writable.bytes == 16, "a writable view extends the file");
    u64 bytes = 0;
    check(file_size(empty_file, &bytes) && bytes == 16, "the file has the extended size");
    auto* data = static_cast<u8*>(writable.data);
    check(test_filled(data, 16, 0), "the extension is zero");
    copy_bytes(data, "marker", 6);
    file_unmap(&writable);
    file_close(empty_file);
    char text[64];
    check(read_text(L"map-empty.bin", text) == 16 && bytes_equal(text, "marker", 6) &&
              test_filled(reinterpret_cast<const u8*>(text) + 6, 10, 0),
          "writes through a view reach the file");
    remove_file(L"map-empty.bin");
    remove_file(L"map.bin");
}

void test_delete_on_close() noexcept {
    wchar_t path[512];
    file_path(L"temporary.bin", path);
    const FileHandle file = file_open(path, {FileAccess::read_write, FileCreate::create_new, kFileShareRead,
                                             kFileDeletable});
    check(file != INVALID_HANDLE_VALUE, "open a deletable file");
    u32 count = 0;
    check(file_write(file, "scratch", 7, &count), "write");
    check(file_mark_delete_on_close(file), "mark for deletion");
    char text[16]{};
    check(file_read_at(file, 0, text, 7, &count) && count == 7 && bytes_equal(text, "scratch", 7),
          "the open handle still reads");
    file_close(file);
    check(!exists(L"temporary.bin"), "the file is gone after the close");
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_os_file_entry) {
    using namespace maicord;
    const DataPathResult root = data_path(g_scratch.directory, 512, L"file-seam-test", true);
    if (!root.ok()) {
        test_write_line("data path");
        test_process_exit(1);
    }
    g_scratch.length = root.length;
    if (!dir_create(g_scratch.directory) && thread_last_error() != ERROR_ALREADY_EXISTS) {
        test_write_line("scratch directory");
        test_process_exit(1);
    }
    clear_scratch();
    test_open_modes();
    test_read_write_seek();
    test_sharing();
    test_replace();
    test_mapping();
    test_delete_on_close();
    clear_scratch();
    test_exit(g_failures, "os_file");
}
