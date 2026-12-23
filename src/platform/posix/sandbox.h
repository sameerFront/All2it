#pragma once

namespace a2::posix {

// Used by All2itWorker before it touches any document. Afterwards the process can read files but not create or change any,
// start programs or (where the system supports it) use the network. False: the system offers no such protection.
bool enterSandbox(int memoryMB);

}  // namespace a2::posix
