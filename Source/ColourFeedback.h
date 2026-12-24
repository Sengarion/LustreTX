#pragma once
#include <cmath>

namespace lustre
{
// Exact state transition of RC sections driven by the held knee error.
// The current sample reads the previous interval's integrated state.
// Both transfers are strictly proper. No instantaneous algebraic loop.
struct FeedbackRates
{
    double fast = 0, slow = 0;
    void prepare (double rate, bool red) noexcept
    {
        constexpr double tau = 6.283185307179586;
        fast = -std::expm1 (-tau * (red ? 1500.0 : 6500.0) / rate);
        slow = red ? 0.0 : -std::expm1 (-tau * 480.0 / rate);
    }
};

struct ColourFeedback
{
    double fast = 0, slow = 0;
    double correction() const noexcept { return fast - slow; }
    void integrate (double error, const FeedbackRates& rate) noexcept
    {
        fast += rate.fast * (error - fast);
        slow += rate.slow * (error - slow);
    }
};
}
