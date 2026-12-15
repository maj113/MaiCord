#include "maicord/text/opentype/tt_interpreter.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"
#include "tt_math.hpp"
namespace maicord {namespace {
inline bool fits(i64 v) noexcept {return v>=-2147483648ll && v<=2147483647ll;}
i64 quotient(i64 numerator,i64 denominator) noexcept {const bool negative=(numerator<0)!=(denominator<0);const i64 n=absolute_value<i64>(numerator),d=absolute_value<i64>(denominator);const i64 q=(n+d/2)/d;return negative?-q:q;}
// Fixed-point projection multiplication adds a positive half before shifting;
// its negative ties differ from TrueType's explicit grid-rounding instructions.
// The arithmetic shift rounds down. For a negative product it gives -((-n+half-1)>>shift).
inline i64 projected_product(i64 numerator,u32 shift) noexcept {return (numerator+(1ll<<(shift-1)))>>shift;}
using tt_math::multiply_divide;
using tt_math::normalized_vector;
i64 rounded(i32 v,const TtGraphicsState& g) noexcept {
    const i64 a=absolute_value<i64>(static_cast<i64>(v));i64 value=a;
    switch(g.round){case TtRound::grid:value=(a+32)&~63ll;break;case TtRound::half_grid:value=(a&~63ll)+32;break;case TtRound::double_grid:value=(a+16)&~31ll;break;case TtRound::down:value=a&~63ll;break;case TtRound::up:value=(a+63)&~63ll;break;case TtRound::off:break;
    case TtRound::super:value=((a-g.round_phase+g.round_threshold)&-static_cast<i64>(g.round_period))+g.round_phase;if(value<0&&v)value=g.round_phase;break;}
    return v<0?-value:value;
}
inline u32 tt_outline_information(u32 selector) noexcept {return (selector&1?42u:0u)|(selector&8?1024u:0u)|(selector&16?2048u:0u);}
// Zone pointers only ever hold 0 (twilight) or 1 (glyph): SZP* reject other values. Out of line:
// inlining at every point operand adds size for no speed.
__declspec(noinline) TtPoint* point(const TtInterpreter& s,u32 zone,i32 index) noexcept {if(index<0)return nullptr;const auto points=zone?s.glyph:s.twilight;return static_cast<u32>(index)<points.count?points.data+index:nullptr;}
// Twilight points have no original position: place one at a distance along the freedom vector from an origin.
bool place(const TtGraphicsState& g,TtPoint& p,i64 origin_x,i64 origin_y,i64 distance) noexcept {
    const i64 x=origin_x+quotient(distance*g.freedom_x,16384),y=origin_y+quotient(distance*g.freedom_y,16384);
    if(!fits(x)||!fits(y))return false;p.x=p.original_x=static_cast<i32>(x);p.y=p.original_y=static_cast<i32>(y);return true;
}
bool project(const TtGraphicsState& g,const TtPoint& p,bool original,i32* value) noexcept {const i16 x=original?g.dual_x:g.projection_x,y=original?g.dual_y:g.projection_y;
    const i64 v=projected_product(static_cast<i64>(original?p.original_x:p.x)*x,14)+projected_product(static_cast<i64>(original?p.original_y:p.y)*y,14);if(!fits(v))return false;*value=static_cast<i32>(v);return true;}
SfntStatus move(const TtGraphicsState& g,TtPoint& p,i64 distance,bool projection) noexcept {
    const i64 dot=projection?projected_product(static_cast<i64>(g.freedom_x)*g.projection_x,14)+projected_product(static_cast<i64>(g.freedom_y)*g.projection_y,14):16384;
    if(!dot)return SfntStatus::unsupported;i64 x=0,y=0;
    if(!multiply_divide(distance,g.freedom_x,dot,&x)||!multiply_divide(distance,g.freedom_y,dot,&y))return SfntStatus::malformed;
    if(x<-2147483648ll-p.x || x>2147483647ll-p.x || y<-2147483648ll-p.y || y>2147483647ll-p.y)return SfntStatus::malformed;p.x=static_cast<i32>(p.x+x);p.y=static_cast<i32>(p.y+y);if(g.freedom_x)p.touched|=1;if(g.freedom_y)p.touched|=2;return SfntStatus::ok;
}
i64 distance(const TtGraphicsState& g,const TtPoint& a,const TtPoint& b,bool original,bool unscaled=true,bool current_vector=false) noexcept {
    const i64 x=static_cast<i64>(original?a.original_x:a.x)-(original?b.original_x:b.x),y=static_cast<i64>(original?a.original_y:a.y)-(original?b.original_y:b.y);
    const bool unscaled_original=original && unscaled;const i64 scale=unscaled_original?64:1;const u32 shift=unscaled_original?20:14;
    const i16 vx=original&&!current_vector?g.dual_x:g.projection_x,vy=original&&!current_vector?g.dual_y:g.projection_y;
    return (projected_product(x*vx,shift)+projected_product(y*vy,shift))*scale;
}
i64 single_width(const TtGraphicsState& g,i64 value) noexcept {return absolute_value<i64>(absolute_value<i64>(value)-g.single_width)<g.single_width_cut_in?(value<0?-static_cast<i64>(g.single_width):g.single_width):value;}
// A program position and the work left, for the scans that skip instructions (IF and ELSE bodies, FDEF definitions).
struct Scan {
    ConstSlice<u8> code;u32 at,work;
    // One instruction and its push operands; each costs one work unit. NPUSHB/NPUSHW take their count byte,
    // PUSHB/PUSHW[n] n+1 values, other opcodes no operands.
    __forceinline SfntStatus skip(u8* op) noexcept {
        if(!work)return SfntStatus::resource_limit;--work;if(at>=code.count)return SfntStatus::truncated;*op=code[at++];u32 n=0,width=1;
        if(*op==0x40 || *op==0x41){if(at==code.count)return SfntStatus::truncated;n=code[at++];width=*op==0x41?2:1;}
        else if(*op>=0xb0 && *op<=0xbf){n=(*op&7)+1;width=*op>=0xb8?2:1;}
        if(n*width>code.count-at)return SfntStatus::truncated;at+=n*width;return SfntStatus::ok;
    }
};
// The scans run out of line on a local copy, so their loops and the machine keep the position and the work in
// registers. Past the EIF that ends the current IF or ELSE body, or its ELSE when else_op is 0x1b (0x100 never
// matches: an opcode test, not a flag, keeps the loop from being compiled twice):
SfntStatus skip_branch(Scan* scan,u32 else_op) noexcept {
    Scan c=*scan;u32 nesting=0;auto status=SfntStatus::malformed;
    while(c.at<c.code.count){u8 op=0;status=c.skip(&op);if(status!=SfntStatus::ok)break;
        if(op==0x58)++nesting;else if(op==0x59){if(!nesting)break;--nesting;}else if(op==else_op && !nesting)break;status=SfntStatus::malformed;}
    *scan=c;return status;
}
// Past the ENDF of an FDEF body; a nested FDEF or IDEF is malformed.
SfntStatus skip_definition(Scan* scan) noexcept {
    Scan c=*scan;auto status=SfntStatus::malformed;
    while(c.at<c.code.count){u8 op=0;status=c.skip(&op);if(status!=SfntStatus::ok)break;if(op==0x2c || op==0x89){status=SfntStatus::malformed;break;}if(op==0x2d)break;status=SfntStatus::malformed;}
    *scan=c;return status;
}
// Every member is inlined into tt_execute, so the program position, the work left and the operand stack stay in
// registers; tt_execute stores the stack depth back.
struct Machine {
    TtInterpreter& s;TtExecution& result;TtPhase phase;ConstSlice<u8> code;u32 at,work,depth;
    i32* stack;u32 count,capacity;
    __forceinline bool spend(u32 n=1) noexcept {if(n>work)return false;work-=n;return true;}
    __forceinline bool push(i32 v) noexcept {if(count>=capacity)return false;stack[count++]=v;return true;}
    // Only where the same instruction already popped a value (or checked the room): the slot is free.
    __forceinline void put(i32 v) noexcept {stack[count++]=v;}
    __forceinline bool pop(i32* v) noexcept {if(!count)return false;*v=stack[--count];return true;}
    __forceinline bool two(i32* a,i32* b) noexcept {return pop(b) && pop(a);}
    __forceinline SfntStatus branch(bool allow_else) noexcept {Scan scan{code,at,work};const auto status=skip_branch(&scan,allow_else?0x1bu:0x100u);at=scan.at;work=scan.work;return status;}
    __forceinline SfntStatus define() noexcept {Scan scan{code,at,work};const auto status=skip_definition(&scan);at=scan.at;work=scan.work;return status;}
    __forceinline SfntStatus vector_line(u8 op) noexcept {
        i32 a=0,b=0;if(!two(&a,&b))return SfntStatus::malformed;auto& g=s.graphics;const auto* p1=point(s,g.zp[2],b);const auto* p2=point(s,g.zp[1],a);if(!p1||!p2)return SfntStatus::malformed;
        i64 x=static_cast<i64>(p2->x)-p1->x,y=static_cast<i64>(p2->y)-p1->y;if(op&1){const i64 old=x;x=-y;y=old;}i16 vx=0,vy=0;normalized_vector(x,y,&vx,&vy);
        if(op==8 || op==9){g.freedom_x=vx;g.freedom_y=vy;}else{g.projection_x=g.dual_x=vx;g.projection_y=g.dual_y=vy;
            if(op>=0x86){x=static_cast<i64>(p2->original_x)-p1->original_x;y=static_cast<i64>(p2->original_y)-p1->original_y;if(op&1){const i64 old=x;x=-y;y=old;}normalized_vector(x,y,&g.dual_x,&g.dual_y);}}
        return SfntStatus::ok;
    }
    __forceinline SfntStatus relative(u8 op) noexcept {
        auto& g=s.graphics;i32 index=0,cvt=0;if(op>=0xe0 && !pop(&cvt))return SfntStatus::malformed;if(!pop(&index))return SfntStatus::malformed;
        auto* p=point(s,g.zp[1],index);auto* reference=point(s,g.zp[0],static_cast<i32>(g.rp[0]));if(!p||!reference)return SfntStatus::malformed;
        i64 target=0,original=0,current=0;
        if(op>=0xe0){if(cvt<0||static_cast<u32>(cvt)>=s.cvt.count)return SfntStatus::malformed;target=single_width(g,s.cvt[cvt]);
            if(!g.zp[1]){if(g.projection_x!=g.freedom_x || g.projection_y!=g.freedom_y)return SfntStatus::unsupported;
                if(!place(g,*p,reference->original_x,reference->original_y,target))return SfntStatus::malformed;}
        }
        original=distance(g,*p,*reference,true,op<0xe0 && g.zp[0] && g.zp[1]);current=distance(g,*p,*reference,false);
        if(op<0xe0)target=single_width(g,original);else{if(g.auto_flip && ((original<0)!=(target<0)))target=-target;if((op&4) && g.zp[0]==g.zp[1] && absolute_value<i64>(target-original)>g.cvt_cut_in)target=original;}
        if(op&4){if(!fits(target))return SfntStatus::unsupported;target=rounded(static_cast<i32>(target),g);}
        if(op&8)target=original<0?minimum(target,-static_cast<i64>(g.minimum_distance)):maximum(target,static_cast<i64>(g.minimum_distance));
        const auto status=move(g,*p,target-current,true);if(status!=SfntStatus::ok)return status;g.rp[1]=g.rp[0];g.rp[2]=static_cast<u32>(index);if(op&16)g.rp[0]=static_cast<u32>(index);return SfntStatus::ok;
    }
    __forceinline SfntStatus shift(u8 op) noexcept {
        auto& g=s.graphics;const u32 zone=op&1?g.zp[0]:g.zp[1],index=op&1?g.rp[1]:g.rp[2];auto* reference=point(s,zone,static_cast<i32>(index));if(!reference)return SfntStatus::malformed;
        const i64 delta=distance(g,*reference,TtPoint{reference->original_x,reference->original_y,reference->original_x,reference->original_y,0},false);
        if(op<=0x33){if(g.loop>count)return SfntStatus::malformed;if(!spend(g.loop))return SfntStatus::resource_limit;
            for(u32 i=0;i<g.loop;++i){i32 p=0;pop(&p);auto* target=point(s,g.zp[2],p);if(!target)return SfntStatus::malformed;const auto status=move(g,*target,delta,true);if(status!=SfntStatus::ok)return status;}g.loop=1;return SfntStatus::ok;}
        i32 item=0;if(!pop(&item)||item<0)return SfntStatus::malformed;u32 first=0,last=0,target_zone=g.zp[2];
        // Contour ends are ascending and below the point count (tt_outline_apply), so the ranges below stay inside the glyph zone.
        if(op<=0x35){if(target_zone!=1 || static_cast<u32>(item)>=s.contour_ends.count)return SfntStatus::malformed;first=item?s.contour_ends[item-1]+1:0;last=s.contour_ends[item]+1;}
        else{if(item>1)return SfntStatus::malformed;target_zone=static_cast<u32>(item);last=target_zone?(s.contour_ends.count?s.contour_ends[s.contour_ends.count-1]+1:0):s.twilight.count;}
        if(!spend(last-first))return SfntStatus::resource_limit;
        for(u32 i=first;i<last;++i){if(target_zone==zone && i==index)continue;auto* p=point(s,target_zone,static_cast<i32>(i));if(!p)return SfntStatus::malformed;const u32 touched=p->touched;const auto status=move(g,*p,delta,true);if(status!=SfntStatus::ok)return status;if(op>=0x36)p->touched=touched;}return SfntStatus::ok;
    }
    __forceinline SfntStatus iup(u32 axis) noexcept {
        if(s.graphics.zp[2]!=1)return SfntStatus::unsupported;const u8 mask=axis?2:1;u32 first=0;
        for(u32 contour=0;contour<s.contour_ends.count;++contour){if(!spend())return SfntStatus::resource_limit;const u32 last=s.contour_ends[contour];
            u32 initial=last+1;for(u32 i=first;i<=last;++i){if(!spend())return SfntStatus::resource_limit;if(s.glyph[i].touched&mask){initial=i;break;}}
            if(initial<=last){u32 a=initial;do{u32 b=a==last?first:a+1;while(b!=initial && !(s.glyph[b].touched&mask)){if(!spend())return SfntStatus::resource_limit;b=b==last?first:b+1;}
                const auto pa=s.glyph[a],pb=s.glyph[b];i64 oa=axis?pa.original_y:pa.original_x,ob=axis?pb.original_y:pb.original_x,da=(axis?pa.y:pa.x)-oa,db=(axis?pb.y:pb.x)-ob;
                if(oa>ob){const i64 p=oa;oa=ob;ob=p;const i64 d=da;da=db;db=d;}
                // The ratio maps original font units to F26Dot6 with 16.16 precision.
                // Originals carry six extra fraction bits, hence the 2^22 scale.
                const i64 span=(ob+db)-(oa+da);
                const bool short_span=span>=-32768 && span<=32767;
                const i64 scale=oa==ob || short_span?0:quotient(span*4194304,ob-oa);
                for(u32 i=a==last?first:a+1;i!=b;i=i==last?first:i+1){if(!spend())return SfntStatus::resource_limit;auto& p=s.glyph[i];const i64 old=axis?p.original_y:p.original_x;
                    // A lone touched anchor (a==b) shifts the current point by its delta;
                    // equal original anchors use the following anchor's delta. Otherwise
                    // interpolate from original points, directly when the span fits a
                    // signed word, else with the prepared ratio. Both add a positive
                    // half and divide toward zero (also for reversed current spans),
                    // unlike projection ties.
                    const i64 value=a==b?(axis?p.y:p.x)+db:oa==ob?old+db:old<=oa?old+da:old>=ob?old+db:
                        oa+da+(short_span?(span*(old-oa)+(ob-oa)/2)/(ob-oa):(scale*(old-oa)+2097152)/4194304);
                    if(!fits(value))return SfntStatus::malformed;if(axis)p.y=static_cast<i32>(value);else p.x=static_cast<i32>(value);}
                a=b;}while(a!=initial);}
            first=last+1;
        }return SfntStatus::ok;
    }
    __forceinline SfntStatus run() noexcept {
        while(true){
            if(at==code.count){if(!depth)return SfntStatus::ok;if(!spend())return SfntStatus::resource_limit;auto& frame=s.frames[depth-1];if(frame.remaining>1){--frame.remaining;at=0;continue;}code=frame.code;at=frame.offset;--depth;continue;}
            if(!spend())return SfntStatus::resource_limit;const u8 op=code[at++];i32 a=0,b=0;auto& g=s.graphics;
            switch(op){
            case 0x40:case 0x41:case 0xb0 ... 0xbf:{
                u32 n=(op&7)+1,width=op>=0xb8?2:1;if(op<0xb0){if(at==code.count)return SfntStatus::truncated;n=code[at++];width=op==0x41?2:1;}
                if(n*width>code.count-at)return SfntStatus::truncated;
                if(n>capacity-count)return SfntStatus::output_too_small;if(!spend(n))return SfntStatus::resource_limit;
                if(width==1)for(u32 i=0;i<n;++i)put(code[at++]);else for(u32 i=0;i<n;++i){put(static_cast<i16>(byte_load_be16(code.data+at)));at+=2;}break;
            }
            case 0x00 ... 0x05:{const i16 x=op&1?16384:0,y=op&1?0:16384;if(op<4){g.projection_x=g.dual_x=x;g.projection_y=g.dual_y=y;}if(op<2 || op>=4){g.freedom_x=x;g.freedom_y=y;}break;}
            case 0x10 ... 0x12:if(!pop(&a)||a<0)return SfntStatus::malformed;g.rp[op-0x10]=static_cast<u32>(a);break;
            case 0x13 ... 0x16:if(!pop(&a)||a<0||a>1)return SfntStatus::malformed;if(op==0x16)g.zp[0]=g.zp[1]=g.zp[2]=static_cast<u32>(a);else g.zp[op-0x13]=static_cast<u32>(a);break;
            case 0x50 ... 0x55:if(!two(&a,&b))return SfntStatus::malformed;put(op==0x50?a<b:op==0x51?a<=b:op==0x52?a>b:op==0x53?a>=b:op==0x54?a==b:a!=b);break;
            case 0x68 ... 0x6f:{if(!pop(&a))return SfntStatus::malformed;const i64 value=op<0x6c?rounded(a,g):a;if(!fits(value))return SfntStatus::malformed;put(static_cast<i32>(value));break;}
            case 0xc0 ... 0xff:{const auto status=relative(op);if(status!=SfntStatus::ok)return status;break;}
            case 0x32 ... 0x37:{const auto status=shift(op);if(status!=SfntStatus::ok)return status;break;}
            case 0x06:case 0x07:case 0x08:case 0x09:case 0x86:case 0x87:{const auto status=vector_line(op);if(status!=SfntStatus::ok)return status;break;}
            case 0x0a:case 0x0b:{if(!two(&a,&b))return SfntStatus::malformed;const i16 x=static_cast<i16>(a),y=static_cast<i16>(b);if(op==0x0a){g.projection_x=g.dual_x=x;g.projection_y=g.dual_y=y;}else{g.freedom_x=x;g.freedom_y=y;}break;}
            case 0x0c:case 0x0d:if(!push(op==0x0c?g.projection_x:g.freedom_x)||!push(op==0x0c?g.projection_y:g.freedom_y))return SfntStatus::output_too_small;break;
            case 0x0e:g.freedom_x=g.projection_x;g.freedom_y=g.projection_y;break;
            case 0x17:if(!pop(&a)||a<0)return SfntStatus::malformed;g.loop=static_cast<u32>(a);break;
            case 0x18:g.round=TtRound::grid;break;case 0x19:g.round=TtRound::half_grid;break;case 0x3d:g.round=TtRound::double_grid;break;case 0x7a:g.round=TtRound::off;break;case 0x7c:g.round=TtRound::up;break;case 0x7d:g.round=TtRound::down;break;
            case 0x1a:case 0x1d:case 0x1e:case 0x1f:if(!pop(&a))return SfntStatus::malformed;if(op==0x1a)g.minimum_distance=a;else if(op==0x1d)g.cvt_cut_in=a;else if(op==0x1e)g.single_width_cut_in=a;else{if(!fits(static_cast<i64>(a)*64))return SfntStatus::malformed;g.single_width=a*64;}break;
            case 0x1b:{const auto status=branch(false);if(status!=SfntStatus::ok)return status;break;}
            case 0x1c:case 0x78:case 0x79:{if(op==0x1c){if(!pop(&a))return SfntStatus::malformed;b=1;}else if(!two(&a,&b))return SfntStatus::malformed;
                if(op==0x1c || (op==0x78?b!=0:b==0)){const i64 destination=static_cast<i64>(at)-1+a;if(destination<0 || destination>code.count)return SfntStatus::malformed;at=static_cast<u32>(destination);}break;}
            case 0x20:if(!count)return SfntStatus::malformed;if(!push(stack[count-1]))return SfntStatus::output_too_small;break;
            case 0x21:if(!pop(&a))return SfntStatus::malformed;break;case 0x22:count=0;break;
            case 0x23:if(count<2)return SfntStatus::malformed;a=stack[count-1];stack[count-1]=stack[count-2];stack[count-2]=a;break;
            case 0x24:if(!push(static_cast<i32>(count)))return SfntStatus::output_too_small;break;
            case 0x25:case 0x26:if(!pop(&a)||a<=0||static_cast<u32>(a)>count)return SfntStatus::malformed;b=stack[count-a];if(op==0x26){if(!spend(static_cast<u32>(a)))return SfntStatus::resource_limit;for(u32 i=count-a;i+1<count;++i)stack[i]=stack[i+1];--count;}put(b);break;
            case 0x2a:case 0x2b:{if(!pop(&a)||a<0)return SfntStatus::malformed;
                if(static_cast<u32>(a)>=s.functions.count||!s.functions[a].defined){result.missing_function=true;return SfntStatus::malformed;}
                b=1;if(op==0x2a && (!pop(&b)||b<0))return SfntStatus::malformed;if(!b)break;if(depth>=s.frames.count)return SfntStatus::resource_limit;s.frames[depth++]={code,at,static_cast<u32>(b)};code=s.functions[a].code;at=0;break;}
            case 0x2c:{if(phase==TtPhase::glyph)return SfntStatus::unsupported;if(!pop(&a)||a<0)return SfntStatus::malformed;if(static_cast<u32>(a)>=s.functions.count)return SfntStatus::output_too_small;const u32 first=at;const auto status=define();if(status!=SfntStatus::ok)return status;s.functions[a]={{code.data+first,at-first-1},true};break;}
            // IDEF: the body is skipped, not kept. An opcode without a native implementation stays unsupported when it
            // runs; variable fonts define GETVARIATION so for rasterizers without it.
            case 0x89:{if(phase==TtPhase::glyph)return SfntStatus::unsupported;if(!pop(&a)||a<0||a>255)return SfntStatus::malformed;const auto status=define();if(status!=SfntStatus::ok)return status;break;}
            // GETVARIATION: the normalized coordinate of each axis in F2Dot14, rounded half away from zero.
            case 0x91:{const u32 axes=s.coordinates.count;if(!axes)return SfntStatus::unsupported;if(axes>capacity-count)return SfntStatus::output_too_small;if(!spend(axes))return SfntStatus::resource_limit;
                for(u32 i=0;i<axes;++i){const double v=s.coordinates[i]*16384;put(static_cast<i32>(v<0?v-.5:v+.5));}break;}
            case 0x2d:return SfntStatus::malformed;
            case 0x29:{if(!pop(&a))return SfntStatus::malformed;auto* p=point(s,g.zp[0],a);if(!p)return SfntStatus::malformed;const u8 mask=static_cast<u8>((g.freedom_x?1:0)|(g.freedom_y?2:0));p->touched&=static_cast<u8>(~mask);break;}
            case 0x2e:case 0x2f:{if(!pop(&a))return SfntStatus::malformed;auto* p=point(s,g.zp[0],a);if(!p)return SfntStatus::malformed;i32 position=0;if(!project(g,*p,false,&position))return SfntStatus::unsupported;const auto status=move(g,*p,(op&1)?rounded(position,g)-position:0,true);if(status!=SfntStatus::ok)return status;g.rp[0]=g.rp[1]=static_cast<u32>(a);break;}
            case 0x30:case 0x31:{const auto status=iup(op==0x30?1:0);if(status!=SfntStatus::ok)return status;break;}
            case 0x39:{auto* p1=point(s,g.zp[0],static_cast<i32>(g.rp[1]));auto* p2=point(s,g.zp[1],static_cast<i32>(g.rp[2]));if(!p1||!p2||g.loop>count)return SfntStatus::malformed;
                const bool unscaled=g.zp[0] && g.zp[1] && g.zp[2];const i64 old_range=distance(g,*p2,*p1,true,unscaled),new_range=distance(g,*p2,*p1,false);if(!spend(g.loop))return SfntStatus::resource_limit;
                // The normalized-outline profile uses the dual vector
                // for the original reference span, but the current projection
                // vector for each original glyph-point distance.
                for(u32 i=0;i<g.loop;++i){pop(&a);auto* p=point(s,g.zp[2],a);if(!p)return SfntStatus::malformed;i64 target=0;const i64 old=distance(g,*p,*p1,true,unscaled,unscaled),current=distance(g,*p,*p1,false);
                    // The normalized Windows path's zero-range fallback uses
                    // the unscaled design-unit distance as a fixed-point delta.
                    if(old_range){if(!multiply_divide(old,new_range,old_range,&target))return SfntStatus::malformed;}else target=old/64;
                    if(target<-17179869180ll || target>17179869180ll)return SfntStatus::malformed;
                    const auto status=move(g,*p,target-current,true);if(status!=SfntStatus::ok)return status;}g.loop=1;break;}
            case 0x3c:{auto* ref=point(s,g.zp[0],static_cast<i32>(g.rp[0]));if(!ref||g.loop>count)return SfntStatus::malformed;if(!spend(g.loop))return SfntStatus::resource_limit;
                for(u32 i=0;i<g.loop;++i){pop(&a);auto* p=point(s,g.zp[1],a);if(!p)return SfntStatus::malformed;const auto status=move(g,*p,-distance(g,*p,*ref,false),true);if(status!=SfntStatus::ok)return status;}g.loop=1;break;}
            case 0x3a:case 0x3b:{if(!two(&a,&b))return SfntStatus::malformed;auto* p=point(s,g.zp[1],a);auto* ref=point(s,g.zp[0],static_cast<i32>(g.rp[0]));if(!p||!ref)return SfntStatus::malformed;
                if(!g.zp[1]&&!place(g,*p,ref->original_x,ref->original_y,b))return SfntStatus::malformed;
                const auto status=move(g,*p,static_cast<i64>(b)-distance(g,*p,*ref,false),true);if(status!=SfntStatus::ok)return status;g.rp[1]=g.rp[0];g.rp[2]=static_cast<u32>(a);if(op&1)g.rp[0]=static_cast<u32>(a);break;}
            case 0x3e:case 0x3f:{if(!two(&a,&b)||b<0||static_cast<u32>(b)>=s.cvt.count)return SfntStatus::malformed;auto* p=point(s,g.zp[0],a);if(!p)return SfntStatus::malformed;i64 target=s.cvt[b];
                if(!g.zp[0]&&!place(g,*p,0,0,target))return SfntStatus::malformed;
                i32 current=0;if(!project(g,*p,false,&current))return SfntStatus::unsupported;if(op&1){if(absolute_value<i64>(target-current)>g.cvt_cut_in)target=current;target=rounded(static_cast<i32>(target),g);}
                const auto status=move(g,*p,target-current,true);if(status!=SfntStatus::ok)return status;g.rp[0]=g.rp[1]=static_cast<u32>(a);break;}
            case 0x38:{if(!pop(&b))return SfntStatus::malformed;if(g.loop>count)return SfntStatus::malformed;if(!spend(g.loop))return SfntStatus::resource_limit;for(u32 i=0;i<g.loop;++i){pop(&a);auto* p=point(s,g.zp[2],a);if(!p)return SfntStatus::malformed;const auto status=move(g,*p,b,false);if(status!=SfntStatus::ok)return status;}g.loop=1;break;}
            case 0x42:case 0x44:case 0x70:{if(!two(&a,&b)||a<0)return SfntStatus::malformed;const auto target=op==0x42?s.storage:s.cvt;if(static_cast<u32>(a)>=target.count)return SfntStatus::malformed;const i64 value=op==0x70?static_cast<i64>(b)*64:b;if(!fits(value))return SfntStatus::malformed;target[a]=static_cast<i32>(value);break;}
            case 0x43:case 0x45:{if(!pop(&a)||a<0)return SfntStatus::malformed;const auto target=op==0x43?s.storage:s.cvt;if(static_cast<u32>(a)>=target.count)return SfntStatus::malformed;put(target[a]);break;}
            case 0x46:case 0x47:{if(!pop(&a))return SfntStatus::malformed;auto* p=point(s,g.zp[2],a);if(!p)return SfntStatus::malformed;if(!project(g,*p,op==0x47,&b))return SfntStatus::unsupported;put(b);break;}
            case 0x48:{if(!two(&a,&b))return SfntStatus::malformed;auto* p=point(s,g.zp[2],a);i32 old=0;if(!p)return SfntStatus::malformed;if(!project(g,*p,false,&old))return SfntStatus::unsupported;const auto status=move(g,*p,static_cast<i64>(b)-old,true);if(status!=SfntStatus::ok)return status;break;}
            case 0x4b:case 0x4c:if(!push(op==0x4b?static_cast<i32>(s.units_per_em):0))return SfntStatus::output_too_small;break;
            case 0x49:case 0x4a:{if(!two(&a,&b))return SfntStatus::malformed;auto* p1=point(s,g.zp[0],a);auto* p2=point(s,g.zp[1],b);if(!p1||!p2)return SfntStatus::malformed;const i64 d=distance(g,*p1,*p2,op==0x4a,g.zp[0] && g.zp[1]);if(!fits(d))return SfntStatus::unsupported;put(static_cast<i32>(d));break;}
            case 0x4d:g.auto_flip=true;break;case 0x4e:g.auto_flip=false;break;
            case 0x56:case 0x57:if(!pop(&a))return SfntStatus::malformed;put(((absolute_value<i64>(rounded(a,g))/64)&1)==(op==0x56?1:0));break;
            case 0x58:if(!pop(&a))return SfntStatus::malformed;if(!a){const auto status=branch(true);if(status!=SfntStatus::ok)return status;}break;case 0x59:break;
            case 0x5a:case 0x5b:if(!two(&a,&b))return SfntStatus::malformed;put(op==0x5a?(a!=0 && b!=0):(a!=0 || b!=0));break;
            case 0x5c:if(!pop(&a))return SfntStatus::malformed;put(!a);break;
            case 0x5d:case 0x71:case 0x72:case 0x73:case 0x74:case 0x75:{
                if(!pop(&a)||a<0||static_cast<u32>(a)>count/2)return SfntStatus::malformed;
                const u32 pairs=static_cast<u32>(a),band=op==0x5d?0:op>=0x73?op-0x73:op-0x70;const bool control=op>=0x73;
                if(!spend(pairs))return SfntStatus::resource_limit;
                for(u32 i=0;i<pairs;++i){if(!two(&a,&b)||a<0||a>255||b<0)return SfntStatus::malformed;
                    if(static_cast<u64>(g.delta_base)+band*16+static_cast<u32>(a>>4)!=s.units_per_em)continue;
                    const i32 steps=(a&15)<8?(a&15)-8:(a&15)-7,delta=steps*(64>>g.delta_shift);
                    if(control){if(static_cast<u32>(b)>=s.cvt.count || !fits(static_cast<i64>(s.cvt[b])+delta))return SfntStatus::malformed;s.cvt[b]+=delta;}
                    else{auto* p=point(s,g.zp[0],b);if(!p)return SfntStatus::malformed;const auto status=move(g,*p,delta,true);if(status!=SfntStatus::ok)return status;}
                }break;}
            case 0x5e:case 0x5f:if(!pop(&a)||a<0)return SfntStatus::malformed;if(op==0x5e)g.delta_base=static_cast<u32>(a);else{if(a>6)return SfntStatus::malformed;g.delta_shift=static_cast<u32>(a);}break;
            case 0x76:{if(!pop(&a))return SfntStatus::malformed;a&=255;if((a>>6)==3)return SfntStatus::malformed;const i32 period=32<<(a>>6);g.round=TtRound::super;g.round_period=static_cast<i16>(period);g.round_phase=static_cast<i16>(((a>>4)&3)*period/4);g.round_threshold=static_cast<i16>((a&15)?((a&15)-4)*period/8:period-1);break;}
            case 0x60:case 0x61:case 0x62:case 0x63:{if(!two(&a,&b))return SfntStatus::malformed;i64 value=0;if(op==0x60)value=static_cast<i32>(static_cast<u32>(a)+static_cast<u32>(b));else if(op==0x61)value=static_cast<i32>(static_cast<u32>(a)-static_cast<u32>(b));else if(op==0x62){if(!b)return SfntStatus::malformed;value=quotient(static_cast<i64>(a)*64,b);}else value=quotient(static_cast<i64>(a)*b,64);if(!fits(value))return SfntStatus::malformed;put(static_cast<i32>(value));break;}
            case 0x64:case 0x65:case 0x66:case 0x67:{if(!pop(&a))return SfntStatus::malformed;const i64 value=op==0x64?absolute_value<i64>(static_cast<i64>(a)):op==0x65?-static_cast<i64>(a):op==0x66?(static_cast<i64>(a)&~63ll):((static_cast<i64>(a)+63)&~63ll);if(!fits(value))return SfntStatus::malformed;put(static_cast<i32>(value));break;}
            case 0x85:case 0x8d:if(!pop(&a))return SfntStatus::malformed;break;
            case 0x88:if(!pop(&a))return SfntStatus::malformed;put(static_cast<i32>(tt_outline_information(static_cast<u32>(a))));break;
            case 0x8a:if(count<3)return SfntStatus::malformed;a=stack[count-3];stack[count-3]=stack[count-2];stack[count-2]=stack[count-1];stack[count-1]=a;break;
            case 0x8b:case 0x8c:if(!two(&a,&b))return SfntStatus::malformed;put(op==0x8b?maximum(a,b):minimum(a,b));break;
            case 0x8e:if(!two(&a,&b)||b<1||b>3 || (a!=0 && a!=(1<<(b-1))))return SfntStatus::malformed;g.instruction_control=(g.instruction_control&~(1u<<(b-1)))|static_cast<u32>(a);break;
            default:return SfntStatus::unsupported;
            }
        }
    }
};
}
SfntStatus tt_execute(TtInterpreter* state,ConstSlice<u8> program,TtPhase phase,TtExecution* result,u32 work) noexcept {
    reset_value(result);
    // The state's arrays come from tt_outline_prepare/apply, which validate every capacity first.
    if(phase==TtPhase::glyph && (state->graphics.instruction_control&1))return SfntStatus::ok;
    Machine machine{*state,*result,phase,program,0,work,0,state->stack.data,state->stack_count,state->stack.count};const auto status=machine.run();
    state->stack_count=machine.count;result->operations=work-machine.work;return status;
}
} // namespace maicord
