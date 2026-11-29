// Generated independently by tools/dave_key_derivation_oracle.py (removed in 5d2c32982); the two matrix digests over
// one-block outputs by a Python hashlib/hmac reference that also reproduces the earlier multi-block digests.
constexpr char hkdf_matrix_digest[] = "45f596194fc3a5217a450e121a5415d327ee69d4fe5a40f934f89fb2c64d7639";
constexpr char mls_label_digest[] = "9e623824c028775fa55a2d9da181cc63440e1cc7981ec246b6a207e7f2027417";
constexpr char dave_chain_digest[] = "8c5ef10904e55243c4c5b5dc118ebe9442f55304fff8d27f11c03549e37cebb6";
constexpr char dave_derived_wire[] = "030e196658b417980c32f466e1c1f6d05e0134cfdfeaf50056cefd584b8af560e2deec0d031ffa928c215b13942e7c13e5852b3e9f321d6fd92ecf075f642d86fd002c84f922c66a2a0003140410fafa";
struct DaveStepVector { u32 generation; const char* key; const char* next; };
constexpr DaveStepVector dave_step_vectors[]{
    {2147483647u, "2ea4b123dfd4afb3801095d8bda37045", "eb9a356c4a4072b34b7d80277dedf074bc9d40b1bbd6ce44c60aeaa188345fe3"},
    {4294967294u, "620431edea0fa77e2763a888d893bd8f", "fc1b7a50edcff2891b46b1c7bbc204cb5000cead952c7ed8b650c54854def3d8"},
    {4294967295u, "bbd15a836263b11c24249edd4126dab9", "c816f1e00b820e1296b43d18a5a89d7d289fdfaca750ea7c0a00a2e10a1a3125"},
};
