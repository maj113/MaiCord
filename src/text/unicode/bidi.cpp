#include "maicord/text/unicode/detail/bidi_internal.hpp"

namespace maicord {
namespace {
using B=UnicodeBidiClass;
constexpr u32 none=~0u;
inline bool isolate(B type) noexcept {return type==B::lri || type==B::rli || type==B::fsi;}
inline bool embedding(B type) noexcept {return type==B::lre || type==B::rle || type==B::lro || type==B::rlo;}
inline bool removed(B type) noexcept {return embedding(type) || type==B::pdf || type==B::bn;}
inline bool neutral(B type) noexcept {return type==B::b || type==B::s || type==B::ws || type==B::on;}
inline B direction(u32 level) noexcept {return level&1?B::r:B::l;}
inline B strong(B type) noexcept {return type==B::en || type==B::an?B::r:type;}
inline bool space(B type) noexcept {return type==B::ws || isolate(type) || type==B::pdi;}

// Resets each cell's working fields. Isolate controls take part as BN: message layout has no isolate stacks.
inline void reset(Slice<UnicodeBidiCell> cells) noexcept {
    for(u32 i=0;i<cells.count;++i) {
        auto& cell=cells[i];
        cell.link=none;cell.next=none;cell.resolved=isolate(cell.original) || cell.original==B::pdi?B::bn:cell.original;
        cell.explicit_level=0;cell.level=unicode_bidi_removed;
    }
}
void explicit_levels(Slice<UnicodeBidiCell> cells) noexcept {
    struct Status {u8 level;B override_type;};
    Status stack[126];u32 depth=1,overflow=0;
    stack[0]={0,B::on};
    for(u32 i=0;i<cells.count;++i) {
        auto& cell=cells[i];const B type=cell.resolved;const auto current=stack[depth-1];
        cell.explicit_level=current.level;
        if(embedding(type)) {
            const bool rtl=type==B::rle || type==B::rlo;
            const u32 next=rtl?((current.level+1u)|1u):((current.level+2u)&~1u);
            if(next<=125 && !overflow)stack[depth++]={static_cast<u8>(next),type==B::rlo?B::r:type==B::lro?B::l:B::on};
            else ++overflow;
        } else if(type==B::pdf) {
            if(overflow)--overflow;
            else if(depth>1)--depth;
        } else if(type==B::b)cell.explicit_level=0;
        else if(type!=B::bn && current.override_type!=B::on)cell.resolved=current.override_type;
        if(!removed(type))cell.level=cell.explicit_level;
    }
}
void tailored_weak_tail(Slice<UnicodeBidiCell> cells,ConstSlice<u32> order,B sos) noexcept {
    // Numeric context survives intervening weak/neutral characters until
    // another number or strong character replaces it. ET runs and W7 are resolved
    // together so no extra per-cell flags, buffer or backward repair scan is needed.
    B strong=sos,previous=sos;bool number_an=false,pending_cs=false;
    for(u32 i=0;i<order.count;){auto& cell=cells[order[i]];const B type=cell.resolved;
        if(type==B::et){const u32 first=i;while(i<order.count&&cells[order[i]].resolved==B::et)++i;
            const bool special=(strong==B::l&&number_an)||pending_cs;if(pending_cs)strong=B::l;
            const bool convert=previous==B::en||(i<order.count&&cells[order[i]].resolved==B::en);
            const B value=convert?(strong==B::l?B::l:B::en):B::on;
            for(u32 j=first;j<i;++j)cells[order[j]].resolved=value;
            // The first terminator stays neutral for these numeric
            // contexts only when the converted run has multiple elements.
            if(convert&&special&&i-first>1)cells[order[first]].resolved=B::on;
            previous=B::et;pending_cs=false;continue;
        }
        pending_cs=type==B::cs&&cell.original!=B::nsm&&previous==B::an&&strong!=B::al;
        if(type==B::l||type==B::r||type==B::al){strong=type;number_an=false;if(type==B::al)cell.resolved=B::r;}
        else if(type==B::an||type==B::en){number_an=type==B::an;if(type==B::en&&strong==B::l)cell.resolved=B::l;}
        else if(type==B::es||type==B::cs)cell.resolved=B::on;
        previous=type;++i;
    }
}
void weak_types(Slice<UnicodeBidiCell> cells,ConstSlice<u32> order,B sos) noexcept {
    B previous=sos;
    for(u32 at=0;at<order.count;++at) {
        auto& type=cells[order[at]].resolved;
        if(type==B::nsm)type=previous;
        previous=type;
    }
    previous=sos;
    for(u32 at=0;at<order.count;++at) {
        auto& type=cells[order[at]].resolved;
        if(type==B::en && previous==B::al)type=B::an;
        if(type==B::l || type==B::r || type==B::al)previous=type;
    }
    for(u32 i=1;i+1<order.count;++i) {
        auto& type=cells[order[i]].resolved;const B left=cells[order[i-1]].resolved,right=cells[order[i+1]].resolved;
        if(type==B::es && left==B::en && right==B::en)type=B::en;
        else if(type==B::cs && left==right && (left==B::en || left==B::an))type=left;
    }
    tailored_weak_tail(cells,order,sos);
}
inline void neutral_types(Slice<UnicodeBidiCell> cells,ConstSlice<u32> order,B sos,B eos,B embedding_direction) noexcept {
    B previous=sos;
    for(u32 i=0;i<order.count;) {
        if(!neutral(cells[order[i]].resolved)){previous=strong(cells[order[i++]].resolved);continue;}
        const u32 first=i;while(i<order.count && neutral(cells[order[i]].resolved))++i;
        const B after=i<order.count?strong(cells[order[i]].resolved):eos;
        const B value=previous==after?previous:embedding_direction;
        for(u32 j=first;j<i;++j)cells[order[j]].resolved=value;
        previous=value;
    }
}
}

u32 unicode_bidi_paragraph_end(ConstSlice<UnicodeBidiCell> cells,u32 first) noexcept {
    for(u32 i=first;i<cells.count;++i)if(cells[i].original==B::b)return i+1;
    return cells.count;
}
void bidi_resolve_tailored(Slice<UnicodeBidiCell> cells,u32* scratch) noexcept {
    reset(cells);
    explicit_levels(cells);
    u32 previous=none;
    for(u32 i=0;i<cells.count;++i)if(cells[i].level!=unicode_bidi_removed) {
        if(previous!=none && cells[previous].explicit_level==cells[i].explicit_level)cells[previous].next=i;
        previous=i;
    }
    previous=none;
    for(u32 first=0;first<cells.count;++first)if(cells[first].level!=unicode_bidi_removed) {
        const bool start=previous==none || cells[previous].explicit_level!=cells[first].explicit_level;
        const u8 preceding=previous==none?0:cells[previous].explicit_level;previous=first;
        if(!start)continue;
        u32 count=0,last=first;
        for(u32 i=first;i!=none;i=cells[i].next){scratch[count++]=i;last=i;}
        u8 following=0;
        for(u32 i=last+1;i<cells.count;++i)if(cells[i].level!=unicode_bidi_removed){following=cells[i].explicit_level;break;}
        const B sos=direction(maximum(preceding,cells[first].explicit_level)),eos=direction(maximum(following,cells[last].explicit_level));
        const B embedding_direction=direction(cells[first].explicit_level);const ConstSlice<u32> order{scratch,count};
        weak_types(cells,order,sos);bidi_tailored_brackets(cells,order,sos,eos,embedding_direction);neutral_types(cells,order,sos,eos,embedding_direction);
        for(u32 i=0;i<count;++i) {
            auto& cell=cells[order[i]];u8 level=cell.explicit_level;
            if(level&1){if(cell.resolved==B::l || cell.resolved==B::en || cell.resolved==B::an)++level;}
            else if(cell.resolved==B::r)++level;else if(cell.resolved==B::en || cell.resolved==B::an)level+=2;
            cell.level=level;
        }
    }
}
void unicode_bidi_line_levels(ConstSlice<UnicodeBidiCell> cells,u8* levels) noexcept {
    // L1: separators, and the whitespace before them and at the line end, take the paragraph level (0).
    const auto reset_before=[&](u32 end) noexcept {
        for(u32 j=end;j>0;) {--j;if(levels[j]==unicode_bidi_removed)continue;if(!space(cells[j].original))break;levels[j]=0;}};
    for(u32 i=0;i<cells.count;++i) {
        if(cells[i].original!=B::s && cells[i].original!=B::b){levels[i]=cells[i].level;continue;}
        reset_before(i);levels[i]=0;
    }
    reset_before(cells.count);
}
} // namespace maicord
