/*
 * Original author: David Robert Nadeau
 * Site:            http://NadeauSoftware.com/
 * License:         Creative Commons Attribution 3.0 Unported License
 *                  http://creativecommons.org/licenses/by/3.0/deed.en_US
 *
 * Sourced from: https://github.com/lemire/Code-used-on-Daniel-Lemire-s-blog/blob/master/2022/11/10/nadeau.h
 *
 * Extended with additional memory/CPU metrics.
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace SysMon {

struct MemoryInfo {
    uint64_t pageFaults;   // Total page faults (major + minor where available)
    size_t currentRSS;     // Current resident set size (physical memory in use)
    size_t peakRSS;        // Peak resident set size
    size_t virtualSize;    // Total virtual memory mapped
    size_t privateBytes;   // Private (non-shared) memory
    size_t sharedBytes;    // Shared memory (libraries, mmap'd files)
    size_t totalPhysical;  // Total system physical memory
    size_t availPhysical;  // Available system physical memory
    size_t totalVirtual;   // Total virtual address space (useful for 32-bit limits)
};

struct CpuInfo {
    double userTime;                  // User-mode CPU time in seconds
    double kernelTime;                // Kernel-mode CPU time in seconds
    double cpuUsage;                  // CPU usage percentage (0-100+, can exceed 100% on multicore)
    uint64_t voluntaryCtxSwitches;    // Voluntary context switches (yielded CPU)
    uint64_t involuntaryCtxSwitches;  // Involuntary context switches (preempted)
    uint32_t threadCount;             // Number of threads in the process
};

/**
 * Fills a MemoryInfo struct with all available metrics in one call.
 */
void getMemoryInfo(MemoryInfo& info);

/**
 * Fills a CpuInfo struct with all available CPU metrics in one call.
 */
void getCpuInfo(CpuInfo& info);

}  // namespace SysMon
