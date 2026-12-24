#pragma once
#include <algorithm>
#include <cmath>

namespace lustre
{
struct KneePoint { double value, slope; };
struct KneeSolution { double value; bool converged; };

// Solve y = F(x + g*(x-y)). For monotone F and g >= 0, the residual
// increases with slope >= 1 and changes sign between x and F(x).
// Trial evaluations must be pure. Keep a bounded cost even on overload.
template<class Eval>
inline KneeSolution solveKneeFeedback (double x, double gain, Eval eval) noexcept
{
    auto p = eval (x);
    const double fallback = p.value;
    if (gain == 0.0) return { fallback, true };
    double lo = std::min (x, fallback), hi = std::max (x, fallback);
    double y = x;
    const double tolerance = 1.e-11 * (1.0 + std::abs (x));
    for (int i = 0; i < 8; ++i)
    {
        if (i) p = eval (x + gain * (x - y));
        const double error = y - p.value;
        if (std::abs (error) <= tolerance) return { y, true };
        if (error < 0.0) lo = y; else hi = y;
        const double next = y - error / (1.0 + gain * p.slope);
        y = next >= lo && next <= hi ? next : 0.5 * (lo + hi);
    }
    return { fallback, false };
}
}
