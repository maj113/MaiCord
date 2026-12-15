#include "maicord/text/opentype/cff_outline.hpp"
#include "maicord/text/opentype/sfnt.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "../../support/test_output.hpp"

namespace maicord {
namespace {

u8 bytes[2048];
constexpr u32 cmap_offset = 320;

void put16(u8* p, u16 value) noexcept { p[0] = static_cast<u8>(value >> 8u); p[1] = static_cast<u8>(value); }
void put24(u8* p, u32 value) noexcept { p[0] = static_cast<u8>(value >> 16u); put16(p + 1, static_cast<u16>(value)); }
void put32(u8* p, u32 value) noexcept { byte_store_be32(p, value); }

void table(u32 index, u32 tag, u32 at, u32 length) noexcept {
    u8* p = bytes + 12 + index * 16;
    put32(p, tag); put32(p + 8, at); put32(p + 12, length);
}

u8* fixture(u16 format, u32 size, bool uvs = false) noexcept {
    clear_bytes(bytes, sizeof(bytes));
    put32(bytes, 0x10000); put16(bytes + 4, 5);
    table(0, sfnt_tag('c','m','a','p'), cmap_offset, (uvs ? 20u : 12u) + size);
    table(1, sfnt_tag('h','e','a','d'), 128, 54);
    table(2, sfnt_tag('h','h','e','a'), 184, 36);
    table(3, sfnt_tag('h','m','t','x'), 224, 68);
    table(4, sfnt_tag('m','a','x','p'), 96, 32);
    put32(bytes + 96, 0x10000); put16(bytes + 100, 32);
    put32(bytes + 128, 0x10000); put32(bytes + 140, 0x5f0f3cf5); put16(bytes + 146, 1000);
    put32(bytes + 184, 0x10000); put16(bytes + 188, 800); put16(bytes + 190, static_cast<u16>(-200));
    put16(bytes + 192, 100); put16(bytes + 218, 2);
    put16(bytes + 224, 400); put16(bytes + 226, static_cast<u16>(-10));
    put16(bytes + 228, 500); put16(bytes + 230, 20);
    put16(bytes + 232, static_cast<u16>(-30)); put16(bytes + 290, 31);
    u8* cmap = bytes + cmap_offset;
    put16(cmap + 2, uvs ? 2 : 1);
    put16(cmap + 4, 3); put16(cmap + 6, format >= 10 ? 10 : 1);
    put32(cmap + 8, uvs ? 20 : 12);
    u8* p = cmap + (uvs ? 20 : 12);
    put16(p, format);
    if (format >= 10) put32(p + 4, size);
    else put16(p + 2, static_cast<u16>(size));
    return p;
}

SfntStatus open(SfntCmap* cmap) noexcept {
    SfntFace face{};
    const auto status = sfnt_open({bytes, sizeof(bytes)}, 0, &face);
    return status == SfntStatus::ok ? sfnt_cmap_open(face, cmap) : status;
}

bool mapping(const SfntCmap& cmap, u32 scalar, u16 expected, u32 selector = 0,
               SfntStatus status = SfntStatus::ok) noexcept {
    u16 glyph = 0xabcd;
    return sfnt_cmap_glyph(cmap, scalar, selector, &glyph) == status && glyph == expected;
}

bool nominal_cases() noexcept {
    SfntCmap cmap{};
    u8* p = fixture(0, 262);
    p[6 + 'A'] = 17;
    if (open(&cmap) != SfntStatus::ok || !mapping(cmap, 'A', 17) || !mapping(cmap, 0x100, 0)) return false;
    p = fixture(6, 16); put16(p + 6, 0x400); put16(p + 8, 3);
    put16(p + 10, 9); put16(p + 12, 0); put16(p + 14, 12);
    if (open(&cmap) != SfntStatus::ok || !mapping(cmap, 0x3ff, 0) || !mapping(cmap, 0x400, 9) ||
        !mapping(cmap, 0x401, 0) || !mapping(cmap, 0x402, 12) || !mapping(cmap, 0x403, 0)) return false;
    p = fixture(10, 26); put32(p + 12, 0x10000); put32(p + 16, 3);
    put16(p + 20, 8); put16(p + 22, 9); put16(p + 24, 10);
    if (open(&cmap) != SfntStatus::ok || !mapping(cmap, 0xffff, 0) || !mapping(cmap, 0x10002, 10) ||
        !mapping(cmap, 0x10003, 0)) return false;
    for (u16 format = 12; format <= 13; ++format) {
        p = fixture(format, 40); put32(p + 12, 2);
        put32(p + 16, 'A'); put32(p + 20, 'C'); put32(p + 24, 4);
        put32(p + 28, 0x1f600); put32(p + 32, 0x1f602); put32(p + 36, 20);
        if (open(&cmap) != SfntStatus::ok || !mapping(cmap, 'A', 4) ||
            !mapping(cmap, 'C', format == 12 ? 6 : 4) || !mapping(cmap, 'D', 0) ||
            !mapping(cmap, 0x1f601, format == 12 ? 21 : 20) || !mapping(cmap, 0x10ffff, 0)) return false;
    }
    return mapping(cmap, 0x110000, 0, 0, SfntStatus::invalid_input) &&
           mapping(cmap, 0xd800, 0, 0, SfntStatus::invalid_input);
}

bool format4_cases() noexcept {
    // A..C uses idDelta; a..c uses glyphIdArray and a nonzero idDelta.
    // The middle glyphIdArray entry must remain zero, without applying delta.
    u8* p = fixture(4, 46);
    put16(p + 6, 6);
    put16(p + 14, 'C'); put16(p + 16, 'c'); put16(p + 18, 0xffff);
    put16(p + 22, 'A'); put16(p + 24, 'a'); put16(p + 26, 0xffff);
    put16(p + 28, static_cast<u16>(3 - 'A')); put16(p + 30, 2); put16(p + 32, 1);
    put16(p + 36, 4); put16(p + 40, 10); put16(p + 42, 0); put16(p + 44, 20);
    SfntCmap cmap{};
    if (open(&cmap) != SfntStatus::ok || !mapping(cmap, 'A', 3) || !mapping(cmap, 'C', 5) ||
        !mapping(cmap, 'D', 0) || !mapping(cmap, 'a', 12) || !mapping(cmap, 'b', 0) ||
        !mapping(cmap, 'c', 22) || !mapping(cmap, 0xffff, 0) || !mapping(cmap, 0x10000, 0)) return false;
    return true;
}

// The coverage set answers every scalar as the cmap does: covered for a nonzero glyph, the cmap's error for a glyph
// past the glyph count (32 here).
bool covers_as_cmap(const SfntCmap& cmap) noexcept {
    alignas(8) static u8 coverage[65536];
    if (sfnt_cmap_coverage_bound(cmap) > sizeof(coverage)) return false;
    sfnt_cmap_coverage(cmap, coverage);
    for (u32 scalar = 0; scalar < 0x110000; ++scalar) {
        if (scalar == 0xd800) scalar = 0xe000;
        u16 glyph = 0;
        bool covered = true;
        const auto expected = sfnt_cmap_glyph(cmap, scalar, 0, &glyph), actual = sfnt_cmap_covers(coverage, scalar, &covered);
        if (actual != expected || covered != (expected == SfntStatus::ok && glyph != 0)) return false;
    }
    return true;
}

bool coverage_cases() noexcept {
    SfntCmap cmap{};
    // Format 0 and format 6 with a zero entry and a glyph past the count.
    u8* p = fixture(0, 262);
    p[6 + 'A'] = 17; p[6 + 'B'] = 40; p[6 + 0xff] = 1;
    if (open(&cmap) != SfntStatus::ok || !covers_as_cmap(cmap)) return false;
    p = fixture(6, 16); put16(p + 6, 0x4ff); put16(p + 8, 3);
    put16(p + 10, 9); put16(p + 12, 0); put16(p + 14, 33);
    if (open(&cmap) != SfntStatus::ok || !covers_as_cmap(cmap)) return false;
    // An array segment, then a delta segment over two pages whose glyphs wrap through zero and pass the count.
    p = fixture(4, 46);
    put16(p + 6, 6);
    put16(p + 14, 'c'); put16(p + 16, 0x2ff); put16(p + 18, 0xffff);
    put16(p + 22, 'a'); put16(p + 24, 0x1f0); put16(p + 26, 0xffff);
    put16(p + 28, 2); put16(p + 30, static_cast<u16>(0x10000 - 0x1f8)); put16(p + 32, 1);
    put16(p + 34, 6); put16(p + 40, 10); put16(p + 42, 0); put16(p + 44, 40);
    if (open(&cmap) != SfntStatus::ok || !covers_as_cmap(cmap)) return false;
    // Format 13 fills whole pages; format 12 maps its first scalar to glyph zero.
    p = fixture(13, 40); put32(p + 12, 2);
    put32(p + 16, 0x4e00); put32(p + 20, 0x4fff); put32(p + 24, 5);
    put32(p + 28, 0x10000); put32(p + 32, 0x10003); put32(p + 36, 0);
    if (open(&cmap) != SfntStatus::ok || !covers_as_cmap(cmap)) return false;
    p = fixture(12, 40); put32(p + 12, 2);
    put32(p + 16, 'A'); put32(p + 20, 'C'); put32(p + 24, 0);
    put32(p + 28, 'D'); put32(p + 32, 'F'); put32(p + 36, 20);
    return open(&cmap) == SfntStatus::ok && covers_as_cmap(cmap);
}

bool variation_cases() noexcept {
    u8* p = fixture(12, 28, true);
    put32(p + 12, 1); put32(p + 16, 'A'); put32(p + 20, 'C'); put32(p + 24, 4);
    u8* cmap_table = bytes + cmap_offset;
    put16(cmap_table + 12, 0); put16(cmap_table + 14, 5); put32(cmap_table + 16, 48);
    u8* v = cmap_table + 48;
    put16(v, 14); put32(v + 2, 38); put32(v + 6, 1);
    put24(v + 10, 0xfe0f); put32(v + 13, 21); put32(v + 17, 29);
    put32(v + 21, 1); put24(v + 25, 'A'); v[28] = 1;
    put32(v + 29, 1); put24(v + 33, 'C'); put16(v + 36, 19);
    put32(bytes + 24, 86);
    SfntCmap cmap{};
    if (open(&cmap) != SfntStatus::ok || !mapping(cmap, 'A', 4, 0xfe0f) ||
        !mapping(cmap, 'B', 5, 0xfe0f) || !mapping(cmap, 'C', 19, 0xfe0f) ||
        !mapping(cmap, 'D', 0, 0xfe0f, SfntStatus::unsupported_sequence) ||
        !mapping(cmap, 'A', 0, 0xfe0e, SfntStatus::unsupported_sequence) ||
        !mapping(cmap, 'A', 0, 'x', SfntStatus::invalid_input)) return false;
    return true;
}

bool selected_cmap_cases() noexcept {
    for (u32 reverse = 0; reverse < 2; ++reverse) {
        u8* lower = fixture(4, 24, true);
        put16(lower + 6, 2); put16(lower + 14, 0xffff);
        put16(lower + 18, 0xffff); put16(lower + 20, 1);
        auto* directory = bytes + cmap_offset;
        u8* selected = lower + 24;
        put16(selected, 12); put32(selected + 4, 28); put32(selected + 12, 1);
        put32(selected + 16, 'A'); put32(selected + 20, 'C'); put32(selected + 24, 4);
        put16(directory + 4, 0); put16(directory + 6, 3); put32(directory + 8, 20);
        put16(directory + 12, 3); put16(directory + 14, 10); put32(directory + 16, 44);
        put32(bytes + 24, 72);
        if (reverse) {
            u8 record[8]; copy_bytes(record, directory + 4, 8);
            copy_bytes(directory + 4, directory + 12, 8); copy_bytes(directory + 12, record, 8);
        }
        SfntCmap cmap{};
        if (open(&cmap) != SfntStatus::ok || cmap.base.data != selected || !mapping(cmap, 'C', 6)) return false;
        put16(lower + 6, 0);
        if (open(&cmap) != SfntStatus::ok || !mapping(cmap, 'A', 4)) return false;
        put32(selected + 24, 32);
        if (open(&cmap) != SfntStatus::malformed || cmap.base.data) return false;
        put32(selected + 24, 4);
        put16(directory + 4, 0); put16(directory + 6, 4); put32(directory + 8, 44);
        put16(directory + 12, 3); put16(directory + 14, 10); put32(directory + 16, 44);
        if (open(&cmap) != SfntStatus::ok || cmap.base.data != selected || !mapping(cmap, 'B', 5)) return false;
    }
    return true;
}

bool packed_cmap_guard_cases() noexcept {
    // Relocate complete valid fonts to every byte alignment, including an
    // exact guard-page boundary. Expected mappings come from the fixture's
    // arithmetic definition, independently of the cmap search implementation.
    auto* memory = static_cast<u8*>(pages_reserve_no_access(8192));
    if (!memory) return false;
    if (!pages_commit_at(memory, 4096)) {
        pages_release(memory); return false;
    }
    bool okay = true;
    const u16 formats[]{4, 12, 13};
    for (u16 format : formats) for (u32 groups = 0; groups <= 64; ++groups) {
        const u32 count = groups + (format == 4 ? 1u : 0u);
        const u32 size = 16 + count * (format == 4 ? 8u : 12u);
        auto* p = fixture(format, size);
        if (format == 4) {
            put16(p + 6, static_cast<u16>(count * 2));
            for (u32 i = 0; i < count; ++i) {
                const u32 first = i == groups ? 0xffffu : 0x400u + i * 4;
                const u32 last = first + (i == groups ? 0u : 1u);
                put16(p + 14 + i * 2, static_cast<u16>(last));
                put16(p + 16 + count * 2 + i * 2, static_cast<u16>(first));
                put16(p + 16 + count * 4 + i * 2,
                    static_cast<u16>(i == groups ? 1u : 1u + i % 24 - first));
            }
        } else {
            put32(p + 12, count);
            for (u32 i = 0; i < count; ++i) {
                put32(p + 16 + i * 12, 0x400 + i * 4);
                put32(p + 20 + i * 12, 0x401 + i * 4);
                put32(p + 24 + i * 12, 1 + i % 24);
            }
        }
        const u32 length = cmap_offset + 12 + size;
        for (u32 gap = 0; gap < 16; ++gap) {
            auto* data = memory + 4096 - length - gap;
            copy_bytes(data, bytes, length);
            SfntFace face{}; SfntCmap cmap{};
            if (sfnt_open({data, length}, 0, &face) != SfntStatus::ok ||
                sfnt_cmap_open(face, &cmap) != SfntStatus::ok) { okay = false; break; }
            for (u32 cp = 0; cp < groups * 4 + 2; ++cp) {
                const u16 expected = cp / 4 < groups && cp % 4 < 2 ?
                    static_cast<u16>(1 + (cp / 4) % 24 + (format == 13 ? 0 : cp % 4)) : 0;
                if (!mapping(cmap, 0x400 + cp, expected)) { okay = false; break; }
            }
            if (!mapping(cmap, 0xffff, 0) || !mapping(cmap, 0x10ffff, 0)) okay = false;
        }
    }
    pages_release(memory);
    return okay;
}

// CFF outlines against Windows: every glyph of the eight first-party CFF stress fonts of cff_oblique_fixture (flex,
// hints, subroutines, CID-keyed and named faces) drawn with the oblique transform, against the outline Windows draws.
// Then the CID-keyed face of 1d607449f: without a Top DICT FontMatrix the Font DICT matrix applies alone, as FreeType
// reads it (Unifont: 1/64 in its Font DICT only). Before, Unifont glyphs drew at a thousandth of their size.
namespace cff {

#include "../../generated/cff_oblique_fixture.inc"
GlyphPathCommand commands[256];
u8 bytes[3072];
constexpr u32 cff_at = 512, cff_size = 2048;

void put16(u8* p, u16 v) noexcept { p[0]=static_cast<u8>(v>>8); p[1]=static_cast<u8>(v); }
void put32(u8* p, u32 v) noexcept { byte_store_be32(p,v); }
void table(u32 i, u32 tag, u32 at, u32 size) noexcept {
    auto* p=bytes+12+i*16; put32(p,tag); put32(p+8,at); put32(p+12,size);
}
u32 single_index(u8* p, ConstSlice<u8> object) noexcept {
    put16(p,1); p[2]=2; put16(p+3,1); put16(p+5,static_cast<u16>(object.count+1));
    copy_bytes(p+7,object.data,object.count); return object.count+7;
}
// One OTTO face with a CFF table whose glyph 0 is `program`.
void fixture(ConstSlice<u8> program) noexcept {
    clear_bytes(bytes,sizeof(bytes));
    put32(bytes,sfnt_tag('O','T','T','O')); put16(bytes+4,5);
    table(0,sfnt_tag('C','F','F',' '),cff_at,cff_size);
    table(1,sfnt_tag('h','e','a','d'),128,54);
    table(2,sfnt_tag('h','h','e','a'),184,36);
    table(3,sfnt_tag('h','m','t','x'),224,4);
    table(4,sfnt_tag('m','a','x','p'),256,6);
    put32(bytes+128,0x10000); put32(bytes+140,0x5f0f3cf5); put16(bytes+146,1000);
    put32(bytes+184,0x10000); put16(bytes+218,1); put16(bytes+224,500);
    put32(bytes+256,0x5000); put16(bytes+260,1);
    u8* p=bytes+cff_at; p[0]=1; p[2]=4; p[3]=4;
    const u8 name[]{'T'};
    u32 at=4+single_index(p+4,{name,1});
    const u8 top[]{29,0,0,0,128,17,29,0,0,0,6,29,0,0,7,8,18};
    at+=single_index(p+at,{top,sizeof(top)});
    put16(p+at,0); at+=2; // String INDEX
    const u8 subr[]{149,139,5,11};
    single_index(p+at,{subr,sizeof(subr)});
    single_index(p+128,program);
    const u8 priv[]{29,0,0,0,16,19};
    copy_bytes(p+1800,priv,sizeof(priv));
    single_index(p+1816,{subr,sizeof(subr)});
}

SfntStatus open(ConstSlice<u8> input, CffFont* font) noexcept {
    SfntFace face{}; auto status=sfnt_open(input,0,&face);
    return status==SfntStatus::ok?cff_open(face,font):status;
}
GlyphOutline outline() noexcept { GlyphOutline out{}; out.commands=commands; out.capacity=256; return out; }
// Floats given as raw bytes agree within a millionth-scale tolerance (1e-5 em, below one 16.16 unit).
bool near_bits(const void* a,const void* b,u32 count) noexcept {
    const u8* p=static_cast<const u8*>(a);const u8* q=static_cast<const u8*>(b);
    for(u32 i=0;i<count;++i){float x=0,y=0;copy_bytes(&x,p+i*4,4);copy_bytes(&y,q+i*4,4);const float d=x>y?x-y:y-x;if(!(d<=1.e-5f))return false;}
    return true;
}
bool font_dict_matrix() noexcept {
    const u8 program[]{139,139,21,32,10,14};
    const u8 top[]{29,0,0,0,128,17,139,139,139,12,30,
                   29,0,0,0,160,12,36,29,0,0,0,200,12,37};
    const u8 scaled[]{29,0,0,0,6,29,0,0,7,8,18,30,0x0a,0x00,0x2f,139,139,30,0x0a,0x00,0x2f,139,139,12,7};
    fixture({program,sizeof(program)}); auto* p=bytes+cff_at;
    const u32 at=12+single_index(p+12,{top,sizeof(top)});
    put16(p+at,0); put16(p+at+2,0);
    single_index(p+160,{scaled,sizeof(scaled)});
    p[200]=0; p[201]=0;
    CffFont font{}; auto out=outline();
    return open({bytes,sizeof(bytes)},&font)==SfntStatus::ok && !font.top_matrix && cff_outline(font,0,&out)==SfntStatus::ok &&
           out.count==3 && commands[1].x1>=.02f-1.e-7f && commands[1].x1<=.02f+1.e-7f;
}

bool outline_tests() noexcept {
    struct Reader {
        u32 at=8;
        bool word(u32* value) noexcept {if(sizeof(cff_oblique_fixture)-at<4)return false;*value=byte_load_le32(cff_oblique_fixture+at);at+=4;return true;}
        bool take(u32 count,ConstSlice<u8>* value) noexcept {if(count>sizeof(cff_oblique_fixture)-at)return false;*value={cff_oblique_fixture+at,count};at+=count;return true;}
    } reader;
    u32 fonts=0,glyphs=0,inexact=0;if(!bytes_equal(cff_oblique_fixture,"MCCFFS1\0",8)||!reader.word(&fonts)||fonts!=8)return false;
    for(u32 f=0;f<fonts;++f){u32 size=0,count=0;ConstSlice<u8> data{};CffFont font{};
        if(!reader.word(&size)||!reader.word(&count)||!reader.take(size,&data)||open(data,&font)!=SfntStatus::ok||count!=font.glyph_count)return false;
        for(u32 i=0;i<count;++i){u32 id=0,n=0,fill=0,bounds=0;u32 expected_bounds[4];ConstSlice<u8> expected{};
            if(!reader.word(&id)||!reader.word(&n)||!reader.word(&fill)||!reader.word(&bounds)||id!=i||n>256)return false;
            for(auto& b:expected_bounds)if(!reader.word(&b))return false;if(!reader.take(n*28,&expected))return false;
            auto out=outline();
            if(cff_outline(font,static_cast<u16>(i),&out,1000000,true)!=SfntStatus::ok)return false;
            const float actual_bounds[]{out.minimum_x,out.minimum_y,out.maximum_x,out.maximum_y};
            bool exact=out.count==n&&bytes_equal(expected_bounds,actual_bounds,16)&&bytes_equal(expected.data,out.commands,n*28);
            // The Windows observations round flex control points through an inverse 16.16 transform, which
            // MaiCord does not: those outlines may deviate by a few millionths of an em, never in structure.
            if(!exact&&out.count==n){exact=true;for(u32 k=0;k<4;++k)exact=exact&&near_bits(expected_bounds+k,actual_bounds+k,1);
                for(u32 k=0;exact&&k<n;++k){exact=expected[k*28+24]==static_cast<u8>(out.commands[k].kind)&&near_bits(expected.data+k*28,&out.commands[k],6);}
                if(!exact)return false;++inexact;}
            if(static_cast<u32>(out.fill_rule)!=fill||out.has_bounds!=(bounds!=0)||out.count!=n||!exact)return false;
            ++glyphs;
        }
    }
    return reader.at==sizeof(cff_oblique_fixture)&&glyphs==704&&inexact==185&&font_dict_matrix();
}
} // namespace cff

// The cmap formats against the specification (a wrong mapping draws the wrong glyph), then the CFF outlines.
int run() noexcept {
    if (!nominal_cases()) return 1;
    if (!format4_cases()) return 2;
    if (!packed_cmap_guard_cases()) return 18;
    if (!coverage_cases()) return 21;
    if (!variation_cases()) return 3;
    if (!selected_cmap_cases()) return 19;
    if (!cff::outline_tests()) return 10;
    return 0;
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_font_tests_entry) {
    ::maicord::test_process_exit(static_cast<UINT>(maicord::run()));
}
