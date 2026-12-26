// What fake_nvofapi.cpp shares with the test that loads it.
#pragma once

#include <cstdint>

struct FakeNvofapi {
    // Set by the test: the largest input the card takes.
    std::uint32_t maximum_width{8192};
    std::uint32_t maximum_height{8192};
    // What the synthesizer did since the test last cleared it.
    std::uint32_t contexts{};
    std::uint32_t inits{};
    std::uint32_t executes{};
    std::uint32_t init_width{};
    std::uint32_t init_height{};
};
