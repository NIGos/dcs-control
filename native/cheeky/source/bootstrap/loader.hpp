#pragma once

#include <Windows.h>

// Both loaders are deliberately tiny. The host owns all graphics hooks, settings
// and processing. These values match CheekyRuntimeHost in runtime_host_api.hpp.
enum class CheekyBootstrapHost : unsigned { standalone = 1, optiscaler = 2 };

void cheeky_bootstrap_attach(HMODULE module) noexcept;
void cheeky_bootstrap_start(CheekyBootstrapHost host) noexcept;
// Call only after a successful real DXGI factory creation (DXGI rejects calls
// from DllMain). The bootstrap worker itself bypasses this startup barrier.
void cheeky_bootstrap_after_factory() noexcept;

// DCS Control: true in a Chromium child process (a "--type=" argument on the command line).
bool cheeky_bootstrap_chromium_child() noexcept;
// DCS Control: true in a Chromium child, or in a program other than DCS.exe that loaded the proxy beside DCS.exe.
bool cheeky_bootstrap_helper_process() noexcept;

// 0 = idle, 1 = worker queued/starting, 2 = host started, 3 = startup failed,
// 4 = not started: a Chromium child or another program beside DCS.exe (DCS Control).
extern "C" __declspec(dllexport) unsigned CheekyBootstrap_Status() noexcept;
