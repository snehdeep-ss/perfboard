// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/OwnKicadThread.hpp"

#include <exception>
#include <kiid.h>
#include <thread>

namespace perfboard::kicad {

void RunOnOwnKicadThread(const std::function<void()>& work)
{
    std::exception_ptr failure;
    std::thread thread([&work, &failure] {
        try {
            KIID::SeedGenerator(k_ownThreadItemIdSeed); // this thread's own generator (see the header)
            work();
        } catch (...) { // handed to the caller's thread, which throws it again below
            failure = std::current_exception();
        }
    });
    thread.join();
    if (failure) {
        std::rethrow_exception(failure);
    }
}

} // namespace perfboard::kicad
