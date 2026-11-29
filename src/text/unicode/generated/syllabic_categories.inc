// Generated from Unicode 17.0.0 and HarfBuzz 15.0.0 (tools/unicode/syllabic_categories.py, removed in 5d2c32982).
// Unicode-derived data: Unicode License v3. Copyright (c) 1991-2025 Unicode, Inc.
// See assets/licenses/Unicode-3.0.txt. Values are the K, M and U enumerators of syllabic_shape.cpp.
constexpr u8 khmer_1780[128]{
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,8,1,1,1,1,1,
    1,1,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,0,0,12,9,9,9,9,10,10,10,9,12,
    12,11,11,11,12,12,14,15,15,13,13,14,13,14,14,14,14,14,3,15,0,0,0,0,0,6,0,0,0,15,0,0,
    6,6,6,6,6,6,6,6,6,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
};
constexpr u8 khmer_category(u32 u) noexcept {
    if(u-0x1780u<128u)return khmer_1780[u-0x1780u];
    switch(u){
    case 0x2d:return 6;
    case 0xa0:return 6;
    case 0xd7:return 6;
    case 0x200c:return 4;
    case 0x200d:return 5;
    case 0x2022:return 6;
    case 0x25cc:return 7;
    case 0x25fb:case 0x25fc:case 0x25fd:case 0x25fe:return 6;
    default:break;}
    if(u-0x30u<=9u)return 6;
    if(u-0x2010u<=5u)return 6;
    return 0;
}
constexpr u8 myanmar_1000[160]{
    1,1,1,1,11,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,11,1,1,1,1,
    1,2,2,2,2,2,2,2,2,2,2,17,17,14,14,15,15,16,8,14,14,14,8,3,7,4,18,22,20,21,19,1,
    9,9,9,9,9,9,9,9,9,9,9,9,0,0,1,0,1,1,2,2,2,2,17,17,15,15,11,1,1,1,22,22,
    25,1,17,23,23,1,1,17,17,23,23,23,23,23,1,1,1,14,14,14,14,1,1,1,1,1,1,1,1,1,1,1,
    1,1,21,17,16,14,14,7,7,7,7,7,7,7,1,7,9,9,9,9,9,9,9,9,9,9,7,7,7,14,0,0,
};
constexpr u8 myanmar_a9e0[32]{
    1,1,1,1,1,14,0,1,1,1,1,1,1,1,1,1,9,9,9,9,9,9,9,9,9,9,1,1,1,1,1,0,
};
constexpr u8 myanmar_aa60[32]{
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,1,1,1,9,9,9,0,0,0,1,23,3,3,1,1,
};
constexpr u8 myanmar_116d0[48]{
    9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
};
constexpr u8 myanmar_category(u32 u) noexcept {
    if(u-0x1000u<160u)return myanmar_1000[u-0x1000u];
    if(u-0xa9e0u<32u)return myanmar_a9e0[u-0xa9e0u];
    if(u-0xaa60u<32u)return myanmar_aa60[u-0xaa60u];
    if(u-0x116d0u<48u)return myanmar_116d0[u-0x116d0u];
    switch(u){
    case 0x2d:return 9;
    case 0xa0:return 9;
    case 0xb2:case 0xb3:return 13;
    case 0xd7:return 9;
    case 0x200c:return 5;
    case 0x200d:return 6;
    case 0x2022:return 9;
    case 0x2074:return 13;
    case 0x2082:case 0x2083:case 0x2084:return 13;
    case 0x25cc:return 10;
    case 0x25fb:case 0x25fc:case 0x25fd:case 0x25fe:return 9;
    default:break;}
    if(u-0x30u<=9u)return 9;
    if(u-0x2010u<=5u)return 9;
    if(u-0xfe00u<=15u)return 24;
    return 0;
}
constexpr u8 use_0d80[128]{
    0,35,37,37,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,1,1,1,1,1,1,1,1,1,0,1,0,0,
    1,1,1,1,1,1,1,0,0,0,18,0,0,0,0,33,33,33,31,31,32,0,32,0,33,34,34,34,34,34,34,33,
    0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,0,0,33,33,0,0,0,0,0,0,0,0,0,0,0,0,
};
constexpr u8 use_0f00[256]{
    1,1,0,0,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,32,32,0,0,0,0,0,0,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,42,0,42,0,29,0,0,0,0,33,34,
    1,1,1,1,1,1,1,1,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,30,32,31,31,32,31,31,31,31,32,32,32,32,35,0,
    32,31,35,35,32,0,35,35,1,1,1,1,1,5,5,5,5,5,5,5,5,5,5,5,0,5,5,5,5,5,5,5,
    5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,0,0,0,
    0,0,0,0,0,0,42,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
};
constexpr u8 use_category(u32 u) noexcept {
    if(u-0xd80u<128u)return use_0d80[u-0xd80u];
    if(u-0xf00u<256u)return use_0f00[u-0xf00u];
    switch(u){
    case 0x2d:return 3;
    case 0x5b:return 16;
    case 0x5d:return 17;
    case 0x7b:return 16;
    case 0x7d:return 17;
    case 0xa0:return 3;
    case 0xad:return 9;
    case 0xb2:case 0xb3:return 43;
    case 0xd7:return 3;
    case 0x34f:return 4;
    case 0x1dfb:return 41;
    case 0x200b:return 9;
    case 0x200c:return 8;
    case 0x200d:return 4;
    case 0x200e:case 0x200f:return 9;
    case 0x2074:return 43;
    case 0x2082:case 0x2083:case 0x2084:return 43;
    case 0x20f0:return 35;
    case 0x25cc:return 1;
    case 0xfeff:return 9;
    default:break;}
    if(u-0x30u<=9u)return 1;
    if(u-0x2010u<=4u)return 3;
    if(u-0x202au<=4u)return 9;
    if(u-0x2060u<=15u)return 9;
    if(u-0xfe00u<=15u)return 4;
    if(u-0x111e1u<=19u)return 1;
    if(u-0xe0000u<=255u)return 9;
    if(u-0xe0100u<=239u)return 4;
    return 0;
}
