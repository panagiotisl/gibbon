#pragma once

namespace dexor {

// Same knobs as the Java config ("rho", "buffer_bits", "skip_available").
// buffer_bits > 0      -> "Buffered" variant
// else skip_available>=0 -> "Skippable" variant
// else                 -> "Native" (default, what the paper evaluates)
// buffer_bits and skip_available must not be combined (as in the Java project).
struct Config {
    int rho = 8;              // Exception Handler: consecutive in-range exponent deltas before EL shrinks
    int buffer_bits = 0;      // log2 of the number of previous values kept for reference
    int skip_available = -1;  // consecutive exceptions after which everything goes to the exception path
};

}  // namespace dexor
