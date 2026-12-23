// Copyright (c) 2026, kiwec & WH, All rights reserved.
#pragma once
#include "App.h"

namespace Mc::Tests {

// the replacements in src/Util/Std, against the std versions where they have to give the same results
class StdTest : public App {
    NOCOPY_NOMOVE(StdTest)
   public:
    StdTest();
    ~StdTest() override = default;

    void update() override;

   private:
    void testAlgorithms();
    void testUniquePtr();
    void testSpan();
    void testRingBuffer();

    int m_passes{0};
    int m_failures{0};
    bool m_done{false};
};

}  // namespace Mc::Tests
