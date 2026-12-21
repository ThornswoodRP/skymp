#pragma once
#include <cstddef>

namespace MpParallel {

// The CPU's physical cores: SMT siblings, which share one core's execution
// units, count once. Taken from upstream SkyMP pull request 2794
// (ParallelConfig.cpp), in a file of its own so windows.h is included
// nowhere else (Thornswood #9058).
size_t PhysicalCoreCount();

}
