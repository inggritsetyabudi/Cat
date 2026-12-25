#pragma once

namespace claw::driver {

// `claw fmt [path] [--check]`: parse-validated, idempotent
// formatter. Returns the process exit code.
int runFmtCommand(int argc, char** argv);

} // namespace claw::driver
