// The result accessors of the native file picker that every system defines the same way: included inside namespace
// maicord by file_picker_shared.inc (Windows and Linux) and android/file_picker.cpp, after their Runtime with its
// filenames, sources, oversize and result.

ConstSlice<wchar_t> native_file_picker_filename(const NativeFilePicker* picker, u32 index) noexcept {
    const auto status = native_file_picker_status(picker);
    return status.ok() && index < status.count ? static_cast<const Runtime*>(picker->runtime)->filenames[index]
                                               : ConstSlice<wchar_t>{};
}

UploadSource native_file_picker_source(const NativeFilePicker* picker, u32 index) noexcept {
    const auto status = native_file_picker_status(picker);
    return status.ok() && index < status.count ? static_cast<const Runtime*>(picker->runtime)->sources[index]
                                               : UploadSource{};
}

ConstSlice<wchar_t> native_file_picker_oversize_name(const NativeFilePicker* picker) noexcept {
    if (!picker->runtime ||
        static_cast<NativeFilePickerPhase>(read_acquire(&picker->phase)) != NativeFilePickerPhase::complete)
        return {};
    const auto& oversize = static_cast<const Runtime*>(picker->runtime)->oversize;
    return {oversize.name, oversize.name_units};
}

NativeFilePickerResult native_file_picker_status(const NativeFilePicker* picker) noexcept {
    if (!picker->runtime) return {};
    const auto phase = static_cast<NativeFilePickerPhase>(read_acquire(&picker->phase));
    return phase == NativeFilePickerPhase::complete
               ? static_cast<const Runtime*>(picker->runtime)->result
               : NativeFilePickerResult{0, 0, NativeFilePickerError::none, phase};
}
