#pragma once

#include <catch2/catch_test_macros.hpp>
#include "session/AudioImports.h"
#include "session/Session.h"

namespace spinus::test
{
inline void waitForAudioImports (Session& session)
{
    for (int i = 0; i < 2000 && session.getAudioImports().busy(); ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    REQUIRE_FALSE (session.getAudioImports().busy());
}
} // namespace spinus::test
