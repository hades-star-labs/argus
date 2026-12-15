#pragma once

#include <string>
#include <vector>

namespace hades::watcher::program {

// Runs the mode the arguments name (modes.cpp); returns the process's exit code.
int Main(const std::vector<std::string> &args);

}  // namespace hades::watcher::program
