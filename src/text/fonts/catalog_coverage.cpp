#include "maicord/text/fonts/catalog_coverage.hpp"
#include "maicord/core/memory.hpp"
namespace maicord {namespace {
// The slot holding this catalog, else the least recently used slot; an empty
// slot has stamp zero, below any used stamp. A hit tests the catalogs alone.
// Compiled for size: both loops run a few times, and loop alignment and
// unrolling only add bytes.
__attribute__((minsize)) NativeFontCoverageSlot& slot_for(NativeFontCoverageCache& c,const NativeFontCatalog& catalog) noexcept {
    for(u32 i=0;i<c.slots.count;++i)if(c.slots[i].catalog==&catalog)return c.slots[i];
    u32 victim=0;
    for(u32 i=1;i<c.slots.count;++i)if(c.slots[i].stamp<c.slots[victim].stamp)victim=i;
    return c.slots[victim];
}
// Drops the slot's reference before it is reused for `next`; the cache owns every reference it holds.
void evict(NativeFontCoverageCache& c,NativeFontCoverageSlot& slot,const NativeFontCatalog& next) noexcept {
    if(!slot.catalog)return;auto* fonts=native_font_session_fonts(c.session);
    if(c.evicted&&slot.catalog!=&next)c.evicted(&c,*slot.catalog,fonts->faces[slot.handle.slot-1].face);
    native_font_release(fonts,slot.handle);slot={};
}
NativeFontResult lookup(NativeFontCoverageCache* c,const NativeFontCatalog& catalog,NativeFontHandle* output) noexcept {
    auto& slot=slot_for(*c,catalog);
    if(slot.catalog==&catalog){slot.stamp=++c->clock;*output=slot.handle;return {};}
    evict(*c,slot,catalog);auto* fonts=native_font_session_fonts(c->session);NativeFontHandle handle{};NativeFontFileStamp stamp{};
    auto result=native_font_session_face(c->session,catalog.path,catalog.face_index,&handle,&stamp);if(!result.ok())return result;
    result=native_font_catalog_validate(catalog,stamp);if(!result.ok()){native_font_release(fonts,handle);return result;}
    slot={&catalog,handle,++c->clock};*output=handle;return {};
}
}
bool native_font_coverage_initialize(NativeFontSession* session,Slice<NativeFontCoverageSlot> slots,NativeFontCoverageCache* output,NativeFontCoverageEvicted evicted) noexcept {
    if(!native_font_session_retain(session))return false;*output={session,slots,0,evicted};return true;
}
bool native_font_coverage_reset(NativeFontCoverageCache* c) noexcept {
    auto* fonts=native_font_session_fonts(c->session);bool okay=true;
    for(u32 i=0;i<c->slots.count;++i){auto& slot=c->slots[i];if(slot.catalog&&!native_font_release(fonts,slot.handle)){okay=false;continue;}slot={};}
    if(okay)c->clock=0;return okay;
}
__attribute__((minsize)) bool native_font_coverage_release(NativeFontCoverageCache* c) noexcept {
    if(!c->session){reset_value(c);return true;}
    if(!native_font_coverage_reset(c)||!native_font_session_release(&c->session))return false;reset_value(c);return true;
}
NativeFontResult native_font_coverage_probe(NativeFontCoverageCache* c,const NativeFontCatalog& catalog,u32 scalar,bool* output,const NativeFontFace** borrowed) noexcept {
    if(borrowed)*borrowed=nullptr;
    *output=false;NativeFontHandle handle{};auto result=lookup(c,catalog,&handle);if(!result.ok())return result;
    // The cache holds a reference to the handle, so its face slot is live.
    const auto& font=native_font_session_fonts(c->session)->faces[handle.slot-1].face;u16 glyph=0;
    const auto status=sfnt_cmap_glyph(font.cmap,scalar,0,&glyph);if(status!=SfntStatus::ok)return {NativeFontError::font,status,0};*output=glyph!=0;if(borrowed)*borrowed=&font;return {};
}
NativeFontResult native_font_coverage_acquire(NativeFontCoverageCache* c,const NativeFontCatalog& catalog,NativeFontHandle* output) noexcept {
    reset_value(output);NativeFontHandle handle{};auto result=lookup(c,catalog,&handle);if(!result.ok())return result;
    if(!native_font_retain(native_font_session_fonts(c->session),handle))return {NativeFontError::capacity,SfntStatus::resource_limit,0};*output=handle;return {};
}
NativeFontResult native_font_coverage_remember(NativeFontCoverageCache* c,const NativeFontCatalog& catalog,NativeFontHandle ready) noexcept {
    // Retained first: a failure then leaves the cache and its evicted catalog as they were.
    if(!native_font_retain(native_font_session_fonts(c->session),ready))return {NativeFontError::capacity,SfntStatus::resource_limit,0};
    auto& slot=slot_for(*c,catalog);evict(*c,slot,catalog);
    slot={&catalog,ready,++c->clock};return {};
}
}
