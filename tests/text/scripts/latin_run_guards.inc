#include "../../generated/latin_guard_fixture.inc"
#include "../../generated/latin_compat_fixture.inc"
#include "hebrew_compatibility_units.inc"
#include "text_variation_units.inc"
bool compatibility(const wchar_t* path,u32 path_units) noexcept {
    u32 last=0xffffffffu;
    for(const auto& test:latin_compat_cases){++cases;
        if(test.font!=last){if(plan.slot){CHECK(native_run_plan_release(&store,plan));plan={};}
            const auto bytes=latin_compat_fonts[test.font];HANDLE file=CreateFileW(path,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_TEMPORARY,nullptr);CHECK(file!=INVALID_HANDLE_VALUE);
            DWORD written=0;const bool wrote=WriteFile(file,bytes.data,bytes.count,&written,nullptr)!=0;CloseHandle(file);CHECK(wrote&&written==bytes.count);last=test.font;}
        CHECK(acquire(path,path_units,test.weight));arena_reset(&scratch);const auto s=shared(storage());NativeAsciiResult r{};float em=0;copy_bytes(&em,&test.em,4);
        CHECK(native_latin_run(store,plan,test.text,false,em,s,&r)==SfntStatus::ok&&r.glyph_count==test.glyphs.count&&r.source_units==test.clusters.count);
        CHECK(bytes_equal(s.glyphs.data,test.glyphs.data,test.glyphs.count*2)&&bytes_equal(s.character_glyphs.data,test.clusters.data,test.clusters.count*4)&&bytes_equal(s.placements.data,test.placements.data,test.placements.count*4));
    }return true;
}
bool guards() noexcept {
    wchar_t directory[MAX_PATH],temporary[MAX_PATH];CHECK(GetTempPathW(MAX_PATH,directory)&&GetTempFileNameW(directory,L"mcl",0,temporary));
    struct Cleanup {wchar_t* path;~Cleanup() noexcept {if(plan.slot){native_run_plan_release(&store,plan);plan={};}arena_release(&profile_state);arena_release(&scratch);DeleteFileW(path);}} cleanup{temporary};
    CHECK(arena_initialize(&scratch,4*1024*1024,0,4096)&&arena_initialize(&profile_state,65536,0,4096));u32 path_units=0;while(temporary[path_units])++path_units;
    HANDLE file=CreateFileW(temporary,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_TEMPORARY,nullptr);CHECK(file!=INVALID_HANDLE_VALUE);DWORD written=0;
    const bool covered=WriteFile(file,latin_coverage_font,sizeof(latin_coverage_font),&written,nullptr)!=0;CloseHandle(file);CHECK(covered&&written==sizeof(latin_coverage_font));
    CHECK(acquire(temporary,path_units,0));arena_reset(&scratch);const auto coverage_storage=shared(storage());const auto accented=utf8_literal("e\xcc\x81");NativeAsciiResult result{};
    CHECK(native_latin_run(store,plan,accented,false,16,coverage_storage,&result)==SfntStatus::ok&&result.glyph_count==1&&result.source_units==2&&coverage_storage.glyphs[0]);
    // The font maps the composition, so the normalized sequence is covered (HarfBuzz composes e + U+0301 too).
    CHECK(native_latin_run(store,plan,accented,false,16,coverage_storage,&result,{},true)==SfntStatus::ok&&result.glyph_count==1&&result.source_units==2);
    CHECK(native_latin_run(store,plan,utf8_literal("\xc3\xa9"),false,16,coverage_storage,&result,{},true)==SfntStatus::ok&&result.glyph_count==1&&result.source_units==1);
    CHECK(compatibility(temporary,path_units));CHECK(hebrew_compatibility(temporary,path_units));CHECK(text_variations(temporary,path_units));return true;
}
