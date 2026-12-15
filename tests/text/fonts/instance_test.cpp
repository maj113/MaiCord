// Hinted variable fonts (gvar, cvar, an IDEF, GETVARIATION in prep) through the font store and the instance store, the
// path the client draws Segoe UI Variable and Cascadia with: an instructed instance at each of four weights draws the
// outlines DirectWrite draws (tests/generated/tt_variable_fixture.inc). Before b56454415 such fonts drew no glyphs.
#include "maicord/text/fonts/store.hpp"
#include "maicord/text/fonts/instance.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "../../support/test_output.hpp"
namespace maicord {namespace {
#include "../../generated/tt_variable_fixture.inc"
u32 checks=0;
#define CHECK(x) do{++checks;if(!(x)){test_write_text("FAIL line=");test_write_u64(__LINE__);test_write_text("\n");return false;}}while(0)
NativeFontFileSlot files[1];NativeFontFaceSlot faces[1];NativeFontStore store{{files,1},{faces,1}};
NativeFontInstanceSlot instance_slots[1];NativeFontInstanceStore instance_store{&store,{instance_slots,1}};
AxisSegmentMap instance_maps[16];double instance_coordinates[16];i32 instance_stack[256];TtCallFrame instance_frames[32];
NativeFontPrepareScratch prepare_scratch{{instance_maps,16},{instance_coordinates,16},{instance_stack,256},{instance_frames,32}};
struct Reader {
    ConstSlice<u8> bytes;u32 at=0;
    bool word(u32* v) noexcept {if(at>bytes.count||bytes.count-at<4)return false;*v=byte_load_le32(bytes.data+at);at+=4;return true;}
    bool take(u32 n,ConstSlice<u8>* v) noexcept {if(at>bytes.count||n>bytes.count-at)return false;*v={bytes.data+at,n};at+=n;return true;}
};
struct Expected {u32 glyph,count,fill,has_bounds,bounds[4];ConstSlice<u8> commands;};
bool expected_outline(Reader& r,Expected& e) noexcept {
    CHECK(r.word(&e.glyph)&&r.word(&e.count)&&r.word(&e.fill)&&r.word(&e.has_bounds)&&e.count<=1024);
    for(auto& b:e.bounds)CHECK(r.word(&b));CHECK(r.take(e.count*28,&e.commands));return true;
}
bool outline(NativeFontInstanceHandle h,const Expected& e) noexcept {
    const auto* view=native_font_instance_get(instance_store,h);CHECK(view);
    SfntOutlinePoint points[512];u32 ends[128];u16 active[64];GlyphPathCommand commands[1024];
    u32 shared_points[512],private_points[512];i32 dx[512],dy[512],storage[128],cvt[128];SfntGvarDelta deltas[1024];TtPoint twilight[64],vm_points[516];u32 vm_ends[128];
    TtOutlineContext context{};context.instance=view->instructions;context.scratch.stack={instance_stack,256};context.scratch.frames={instance_frames,32};context.scratch.storage={storage,128};context.scratch.cvt={cvt,128};context.scratch.twilight={twilight,64};context.scratch.glyph={vm_points,516};context.contour_ends={vm_ends,128};
    FontGeometryScratch scratch{{{points,512},{ends,128},{active,64},0,0,1000000},{{shared_points,512},{private_points,512},{dx,512},{dy,512}},{deltas,1024},view->instructions?&context:nullptr};
    GlyphOutline out{};out.commands=commands;out.capacity=1024;
    CHECK(font_geometry_outline(view->geometry,static_cast<u16>(e.glyph),&scratch,&out)==SfntStatus::ok);
    CHECK(out.count==e.count&&static_cast<u32>(out.fill_rule)==e.fill&&out.has_bounds==(e.has_bounds!=0)&&bytes_equal(commands,e.commands.data,e.commands.count));
    const float bounds[]{out.minimum_x,out.minimum_y,out.maximum_x,out.maximum_y};CHECK(bytes_equal(bounds,e.bounds,16));return true;
}
bool write_file(const wchar_t* path,ConstSlice<u8> bytes) noexcept {
    const HANDLE h=CreateFileW(path,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);if(h==INVALID_HANDLE_VALUE)return false;
    DWORD n=0;const bool ok=WriteFile(h,bytes.data,bytes.count,&n,nullptr)&&n==bytes.count;CloseHandle(h);return ok;
}
// The first font's prep turns its glyph programs off; the second leaves them on and still draws the unhinted outlines.
bool run(const wchar_t* path) noexcept {
    Reader r{{tt_variable_fixture,sizeof(tt_variable_fixture)},8};u32 fonts_count=0;CHECK(bytes_equal(tt_variable_fixture,"MCTTVAR1",8)&&r.word(&fonts_count)&&fonts_count==2);
    ConstSlice<u8> fonts[2]{};for(auto& bytes:fonts){u32 size=0;CHECK(r.word(&size)&&r.take(size,&bytes));}
    u32 instances=0;CHECK(r.word(&instances)&&instances==4);
    for(u32 c=0;c<instances;++c){u32 weight=0,glyphs=0;CHECK(r.word(&weight)&&r.word(&glyphs)&&glyphs==4);Expected expected[4]{};for(auto& e:expected)CHECK(expected_outline(r,e));
        const FontAxisSetting setting{sfnt_tag('w','g','h','t'),static_cast<double>(weight)};
        for(const auto& bytes:fonts){CHECK(write_file(path,bytes));NativeFontHandle face{};CHECK(native_font_acquire(&store,path,0,&face).ok());
            NativeFontInstanceHandle h{};CHECK(native_font_instance_acquire(&instance_store,face,{&setting,1},true,prepare_scratch,&h).ok());
            for(const auto& e:expected)CHECK(outline(h,e));
            CHECK(native_font_instance_release(&instance_store,h)&&native_font_release(&store,face));}
    }
    CHECK(r.at==r.bytes.count);return true;
}
}}
extern "C" int maicord_font_store_entry() noexcept {
    using namespace maicord;wchar_t directory[MAX_PATH],path[MAX_PATH];
    if(!GetTempPathW(MAX_PATH,directory)||!GetTempFileNameW(directory,L"mcf",0,path)){test_write_line("FAIL temporary file");return 1;}
    const bool ok=run(path);const bool removed=DeleteFileW(path)!=0;
    test_write_text("checks=");test_write_u64(checks);test_write_line(ok&&removed?" PASS hinted variable font instances":" FAIL hinted variable font instances");
    return ok&&removed?0:1;
}
