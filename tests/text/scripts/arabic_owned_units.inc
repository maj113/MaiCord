NativeFontFileSlot owned_files[2];NativeFontFaceSlot owned_faces[2];NativeFontInstanceSlot owned_instances[2];NativeRunPlanSlot owned_runs[2];NativeArabicPlanSlot owned_plans[2];
NativeFontStore owned_fonts{{owned_files,2},{owned_faces,2}};
NativeFontInstanceStore owned_instance_store{&owned_fonts,{owned_instances,2}};
NativeRunPlanStore owned_run_store{&owned_instance_store,{owned_runs,2}};
NativeArabicPlanStore owned_store{&owned_run_store,{owned_plans,2}};
NativeArabicPlanHandle owned_handle{};u32 owned_index=0xffffffffu;Arena owned_scratch{};wchar_t owned_path[MAX_PATH]{};
bool owned_close() noexcept {
    if(owned_handle.slot){const auto old=owned_handle;if(!native_arabic_plan_release(&owned_store,old) || native_arabic_plan_get(owned_store,old).shape || native_arabic_plan_release(&owned_store,old))return false;owned_handle={};}
    owned_index=0xffffffffu;return !native_font_stats(owned_fonts).files;
}
bool owned_start() noexcept {
    wchar_t directory[MAX_PATH];const DWORD count=GetTempPathW(MAX_PATH,directory);
    return count && count<MAX_PATH && GetTempFileNameW(directory,L"mca",0,owned_path) && arena_initialize(&owned_scratch,4*1024*1024,0,4096);
}
bool owned_select(ConstSlice<u8> bytes,u32 index,bool independent,NativeArabicPlanView* view) noexcept {
    if(index!=owned_index){if(!owned_close())return false;
        HANDLE file=CreateFileW(owned_path,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_TEMPORARY,nullptr);if(file==INVALID_HANDLE_VALUE)return false;DWORD written=0;
        const bool saved=WriteFile(file,bytes.data,bytes.count,&written,nullptr)&&written==bytes.count;CloseHandle(file);if(!saved)return false;
        NativeFontHandle font{};NativeFontInstanceHandle instance{};NativeRunPlanHandle run{};
        AxisSegmentMap maps[16];double coordinates[16];NativeFontPrepareScratch prep{{maps,16},{coordinates,16},{},{}};
        if(!native_font_acquire(&owned_fonts,owned_path,0,&font).ok() || !native_font_instance_acquire(&owned_instance_store,font,{},false,prep,&instance).ok() || !native_run_plan_acquire(&owned_run_store,instance,&owned_scratch,&run).ok())return false;
        if(!native_arabic_plan_acquire(&owned_store,run,&owned_scratch,&owned_handle).ok())return false;
        if(!native_run_plan_release(&owned_run_store,run) || !native_font_instance_release(&owned_instance_store,instance) || !native_font_release(&owned_fonts,font))return false;
        owned_index=index;
    }
    *view=native_arabic_plan_get(owned_store,owned_handle,independent);return view->shape!=nullptr;
}
