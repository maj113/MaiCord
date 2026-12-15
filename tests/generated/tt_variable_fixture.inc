// First-party hinted variable fonts (gvar, cvar, an IDEF for GETVARIATION, GETVARIATION in prep) and Windows outline
// bit expectations at four weights. Prep turns glyph programs off above 2000 ppem in the first font only.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc++26-extensions"
constexpr u8 tt_variable_fixture[]{
#embed "tt_variable_fixture.bin"
};
#pragma clang diagnostic pop
