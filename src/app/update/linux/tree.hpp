#pragma once

// The updater's on-disk helpers on Linux and Android (stage.cpp). The stage and the replaced install are directories on
// Linux, where Windows has one executable file each, so what Windows removes with file_remove is a tree here. Android's
// stage is one file, but its cache directory may hold anything at that name.
namespace maicord {

// Removes the file at `path`, or the directory and everything below it; a link is removed, never followed. True when
// nothing is left at `path` (a missing path included). Directories nest no deeper than a stage does (the install
// directory's children, two levels): anything deeper fails.
bool update_tree_remove(const wchar_t* path) noexcept;

}
