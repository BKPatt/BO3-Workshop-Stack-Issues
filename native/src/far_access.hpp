#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

// Rewrites one verified instruction that addresses a native table through a
// 32-bit displacement (RIP-relative, or relative to a register that holds a
// known image address) so it addresses relocated storage anywhere in the
// 64-bit space. The instruction becomes a 5-byte call to a small stub in the
// near code arena; the stub loads the far address and performs the same
// operation. Large storage therefore never needs memory within 2 GB of the
// game image (Wine/Proton fills that area with the game's own heap).
//
// Only these verified forms are accepted; anything else returns nothing and
// the caller keeps native capacity:
//   lea  r64, [mem]                      -> mov r64, A  (+ index via scratch)
//   mov  r, [mem] / mov [mem], r / mov [mem], imm32
//   add  r64, imm32 (register base adjust) -> exact flags, then mov r64, A
// based_stub keeps a per-instance base register instead (lea / add forms).
// Flags, all other registers and the stack above RSP are preserved exactly.
namespace far_access {
struct Decoded {
    bool rex{},w{},r{},x{},b{},opsize{};
    uint8_t opcode{},mod{},reg{},rm{};
    bool sib{};
    uint8_t scale{},index{},base{};
    bool indexed{},rip{};
    size_t modrm_at{},disp_at{},tail_at{},size{};
};
inline std::optional<Decoded> decode(std::span<const unsigned char> bytes) {
    Decoded d;
    size_t at=0;
    if(at<bytes.size() && bytes[at]==0x66){d.opsize=true;++at;}
    if(at<bytes.size() && (bytes[at]&0xf0)==0x40) {
        d.rex=true;d.w=bytes[at]&8;d.r=bytes[at]&4;d.x=bytes[at]&2;d.b=bytes[at]&1;++at;
    }
    if(at+1>=bytes.size())return {};
    d.opcode=bytes[at++];
    if(d.opcode!=0x8d && d.opcode!=0x8b && d.opcode!=0x89 && d.opcode!=0xc7 && d.opcode!=0x81)return {};
    d.modrm_at=at;
    const auto modrm=bytes[at++];
    d.mod=modrm>>6;d.reg=(modrm>>3)&7;d.rm=modrm&7;
    if(d.opcode==0x81) {
        // Register adjust: add r64, imm32 only.
        if(d.mod!=3 || d.reg!=0 || !d.w || at+4!=bytes.size())return {};
        d.disp_at=at;d.tail_at=at+4;d.size=bytes.size();
        return d;
    }
    if(d.opcode==0xc7 && d.reg!=0)return {};
    if(d.mod==0 && d.rm==5){d.rip=true;}
    else {
        if(d.mod!=2)return {};
        if(d.rm==4) {
            if(at>=bytes.size())return {};
            const auto sib=bytes[at++];
            d.sib=true;d.scale=sib>>6;d.index=static_cast<uint8_t>(((sib>>3)&7)|(d.x?8:0));d.base=static_cast<uint8_t>((sib&7)|(d.b?8:0));
            d.indexed=d.index!=4;
        } else d.base=static_cast<uint8_t>(d.rm|(d.b?8:0));
    }
    d.disp_at=at;
    d.tail_at=at+4;
    const size_t tail=d.opcode==0xc7?(d.w || !d.opsize?4:2):0;
    if(d.tail_at+tail!=bytes.size())return {};
    d.size=bytes.size();
    return d;
}

struct Stub {std::vector<unsigned char> code;uint8_t push_length{};};
// Registers usable as scratch: never RSP/RBP/R12/R13 (they change ModRM/SIB
// encoding), never a register the instruction reads or writes.
inline std::optional<uint8_t> scratch(std::initializer_list<int> used) {
    for(const int candidate:{0,1,2,3,6,7,8,9,10,11}) {
        bool taken=false;
        for(const auto u:used)if(u==candidate)taken=true;
        if(!taken)return static_cast<uint8_t>(candidate);
    }
    return {};
}
inline void push(std::vector<unsigned char>& out,uint8_t reg) {if(reg>=8)out.push_back(0x41);out.push_back(static_cast<unsigned char>(0x50+(reg&7)));}
inline void pop(std::vector<unsigned char>& out,uint8_t reg) {if(reg>=8)out.push_back(0x41);out.push_back(static_cast<unsigned char>(0x58+(reg&7)));}
inline void move_absolute(std::vector<unsigned char>& out,uint8_t reg,uint64_t value) {
    out.push_back(static_cast<unsigned char>(0x48|(reg>=8?1:0)));out.push_back(static_cast<unsigned char>(0xb8+(reg&7)));
    for(int i=0;i<8;++i)out.push_back(static_cast<unsigned char>(value>>(i*8)));
}
// The instruction's memory operand becomes [base_reg + index*scale].
inline void memory_form(std::vector<unsigned char>& out,const Decoded& d,std::span<const unsigned char> bytes,uint8_t base_reg) {
    if(d.opsize)out.push_back(0x66);
    const uint8_t rex=static_cast<uint8_t>(0x40|(d.w?8:0)|(d.r?4:0)|(d.indexed && d.index>=8?2:0)|(base_reg>=8?1:0));
    if(rex!=0x40 || d.rex)out.push_back(rex);
    out.push_back(d.opcode);
    if(d.indexed) {
        out.push_back(static_cast<unsigned char>((d.reg<<3)|4));
        out.push_back(static_cast<unsigned char>((d.scale<<6)|((d.index&7)<<3)|(base_reg&7)));
    } else out.push_back(static_cast<unsigned char>((d.reg<<3)|(base_reg&7)));
    out.insert(out.end(),bytes.begin()+static_cast<ptrdiff_t>(d.tail_at),bytes.end());
}
// absolute: the address the original instruction's [base+disp] (or, for the
// register adjust, the adjusted register) must now produce.
inline std::optional<Stub> stub(std::span<const unsigned char> bytes,uint64_t absolute) {
    const auto d=decode(bytes);
    if(!d)return {};
    Stub result;
    auto& out=result.code;
    const int operand=(d->r?8:0)|d->reg;
    if(d->opcode==0x81) {
        const uint8_t target=static_cast<uint8_t>((d->b?8:0)|d->rm);
        const auto s=scratch({target});
        if(!s || target==4)return {};
        push(out,*s);result.push_length=static_cast<uint8_t>(out.size());
        // mov s, target; add s, imm32: the original flags, on a copy.
        out.push_back(static_cast<unsigned char>(0x48|(target>=8?4:0)|(*s>=8?1:0)));
        out.push_back(0x89);out.push_back(static_cast<unsigned char>(0xc0|((target&7)<<3)|(*s&7)));
        out.push_back(static_cast<unsigned char>(0x48|(*s>=8?1:0)));
        out.push_back(0x81);out.push_back(static_cast<unsigned char>(0xc0|(*s&7)));
        out.insert(out.end(),bytes.begin()+static_cast<ptrdiff_t>(d->disp_at),bytes.begin()+static_cast<ptrdiff_t>(d->disp_at+4));
        pop(out,*s);
        move_absolute(out,target,absolute);
        out.push_back(0xc3);
        return result;
    }
    if(d->opcode==0x8d) {
        if(!d->w)return {};
        if(!d->indexed) {
            move_absolute(out,static_cast<uint8_t>(operand),absolute);
            out.push_back(0xc3);
            return result;
        }
    }
    const int index=d->indexed?d->index:-1;
    const auto s=d->opcode==0xc7?scratch({index}):scratch({operand,index});
    if(!s)return {};
    push(out,*s);result.push_length=static_cast<uint8_t>(out.size());
    move_absolute(out,*s,absolute);
    memory_form(out,*d,bytes,*s);
    pop(out,*s);
    out.push_back(0xc3);
    return result;
}
// lea r64, [base + disp32] where the base register holds a live address
// (for example a cache root plus a per-instance bank offset). The stub
// computes base + delta instead, so relocated storage may be anywhere while
// the instance arithmetic in the base register is kept. Flags (LEA sets
// none), the base and every other register are preserved.
// add r64, imm32 on such a base (the register itself is the base) becomes:
// the original add's flags on a copy, then r64 = r64 + delta.
inline std::optional<Stub> based_stub(std::span<const unsigned char> bytes,int64_t delta) {
    const auto d=decode(bytes);
    if(!d || !d->w || d->opsize)return {};
    uint8_t target{},base{};
    if(d->opcode==0x81)target=base=static_cast<uint8_t>((d->b?8:0)|d->rm);
    else if(d->opcode==0x8d && !d->rip && !d->indexed && d->mod==2) {
        target=static_cast<uint8_t>((d->r?8:0)|d->reg);
        base=d->base;
    } else return {};
    if(base==4 || target==4)return {};
    const auto s=scratch({target,base});
    if(!s)return {};
    Stub result;
    auto& out=result.code;
    push(out,*s);result.push_length=static_cast<uint8_t>(out.size());
    if(d->opcode==0x81) {
        // mov s, target; add s, imm32: the original flags, on a copy.
        out.push_back(static_cast<unsigned char>(0x48|(target>=8?4:0)|(*s>=8?1:0)));
        out.push_back(0x89);out.push_back(static_cast<unsigned char>(0xc0|((target&7)<<3)|(*s&7)));
        out.push_back(static_cast<unsigned char>(0x48|(*s>=8?1:0)));
        out.push_back(0x81);out.push_back(static_cast<unsigned char>(0xc0|(*s&7)));
        out.insert(out.end(),bytes.begin()+static_cast<ptrdiff_t>(d->disp_at),bytes.begin()+static_cast<ptrdiff_t>(d->disp_at+4));
    }
    move_absolute(out,*s,static_cast<uint64_t>(delta));
    // lea target, [base + s*1]; RBP/R13 as a SIB base need an explicit disp8.
    const bool disp8=(base&7)==5;
    out.push_back(static_cast<unsigned char>(0x48|(target>=8?4:0)|(*s>=8?2:0)|(base>=8?1:0)));
    out.push_back(0x8d);
    out.push_back(static_cast<unsigned char>((disp8?0x40:0)|((target&7)<<3)|4));
    out.push_back(static_cast<unsigned char>(((*s&7)<<3)|(base&7)));
    if(disp8)out.push_back(0);
    pop(out,*s);
    out.push_back(0xc3);
    return result;
}
// The call-site replacement: call rel32 to the stub, padded with NOPs.
inline std::optional<std::array<unsigned char,15>> call_site(uint64_t site,size_t size,uint64_t stub) {
    if(size<5 || size>15)return {};
    const auto distance=static_cast<int64_t>(stub)-static_cast<int64_t>(site+5);
    if(distance<INT32_MIN || distance>INT32_MAX)return {};
    std::array<unsigned char,15> out{};
    out.fill(0x90);
    out[0]=0xe8;
    const auto relative=static_cast<int32_t>(distance);
    memcpy(out.data()+1,&relative,4);
    return out;
}
}
