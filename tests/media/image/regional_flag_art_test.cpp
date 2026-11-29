#include "maicord/media/image/regional_flag_art.hpp"
#include "../../support/test_output.hpp"

namespace maicord { namespace {
#define CHECK(x) do {if(!(x)){test_write_metric("FAIL line=",__LINE__);return false;}}while(0)
bool run() noexcept {
    RegionalFlagArt art{}; GlyphPathCommand commands[kRegionalFlagMaximumCommands]{};
    const auto parse=[&](ConstSlice<u8> record) noexcept {regional_flag_record_parse(record,&art);};
    // M1 1h4v4h-4z M2 2l2 0 0 2-2 0z in tenths (zigzag varints), filled #112233 even-odd: the commands, their zero
    // end, then the numbers at even places (the x stream) and at odd places (the y stream).
    constexpr u8 squares[]{4,0x11,0x22,0x33,'M',2,'h',1,'v',1,'h',1,'z',0,'M',2,'l',6,'z',0,0,
        20,80,80,79,40,40,0,39, 20,40,0,40,0, 0xFF};
    parse({squares,sizeof(squares)});
    const auto& layer=art.layers[0];
    CHECK(art.count==1&&layer.fill_rule==GlyphFillRule::alternate&&layer.color.r==0x11/255.f&&
          layer.color.g==0x22/255.f&&layer.color.b==0x33/255.f&&layer.color.a==1);
    GlyphOutline outline{commands,kRegionalFlagMaximumCommands};CHECK(regional_flag_layer_outline(layer,&outline));
    CHECK(outline.count==10&&outline.fill_rule==GlyphFillRule::alternate);
    CHECK(commands[0].kind==GlyphPathCommandKind::begin_filled&&commands[0].x1==1&&commands[0].y1==1);
    CHECK(commands[3].kind==GlyphPathCommandKind::line&&commands[3].x1==1&&commands[3].y1==5);
    CHECK(commands[4].kind==GlyphPathCommandKind::end_closed&&commands[8].x1==2&&commands[8].y1==4);
    CHECK(outline.minimum_x==1&&outline.minimum_y==1&&outline.maximum_x==5&&outline.maximum_y==5);
    ColrPaintProgram program{};CHECK(arena_initialize(&program.storage,8*1024*1024,0,4096));
    CHECK(regional_flag_compile(art,&program));
    // A black circle at (1, 1), radius .5, and the rotated ellipse, in hundredths.
    constexpr u8 shapes[]{1,0,0,0,0xC8,0x01,0xC8,0x01,0x64,10,0,0,0x80,0xC8,0x01,0xC8,0x01,0x64,0xC8,0x01,0xFF};
    parse({shapes,sizeof(shapes)});
    CHECK(art.count==2&&art.layers[0].cx==1&&art.layers[0].ry==.5f&&art.layers[0].fill_rule==GlyphFillRule::winding&&
          !art.layers[0].rotation&&art.layers[1].rotation==-76.714f&&art.layers[1].ry==1&&art.layers[1].color.b==128/255.f);
    for(u32 i=0;i<2;++i){CHECK(regional_flag_layer_outline(art.layers[i],&outline));CHECK(outline.count==6);}
    // As many circles as a flag can have.
    static u8 crowded[kRegionalFlagMaximumLayers*7+1];
    for(u32 i=0;i<kRegionalFlagMaximumLayers;++i){u8* at=crowded+i*7;at[0]=1;at[4]=at[5]=at[6]=2;}
    crowded[sizeof(crowded)-1]=0xFF;parse({crowded,sizeof(crowded)});CHECK(art.count==kRegionalFlagMaximumLayers);
    // A path of one move: its commands, their zero end, its x number and its y number.
    constexpr u8 move[]{'M',2,0,0,0};
    RegionalFlagLayer path{};path.fill_rule=GlyphFillRule::winding;path.path={move,sizeof(move)};path.command_bytes=2;
    path.x_bytes=1;CHECK(regional_flag_layer_outline(path,&outline)&&outline.count==2);
    arena_release(&program.storage);return true;
}
}}
MAICORD_TEST_ENTRY(maicord_regional_flag_art_test_entry) {
    maicord::test_process_exit(maicord::run()?0:1);
}
