/* Generated from our first triangle experiment. See raw/NOTICE. */
enum buffer_id { TARGET, VP, FP, GP, VERTICES, STACK, DESCRIPTORS, UNIFORMS, TLS, NRES };
static const unsigned pages[NRES] = { 64, 1, 1, 1, 1, 24, 32, 64, 384 };
static void init_data(struct tvk_bo *bo) {
    ((uint32_t*)bo[VP].map)[0] = 0x10000001u;
    ((uint32_t*)bo[VP].map)[1] = 0x0423c788u;
    ((uint32_t*)bo[VP].map)[2] = 0x10000205u;
    ((uint32_t*)bo[VP].map)[3] = 0x0423c788u;
    ((uint32_t*)bo[VP].map)[4] = 0x10000409u;
    ((uint32_t*)bo[VP].map)[5] = 0x0423c788u;
    ((uint32_t*)bo[VP].map)[6] = 0x1000060du;
    ((uint32_t*)bo[VP].map)[7] = 0x0423c789u;
    ((uint32_t*)bo[FP].map)[0] = 0x10008001u;
    ((uint32_t*)bo[FP].map)[1] = 0x03f80003u;
    ((uint32_t*)bo[FP].map)[2] = 0x10008005u;
    ((uint32_t*)bo[FP].map)[3] = 0x00000003u;
    ((uint32_t*)bo[FP].map)[4] = 0x10008009u;
    ((uint32_t*)bo[FP].map)[5] = 0x00000003u;
    ((uint32_t*)bo[FP].map)[6] = 0x1000000du;
    ((uint32_t*)bo[FP].map)[7] = 0x0403c781u;
    ((uint32_t*)bo[VERTICES].map)[0] = 0xbf400000u;
    ((uint32_t*)bo[VERTICES].map)[1] = 0xbf400000u;
    ((uint32_t*)bo[VERTICES].map)[2] = 0x3f000000u;
    ((uint32_t*)bo[VERTICES].map)[3] = 0x3f800000u;
    ((uint32_t*)bo[VERTICES].map)[4] = 0x3f400000u;
    ((uint32_t*)bo[VERTICES].map)[5] = 0xbf400000u;
    ((uint32_t*)bo[VERTICES].map)[6] = 0x3f000000u;
    ((uint32_t*)bo[VERTICES].map)[7] = 0x3f800000u;
    ((uint32_t*)bo[VERTICES].map)[9] = 0x3f400000u;
    ((uint32_t*)bo[VERTICES].map)[10] = 0x3f000000u;
    ((uint32_t*)bo[VERTICES].map)[11] = 0x3f800000u;
    ((uint32_t*)bo[UNIFORMS].map)[49330] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49346] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49349] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49350] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49351] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49362] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49364] = 0x00000002u;
    ((uint32_t*)bo[UNIFORMS].map)[49366] = 0x00000003u;
    ((uint32_t*)bo[UNIFORMS].map)[49369] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49370] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49371] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49372] = 0x00000002u;
    ((uint32_t*)bo[UNIFORMS].map)[49373] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49374] = 0x00000003u;
    ((uint32_t*)bo[UNIFORMS].map)[49375] = 0x00000001u;
    ((uint32_t*)bo[UNIFORMS].map)[49607] = 0xffffffffu;
}
static size_t emit_setup(struct tvk_bo *bo, void *dst) {
    const uint32_t words[] = {
        0x00046000u, 0xbeef5097u, 0x00047558u, 0x00000001u, 0x00046180u,
        0x00000002u, 0x002c6184u, 0x00000001u, 0x00000001u, 0x00000001u,
        0x00000001u, 0x00000001u, 0x00000001u, 0x00000001u, 0x00000001u,
        0x00000001u, 0x00000001u, 0x00000001u, 0x002061c0u, 0x00000001u,
        0x00000001u, 0x00000001u, 0x00000001u, 0x00000001u, 0x00000001u,
        0x00000001u, 0x00000001u, 0x000479a0u, 0x00000002u, 0x00047400u,
        0x0000000fu, 0x00046de4u, 0x00000018u, 0x000479ccu, 0x00000000u,
        0x002079e0u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x0004721cu,
        0x00000001u, 0x000475b4u, 0x00000000u, 0x00047534u, 0x00000000u,
        0x000475d0u, 0x00000000u, 0x0004753cu, 0x00000000u, 0x00046de8u,
        0x00000001u, 0x0004733cu, 0x00000001u, 0x00047664u, 0x00000004u,
        0x000473acu, 0x00000000u, 0x00086df8u, 0x00000000u, 0x00000000u,
        0x00047590u, 0x0000003fu, 0x00086f7cu, 0x00000000u, (uint32_t)bo[VP].offset + 0,
        0x00086fa4u, 0x00000000u, (uint32_t)bo[FP].offset + 0, 0x00086f70u, 0x00000000u,
        (uint32_t)bo[GP].offset + 0, 0x000c72d8u, 0x00000000u, (uint32_t)bo[TLS].offset + 0, 0x00000005u,
        0x000c6d94u, 0x00000000u, (uint32_t)bo[STACK].offset + 0, 0x00000004u, 0x000c7280u,
        0x00000000u, (uint32_t)bo[UNIFORMS].offset + 0, 0x007b0000u, 0x000c7280u, 0x00000000u,
        (uint32_t)bo[UNIFORMS].offset + 65536, 0x007d0000u, 0x000c7280u, 0x00000000u, (uint32_t)bo[UNIFORMS].offset + 131072,
        0x007c0000u, 0x000c7280u, 0x00000000u, (uint32_t)bo[UNIFORMS].offset + 196608, 0x007f0000u,
        0x00047694u, 0x0007ff01u, 0x00047694u, 0x0007ff21u, 0x00047694u,
        0x0007ff31u, 0x00086f84u, 0x00000000u, (uint32_t)bo[UNIFORMS].offset + 262128, 0x000473b4u,
        0x00000054u, 0x000473b8u, 0x00000054u, 0x000473bcu, 0x00000054u,
        0x000c7574u, 0x00000000u, (uint32_t)bo[DESCRIPTORS].offset + 0, 0x000007ffu, 0x000c755cu,
        0x00000000u, (uint32_t)bo[DESCRIPTORS].offset + 65536, 0x000007ffu, 0x00047234u, 0x00000000u,
        0x0004794cu, 0x00000000u, 0x00047950u, 0x00000000u, 0x00406d00u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x0004797cu, 0x00000000u, 0x0004792cu, 0x00000001u,
        0x00086c08u, 0x00000000u, 0x3f800000u, 0x00086c00u, 0x20000000u,
        0x20000000u, 0x00086c18u, 0x00000000u, 0x3f800000u, 0x00086c10u,
        0x20000000u, 0x20000000u, 0x00086c28u, 0x00000000u, 0x3f800000u,
        0x00086c20u, 0x20000000u, 0x20000000u, 0x00086c38u, 0x00000000u,
        0x3f800000u, 0x00086c30u, 0x20000000u, 0x20000000u, 0x00086c48u,
        0x00000000u, 0x3f800000u, 0x00086c40u, 0x20000000u, 0x20000000u,
        0x00086c58u, 0x00000000u, 0x3f800000u, 0x00086c50u, 0x20000000u,
        0x20000000u, 0x00086c68u, 0x00000000u, 0x3f800000u, 0x00086c60u,
        0x20000000u, 0x20000000u, 0x00086c78u, 0x00000000u, 0x3f800000u,
        0x00086c70u, 0x20000000u, 0x20000000u, 0x00086c88u, 0x00000000u,
        0x3f800000u, 0x00086c80u, 0x20000000u, 0x20000000u, 0x00086c98u,
        0x00000000u, 0x3f800000u, 0x00086c90u, 0x20000000u, 0x20000000u,
        0x00086ca8u, 0x00000000u, 0x3f800000u, 0x00086ca0u, 0x20000000u,
        0x20000000u, 0x00086cb8u, 0x00000000u, 0x3f800000u, 0x00086cb0u,
        0x20000000u, 0x20000000u, 0x00086cc8u, 0x00000000u, 0x3f800000u,
        0x00086cc0u, 0x20000000u, 0x20000000u, 0x00086cd8u, 0x00000000u,
        0x3f800000u, 0x00086cd0u, 0x20000000u, 0x20000000u, 0x00086ce8u,
        0x00000000u, 0x3f800000u, 0x00086ce0u, 0x20000000u, 0x20000000u,
        0x00086cf8u, 0x00000000u, 0x3f800000u, 0x00086cf0u, 0x20000000u,
        0x20000000u, 0x0004793cu, 0x00001080u, 0x0004743cu, 0x00000010u,
        0x000c6e00u, 0x00000001u, 0x20000000u, 0x20000000u, 0x000c6e10u,
        0x00000001u, 0x20000000u, 0x20000000u, 0x000c6e20u, 0x00000001u,
        0x20000000u, 0x20000000u, 0x000c6e30u, 0x00000001u, 0x20000000u,
        0x20000000u, 0x000c6e40u, 0x00000001u, 0x20000000u, 0x20000000u,
        0x000c6e50u, 0x00000001u, 0x20000000u, 0x20000000u, 0x000c6e60u,
        0x00000001u, 0x20000000u, 0x20000000u, 0x000c6e70u, 0x00000001u,
        0x20000000u, 0x20000000u, 0x000c6e80u, 0x00000001u, 0x20000000u,
        0x20000000u, 0x000c6e90u, 0x00000001u, 0x20000000u, 0x20000000u,
        0x000c6ea0u, 0x00000001u, 0x20000000u, 0x20000000u, 0x000c6eb0u,
        0x00000001u, 0x20000000u, 0x20000000u, 0x000c6ec0u, 0x00000001u,
        0x20000000u, 0x20000000u, 0x000c6ed0u, 0x00000001u, 0x20000000u,
        0x20000000u, 0x000c6ee0u, 0x00000001u, 0x20000000u, 0x20000000u,
        0x000c6ef0u, 0x00000001u, 0x20000000u, 0x20000000u, 0x000477b4u,
        0x00000001u, 0x0004765cu, 0x00000000u, 0x00047518u, 0x3f800000u,
        0x00047660u, 0x00000010u, 0x00047658u, 0x00000000u, 0x000473a8u,
        0x00000000u, 0x000475e4u, 0x00000001u, 0x00047434u, 0x00000000u,
        0x00047118u, 0x00000000u, 0x00046fdcu, 0x00000001u, 0x000479c0u,
        0x00000001u, 0x00047440u, 0x00000000u, 0x00046110u, 0x00000000u,
    };
    _Static_assert(sizeof(words) <= 4096, "one push page");
    memcpy(dst, words, sizeof(words));
    return sizeof(words);
}
static size_t emit_clear(struct tvk_bo *bo, void *dst) {
    const uint32_t words[] = {
        0x0004721cu, 0x00000001u, 0x00146200u, 0x00000000u, (uint32_t)bo[TARGET].offset + 0,
        0x000000cfu, 0x00000000u, 0x00000000u, 0x00087240u, 0x80000400u,
        0x00000100u, 0x00047224u, 0x00000000u, 0x00047538u, 0x00000000u,
        0x00086ff4u, 0x01000000u, 0x01000000u, 0x00086e04u, 0x01000000u,
        0x01000000u, 0x00086c00u, 0x01000000u, 0x01000000u, 0x00106d80u,
        0x00000000u, 0x00000000u, 0x3f800000u, 0x3f800000u, 0x000479d0u,
        0x0000003cu, 0x00046110u, 0x00000000u,
    };
    _Static_assert(sizeof(words) <= 4096, "one push page");
    memcpy(dst, words, sizeof(words));
    return sizeof(words);
}
static size_t emit_draw(struct tvk_bo *bo, void *dst) {
    const uint32_t words[] = {
        0x00047918u, 0x00000000u, 0x000c6dacu, 0x00001b02u, 0x00001b02u,
        0x00000000u, 0x000472d4u, 0x00001d01u, 0x00046d7cu, 0x00000001u,
        0x00047924u, 0x00000000u, 0x000c6a0cu, 0x43000000u, 0x43000000u,
        0x00000000u, 0x000c6a00u, 0x43000000u, 0x43000000u, 0x3f800000u,
        0x000472ccu, 0x00000000u, 0x00047380u, 0x00000000u, 0x00047360u,
        0x00000000u, 0x000479c4u, 0x00000000u, 0x00046f90u, 0x00000000u,
        0x00207a00u, 0x00001111u, 0x00000000u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00106fbcu,
        0x0000ffffu, 0x0000ffffu, 0x0000ffffu, 0x0000ffffu, 0x00407ac0u,
        0x7e080000u, 0x7e080010u, 0x7e080010u, 0x7e080010u, 0x7e080010u,
        0x7e080010u, 0x7e080010u, 0x7e080010u, 0x7e080010u, 0x7e080010u,
        0x7e080010u, 0x7e080010u, 0x7e080010u, 0x7e080010u, 0x7e080010u,
        0x7e080010u, 0x00047000u, 0x00000000u, 0x000c6900u, 0x20000010u,
        0x00000000u, (uint32_t)bo[VERTICES].offset + 0, 0x00087080u, 0x00000000u, (uint32_t)bo[VERTICES].offset + 47,
        0x0004742cu, 0x00000000u, 0x00047440u, 0x00000000u, 0x00087650u,
        0x0000000fu, 0x00000000u, 0x000476b8u, 0x00000004u, 0x000476b0u,
        0x00000004u, 0x0004740cu, 0x00000000u, 0x0004798cu, 0x00000004u,
        0x00047298u, 0x00000004u, 0x000479a8u, 0x00000000u, 0x0004796cu,
        0x00000000u, 0x00047414u, 0x00000000u, 0x0004764cu, 0x00000000u,
        0x00047914u, 0x00000000u, 0x000476acu, 0x00000004u, 0x000476bcu,
        0x03020100u, 0x00147900u, 0x00000000u, 0x00000404u, 0x00000004u,
        0x00000000u, 0x00000000u, 0x00046fd4u, 0x00000000u, 0x000475ccu,
        0x00000000u, 0x00047988u, 0x08000400u, 0x00107540u, 0x00000000u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x00047798u, 0x00000000u,
        0x00047510u, 0x00000000u, 0x00047940u, 0x00000000u, 0x000475dcu,
        0x00000004u, 0x00086d74u, 0x00000000u, 0x00000003u, 0x000475e0u,
        0x00000000u, 0x00046110u, 0x00000000u,
    };
    _Static_assert(sizeof(words) <= 4096, "one push page");
    memcpy(dst, words, sizeof(words));
    return sizeof(words);
}
