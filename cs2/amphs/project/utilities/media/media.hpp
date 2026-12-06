#pragma once
#include "protocol.hpp"
namespace media {
    // Present-thread owned client. No WinRT, callbacks or worker threads in the DLL.
    const snapshot& poll(bool enabled, const char* preferred_source = "");
    void send(command action, std::uint64_t identity);
    void shutdown();
}
