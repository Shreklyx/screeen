// The only thing the probe computes. Its test (probe.cpp, --selftest) knows what has to come out of it: a mistake made
// here is the deliberately failing test of the developer mode, and mending it the good run after that.
#pragma once
inline int probeSum(int a, int b) { return a + b; }
