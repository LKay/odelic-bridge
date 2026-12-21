#pragma once

// Wi-Fi-only setup mode (no Matter, no BLE). Joins the saved network, or opens the setup hotspot if
// there is none, it cannot be reached, or force_hotspot is set. Never returns.
[[noreturn]] void wifi_setup_run(bool force_hotspot);

// Normal operation: joins the saved network next to Thread and BLE and serves the web page.
// Call after Matter has started. Does nothing without a saved network.
void wifi_runtime_start();
