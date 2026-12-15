#include "maicord/ui/media/emoji_presentation.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/text/unicode/unicode.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/core/byte_order.hpp"
namespace maicord {namespace {
inline bool text_emoji_scalar(u32 cp) noexcept {return unicode_properties(cp)->has(UnicodeFlag::emoji);}
inline bool keycap_base(u32 cp) noexcept {return cp=='#'||cp=='*'||(cp>='0'&&cp<='9');}
// ASCII selects nothing (a keycap needs U+20E3), so a run takes all of it up to the first non-ASCII byte, eight bytes
// a step, less a keycap base just before that byte (its atom takes the bytes after it). The shorter atoms a run joins
// were all unselected, and the atom after it starts at the same byte. Out of line: the scalar path stays as it was.
__declspec(noinline) u32 ascii_run_end(Utf8View text,u32 byte) noexcept {
    const auto* data=reinterpret_cast<const u8*>(text.data);
    while(byte+8<=text.bytes&&!(byte_load_le64(data+byte)&0x8080808080808080ull))byte+=8;
    while(byte<text.bytes&&data[byte]<0x80)++byte;
    return byte<text.bytes&&keycap_base(data[byte-1])?byte-1:byte;
}
inline bool atom(Utf8View text,TextEmojiCursor& cursor,bool* selected) noexcept {
    const u8 lead=static_cast<u8>(text.data[cursor.byte]);
    if(lead<0x80&&!keycap_base(lead)){
        const u32 end=ascii_run_end(text,cursor.byte+1);
        cursor.unit+=end-cursor.byte;cursor.byte=end;
        *selected=false;return true;
    }
    const auto first=lead<0x80?Utf8DecodeResult{lead,1,true}:utf8_decode_one(text.data+cursor.byte,text.bytes-cursor.byte);
    if(!first.valid)return false;
    cursor.byte+=first.width;cursor.unit+=first.codepoint>0xffff?2u:1u;
    bool emoji=lead<0x80||text_emoji_scalar(first.codepoint),text_selector=false,keycap=false;
    while(emoji&&cursor.byte<text.bytes){
        const auto next=utf8_decode_one(text.data+cursor.byte,text.bytes-cursor.byte);
        if(!next.valid)return false;
        const u32 cp=next.codepoint;
        if(cp==0xfe0e||cp==0xfe0f||cp==0x20e3||(cp>=0x1f3fb&&cp<=0x1f3ff)||(cp>=0xe0020&&cp<=0xe007f)){
            text_selector|=cp==0xfe0e;keycap|=cp==0x20e3;
            cursor.byte+=next.width;cursor.unit+=cp>0xffff?2u:1u;continue;
        }
        if(cp==0x200d&&next.width<text.bytes-cursor.byte){
            const auto joined=utf8_decode_one(text.data+cursor.byte+next.width,text.bytes-cursor.byte-next.width);
            if(joined.valid&&text_emoji_scalar(joined.codepoint)){
                cursor.byte+=next.width+joined.width;cursor.unit+=1+(joined.codepoint>0xffff?2u:1u);continue;
            }
        }
        break;
    }
    *selected=emoji&&!text_selector&&(first.codepoint>0x7f||keycap);return true;
}
}
TextEmojiNext text_emoji_next(const Utf8View& text,TextEmojiCursor* cursor,TextEmojiRange* output) noexcept {
    reset_value(output);
    auto position=*cursor;TextEmojiRange range{};bool have_range=false;
    while(position.byte<text.bytes){
        const auto first=position;bool selected=false;
        if(!atom(text,position,&selected))return TextEmojiNext::invalid_input;
        if(selected){
            if(!have_range){range.first_byte=first.byte;range.first_unit=first.unit;have_range=true;}
            range.end_byte=position.byte;range.end_unit=position.unit;
        }else if(have_range){*cursor=first;*output=range;return TextEmojiNext::range;}
    }
    *cursor=position;*output=range;return have_range?TextEmojiNext::range:TextEmojiNext::end;
}
}
