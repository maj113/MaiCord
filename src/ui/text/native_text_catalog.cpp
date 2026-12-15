#include "maicord/ui/text/native_text_catalog.hpp"
#include "maicord/core/memory.hpp"
#include "native_text_catalog_owner.hpp"
#include "maicord/core/log_event.hpp"

#include "maicord/os/ordinal.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/file.hpp"
#if defined(_WIN32)
#include "maicord/sys/gdi.hpp"
#else
#include "maicord/platform/font/system_font_locator.hpp"
#include "maicord/text/unicode/unicode.hpp"
#endif

namespace maicord {
// ascii: bit sets over U+0000..U+007F, [known] then [covered], filled lazily from the face's cmap.
struct FamilyOrder {FamilyOrder* next;const NativeFontCatalog* catalog;u32 scope,base;NativeFontProperties properties;ConstSlice<u16> name;ConstSlice<u32> order;mutable const FamilyOrder** companions;mutable u64 ascii[4];};
#if !defined(_WIN32)
// The ordered families of one fallback route (native_system_fallback_routes.inc).
constexpr u32 fallback_route_limit=24;
struct RouteFamilies {u32 count;ConstSlice<u16> names[fallback_route_limit];};
#endif
namespace {
bool acquisition_failed(NativeTextCatalogs& owner,u32 scope,NativeFontResult result) noexcept {
    if(result.error==NativeFontError::io&&result.native_error==ERROR_RETRY)owner.stale_scopes|=1u<<scope;
    else if(result.error==NativeFontError::capacity)++owner.retryable_failures;
    return false;
}
bool catalog_failed(NativeTextCatalogs& owner,u32 scope,NativeFontResult result) noexcept {
    ++owner.failures;return acquisition_failed(owner,scope,result);
}
// Ordinal, case-insensitive. Units differ only by ASCII case until a non-ASCII unit
// appears; the system's upcase table then decides the whole comparison.
bool same_name(ConstSlice<u16> a,ConstSlice<u16> b) noexcept {
    if(a.count!=b.count)return false;
    for(u32 i=0;i<a.count;++i){const u32 x=a[i],y=b[i];if(x==y)continue;
        if((x|y)>=128)return ordinal_equal(reinterpret_cast<const wchar_t*>(a.data),a.count,reinterpret_cast<const wchar_t*>(b.data),b.count,true);
        if((x^y)!=32||(x|32)-'a'>25)return false;}
    return true;
}
bool contains_family(const NativeFontCatalog& catalog,const NativeTextFontQuery& query,bool exact) noexcept {
    if(!same_name(catalog.name,query.family))return false;
    for(u32 i=0;exact&&i<catalog.count;++i)if(catalog.properties[i]==query.properties)return true;
    return !exact;
}
const NativeFontCatalog* candidate_catalog(NativeTextCatalogs& owner,u32 scope,u32* candidate) noexcept {
    if(scope)return *candidate<owner.scopes[scope].catalog.count?&owner.scopes[scope].catalog:nullptr;
    for(auto* file=owner.files;file;file=file->next)if(*candidate>=file->first_candidate&&*candidate-file->first_candidate<file->catalog.count){
        *candidate-=file->first_candidate;return &file->catalog;
    }return nullptr;
}
#include "native_text_catalog_face.inc"
#include "native_text_catalog_locator.inc"
inline bool build_private(NativeTextCatalogs& owner,const NativeTextFontQuery& query,Arena& scratch) noexcept {
    const u32 scope_index=query.scope;
    auto& scope=owner.scopes[scope_index];const u32 bit=1u<<scope_index;
    if(owner.attempted&bit)return scope.catalog.count!=0;owner.attempted|=bit;
    const auto result=load_face(owner,scope.path,0,true,query,false,scratch,&scope.catalog);
    if(!result.ok())return catalog_failed(owner,scope_index,result);return true;
}
bool family_order(NativeTextCatalogs& owner,const NativeTextFontQuery& query,Arena& scratch,const FamilyOrder** output) noexcept {
    *output=nullptr;
    if(!native_font_properties_valid(query.properties))return false;
    for(auto* family=owner.families;family;family=family->next)if(family->scope==query.scope&&family->properties==query.properties&&same_name(family->name,query.family)){*output=family;return true;}
    if(query.scope&&(owner.attempted&(1u<<query.scope))&&!owner.scopes[query.scope].catalog.count)return false;
    ++owner.builds;
    struct Elapsed {NativeTextCatalogs& owner;i64 first;
        ~Elapsed() noexcept {const i64 last=clock_now();if(last>=first)owner.build_ticks+=static_cast<u64>(last-first);}} elapsed{owner,clock_now()};
    const NativeFontCatalog* catalog=nullptr;u32 base=0;
    if(query.scope){if(!build_private(owner,query,scratch))return false;catalog=&owner.scopes[query.scope].catalog;}
    else if(!system_family_file(owner,query,scratch,&catalog,&base))return false;
    const u32 count=catalog&&same_name(catalog->name,query.family)?catalog->count:0;
    auto* family=static_cast<FamilyOrder*>(arena_allocate(&owner.storage,sizeof(FamilyOrder)+static_cast<usize>(count)*4+static_cast<usize>(query.family.count)*2,alignof(FamilyOrder)));
    if(!family)return catalog_failed(owner,query.scope,{NativeFontError::capacity,SfntStatus::output_too_small,0});
    auto* saved=reinterpret_cast<u32*>(family+1);if(count)native_font_fallback_order({catalog->properties,count},query.properties,saved);
    auto* name=reinterpret_cast<u16*>(saved+count);copy_bytes(name,query.family.data,query.family.count*2);
    *family={owner.families,catalog,query.scope,base,query.properties,{name,query.family.count},{saved,count},nullptr,{}};owner.families=family;*output=family;return true;
}
// A catalog with the same coverage set: the weights of a family usually map the same scalars (Yu Gothic UI's faces
// hold 10 KB each), and faces of one collection often share their cmap. Equal page lists give equal sizes, so the
// full comparison stays inside both.
const u8* same_coverage(const NativeTextCatalogs& owner,const u8* coverage,u32 bytes) noexcept {
    u32 pages=0;copy_bytes(&pages,coverage,4);const u32 head=4+pages*4;
    const auto same=[&](const u8* other) noexcept {return other&&bytes_equal(other,coverage,head)&&bytes_equal(other+head,coverage+head,bytes-head);};
    for(const auto* file=owner.files;file;file=file->next)if(same(file->catalog.coverage))return file->catalog.coverage;
    for(u32 i=1;i<owner.count;++i)if(same(owner.scopes[i].catalog.coverage))return owner.scopes[i].catalog.coverage;
    return nullptr;
}
// A face leaves the coverage cache: its catalog keeps the face's coverage set, so later fallback decisions need neither
// the cache nor the file (16 faces fill the cache: CJK, emoji and symbols in two weights with their companions reopened
// a file for every scalar). A full arena leaves the catalog without a set; its face is then opened again as before.
void coverage_evicted(NativeFontCoverageCache* cache,const NativeFontCatalog& catalog,const NativeFontFace& face) noexcept {
    auto& owner=*reinterpret_cast<NativeTextCatalogs*>(reinterpret_cast<u8*>(cache)-__builtin_offsetof(NativeTextCatalogs,coverage));
    if(catalog.coverage)return;
    const auto mark=arena_mark(&owner.storage);
    auto* built=static_cast<u8*>(arena_allocate(&owner.storage,sfnt_cmap_coverage_bound(face.cmap),8));if(!built)return;
    const u32 bytes=sfnt_cmap_coverage(face.cmap,built);const u8* same=same_coverage(owner,built,bytes);
    arena_rewind(&owner.storage,same?mark:ArenaMark{static_cast<usize>(built-owner.storage.base)+bytes});
    const_cast<NativeFontCatalog&>(catalog).coverage=same?same:built;
}
bool coverage_ready(NativeTextCatalogs& owner,NativeFontSession* session) noexcept {
    return owner.coverage.session?owner.coverage.session==session:native_font_coverage_initialize(session,{owner.coverage_slots,16},&owner.coverage,coverage_evicted);
}
}
bool native_text_catalogs_initialize(NativeTextCatalogs* owner) noexcept {
    if(owner->storage.base||owner->count)return false;
    owner->scopes.entries[0]=&owner->scopes.system;
    if(!arena_initialize(&owner->storage,2*1024*1024,0,4096,ArenaTag::text)){native_text_catalogs_release(owner);return false;}
    owner->count=1;
#if !defined(_WIN32)
    owner->fallback_locale=fallback_locale_for_language();
#endif
    return true;
}
void native_text_catalogs_release(NativeTextCatalogs* owner) noexcept {
    const u64 counts[]={owner->builds,owner->selections,owner->unsupported,owner->failures,owner->build_ticks,owner->storage.committed};
    LogEvent("native_catalog_released").fields("native_catalog_builds\0native_catalog_selections\0native_catalog_unsupported\0"
        "native_catalog_failures\0native_catalog_build_ticks\0native_catalog_commit",counts).write(LogLevel::info,"text");
    native_font_coverage_release(&owner->coverage);
#if defined(_WIN32)
    if(owner->locator)owner->locator->release();
#else
    if(owner->locator)system_font_locator_release(owner->locator);
#endif
    arena_release(&owner->storage);clear_bytes(owner,sizeof(*owner));
}
namespace {
inline NativeTextCatalogScope* append_scope(NativeTextCatalogs& owner,const wchar_t* path,u32 units) noexcept {
    if(owner.count==32)return nullptr;
    auto* scope=static_cast<NativeTextCatalogScope*>(arena_allocate(&owner.storage,
        sizeof(NativeTextCatalogScope)+(static_cast<usize>(units)+1)*sizeof(wchar_t),alignof(NativeTextCatalogScope)));
    if(!scope)return nullptr;
    reset_value(scope);auto* saved=reinterpret_cast<wchar_t*>(scope+1);copy_bytes(saved,path,(units+1)*2);scope->path=saved;
    owner.scopes.entries[owner.count++]=scope;return scope;
}
}
bool native_text_catalog_register_path(NativeTextCatalogs* owner,const wchar_t* path,u32* scope) noexcept {
    *scope=0xffffffffu;
    if(!owner->count)return false;u32 units=0;while(units<32768&&path[units])++units;if(!units||units==32768)return false;
    for(u32 i=1;i<owner->count;++i){const auto* p=owner->scopes[i].path;if(!p)continue;u32 n=0;while(p[n])++n;
        if(n==units&&bytes_equal(p,path,(units+1)*2)){*scope=i;return true;}}
    const u32 index=owner->count;if(!append_scope(*owner,path,units))return false;
    *scope=index;return true;
}
bool native_text_catalog_select_query(NativeTextCatalogs* owner,const NativeTextFontQuery& query,NativeFontSession* session,Arena* scratch,
    NativeFontInstanceHandle* output,NativeFontSelection* source,u32* candidate,u32* simulations,u32* selected_scope,bool* missing_family,bool plain) noexcept {
    *missing_family=false;
#if !defined(_WIN32)
    LocatorIdle idle{owner};
#endif
    reset_value(output);reset_value(source);*candidate=0xffffffffu;*simulations=0;*selected_scope=0xffffffffu;
    if(query.scope>=owner->count||!query.family.count||!query.family.data||query.family.count>32767||!scratch->base)return false;
    const FamilyOrder* family=nullptr;if(!coverage_ready(*owner,session)||!family_order(*owner,query,*scratch,&family))return false;
    if(!family->order.count){
        NativeTextFontRange range{};if(!native_text_catalog_range(owner,query,session,scratch,{" ",1},&range)||range.match.index==native_fallback_missing)return false;
        const u32 applied=plain?0:range.match.simulations;
        if(!native_text_catalog_select_face(owner,range.scope,range.match.index,applied,session,scratch,output,source))return false;
        *candidate=range.match.index;*simulations=applied;*selected_scope=range.scope;*missing_family=true;return true;
    }
    const auto& catalog=*family->catalog;const u32 index=family->order[0];
    const u32 applied=plain?0:native_font_match_one(catalog.properties[index],query.properties).simulations;
    if(!native_text_catalog_select_face(owner,query.scope,family->base+index,applied,session,scratch,output,source))return false;
    *candidate=family->base+index;*simulations=applied;*selected_scope=query.scope;return true;
}
#include "native_system_fallback.inc"
bool native_text_catalog_select_face(NativeTextCatalogs* owner,u32 scope,u32 candidate,u32 simulations,NativeFontSession* session,Arena* scratch,NativeFontInstanceHandle* output,NativeFontSelection* source) noexcept {
    reset_value(output);reset_value(source);
    if(scope>=owner->count||simulations>3||!scratch->base||owner->coverage.session!=session)return false;
    const auto* selected=candidate_catalog(*owner,scope,&candidate);if(!selected)return false;const auto& catalog=*selected;
    const auto settings=native_font_catalog_settings(catalog,candidate);
    NativeFontHandle face{};const auto acquired=native_font_coverage_acquire(&owner->coverage,catalog,&face);
    if(!acquired.ok())return acquisition_failed(*owner,scope,acquired);
    struct Release {NativeFontStore* store;NativeFontHandle face;~Release() noexcept{native_font_release(store,face);}} release{native_font_session_fonts(session),face};
    arena_reset(scratch);NativeFontInstanceHandle instance{};bool oblique=false,bold=false;const auto prepared=native_font_prepare(session,face,settings,simulations,false,scratch,&instance,&oblique,&bold);
    if(!prepared.ok())return acquisition_failed(*owner,scope,prepared);
    source->face=face;source->count=settings.count;for(u32 i=0;i<source->count;++i)source->settings[i]=settings[i];*output=instance;++owner->selections;return true;
}
}
