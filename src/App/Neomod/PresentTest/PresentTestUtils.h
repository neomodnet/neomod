// Copyright (c) 2026, WH, All rights reserved.
#pragma once

#include "noinclude.h"
#include "UniquePtr.h"

#include <functional>
#include <string>

// what the os and the driver tell about how frames reach the screen, past what the renderer sets: whether they're
// composed or scanned out as they are, how many the display shows, and what changes that. it holds os resources, so
// it's for as long as it's asked
class PresentTestUtils {
    NOCOPY_NOMOVE(PresentTestUtils)
   public:
    PresentTestUtils();
    ~PresentTestUtils();

    // what a readout value says about the way frames take to the screen: GOOD is the best there is, FAIR works but costs
    // something (latency, a copy), BAD is likely what's wrong, NONE tells nothing either way
    enum class Rating : unsigned char { NONE, GOOD, FAIR, BAD };

    // takes a readout line: what, its value, and how that value rates
    using Row = std::function<void(std::string label, std::string value, Rating rating)>;

    // every frame, before it's drawn
    void onFrame();

    // what there is to tell, a line at a time. counters are compared with the call before, so call it at a steady
    // interval
    void describe(const Row &row);

   private:
    struct Impl;
    Mc::unique_ptr<Impl> m_impl;
};
