// DCS Control (F): the parked-feature pool's policy (dcs_feature_reuse.hpp), without NGX.
inline void dcs_feature_reuse_unit_test() {
    using namespace cheeky::dcsvr;
    struct Key { unsigned size{}; unsigned preset{}; bool operator==(const Key&) const = default; };
    const auto check = [](bool condition, const char* what) {
        if (!condition) throw std::runtime_error(std::string("DCS feature reuse: ") + what);
    };
    int device_a{}, device_b{};
    const Key k1{2076U, 0U}, k2{2076U, 4U};
    std::vector<int> released;
    DcsFeaturePool<Key, int> pool;
    dcs_reuse_last_park_ms = 0U; dcs_reuse_armed_ms = 0U;
    check(pool.park(k1, &device_a, 1, 1000U, released) && pool.park(k1, &device_a, 2, 1001U, released) &&
        released.empty() && pool.size() == 2U, "two parked");
    int out{}; std::uint64_t parked_ms{};
    check(!pool.adopt(k2, &device_a, out, parked_ms), "another key is not adopted");
    check(!pool.adopt(k1, &device_b, out, parked_ms), "another device is not adopted");
    check(pool.adopt(k1, &device_a, out, parked_ms) && out == 2 && parked_ms == 1001U && pool.size() == 1U,
        "the most recently parked entry of the key is adopted");
    check(!pool.take_oldest(&device_b, out) && pool.take_oldest(&device_a, out) && out == 1 && pool.size() == 0U,
        "a miss takes the oldest entry of its device only");
    // Capacity: the oldest goes back to the caller.
    for (int i = 0; i < static_cast<int>(dcs_reuse_capacity) + 2; ++i) check(pool.park(k1, &device_a, 10 + i, 2000U, released), "park");
    check(pool.size() == dcs_reuse_capacity && released.size() == 2U && released[0] == 10 && released[1] == 11,
        "over capacity the oldest are handed back");
    released.clear();
    pool.take_all(&device_b, released);
    check(released.empty() && pool.size() == dcs_reuse_capacity, "take_all of another device takes nothing");
    pool.take_all(nullptr, released);
    check(released.size() == dcs_reuse_capacity && pool.size() == 0U, "take_all(nullptr) takes everything");
    // Window: nothing expires before the first new view after the park (arming), then after the window only the
    // entries parked before arming; dcs_reuse_max_parked_ms in any case.
    released.clear();
    dcs_reuse_last_park_ms = 0U; dcs_reuse_armed_ms = 0U;
    check(pool.park(k1, &device_a, 1, 5000U, released), "park 1");
    pool.expire(5000U + 60000U, released, 1500U);
    check(released.empty() && pool.size() == 1U, "not armed: kept");
    dcs_reuse_arm(70000U);
    check(dcs_reuse_armed_ms == 70000U, "armed by the first new view");
    dcs_reuse_arm(70500U);
    check(dcs_reuse_armed_ms == 70000U, "armed once per park");
    check(pool.park(k2, &device_a, 2, 70200U, released), "park 2 after arming");
    pool.expire(71000U, released, 1500U);
    check(released.empty(), "inside the window: kept");
    pool.expire(71500U, released, 1500U);
    check(released.size() == 1U && released[0] == 1 && pool.size() == 1U, "after the window: the entry parked before arming");
    released.clear();
    dcs_reuse_arm(72000U);
    check(dcs_reuse_armed_ms == 72000U, "a later park re-arms at the next new view");
    pool.expire(72000U + 1499U, released, 1500U);
    check(released.empty(), "the second window is not over");
    pool.expire(72000U + 1500U, released, 1500U);
    check(released.size() == 1U && released[0] == 2 && pool.size() == 0U, "the second entry after its window");
    released.clear();
    dcs_reuse_last_park_ms = 0U; dcs_reuse_armed_ms = 0U;
    check(pool.park(k1, &device_a, 3, 100000U, released), "park 3");
    pool.expire(100000U + dcs_reuse_max_parked_ms - 1U, released, 1500U);
    check(released.empty(), "unarmed: kept below the maximum age");
    pool.expire(100000U + dcs_reuse_max_parked_ms, released, 1500U);
    check(released.size() == 1U && pool.size() == 0U, "unarmed: released at the maximum age");
    // The parking scope nests and restores.
    check(!dcs_reuse_parking_scope, "no scope");
    {
        DcsReuseParkingScope outer(true);
        check(dcs_reuse_parking_scope, "scope on");
        { DcsReuseParkingScope inner(false); check(!dcs_reuse_parking_scope, "inner off"); }
        check(dcs_reuse_parking_scope, "outer restored");
    }
    check(!dcs_reuse_parking_scope, "restored");
    dcs_reuse_last_park_ms = 0U; dcs_reuse_armed_ms = 0U;
}
